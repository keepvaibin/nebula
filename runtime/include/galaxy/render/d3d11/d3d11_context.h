// SPDX-License-Identifier: GPL-3.0-only
// Direct3D 11's objects as the renderer and its parts hold them: the device and its one immediate context, textures with
// their views, buffers with their place in the renderer's address space, pipelines, a draw's own tables, and the
// frame's fence.
//
// Every call on the immediate context is the render thread's (Direct3D 11 contexts are single-threaded). The other
// threads (texture decoding, pipeline workers) create objects on the device, which is free-threaded.
//
// Upload memory (gpu::create_upload_memory) is system memory the CPU writes through the mapped pointer as on the other back
// ends (VirtualAlloc with MEM_WRITE_WATCH), and the buffers in video memory draws read. Direct3D 11 fixes a buffer's binds
// when it is made, and a constant buffer can be nothing else, so a Buffer has one video-memory buffer for each way draws
// bind it (BufferUse), made at the first such bind from the whole copy. Before the draws that read it run, the pages written
// since the last upload reach each of them (Context::upload_written: GetWriteWatch, then UpdateSubresource of each run of
// pages, a box of the buffer; no use binds the buffer as a constant buffer, so the box is allowed on Direct3D 11.0).
//
// Feature level 11_0 on WDDM 1.1 (Windows 7) is the ceiling: nothing here needs ID3D11Device, ID3D11DeviceContext or
// DXGI 1.2. Constants are not bound at an offset into a shared buffer (that is Direct3D 11.1): the window a draw reads is
// copied into a small constant buffer of its own at its slot (Context::bind_buffer_window, bind_place).
#pragma once

#include "galaxy/render/gpu_types.h"

#include <d3d11_4.h>
#include <dxgi1_6.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace galaxy::render::d3d11 {

using Microsoft::WRL::ComPtr;

// Feature level 11_0 is the least the renderer runs on; 10_x adapters are refused by name (Context::initialize).
inline constexpr D3D_FEATURE_LEVEL kMinimumFeatureLevel = D3D_FEATURE_LEVEL_11_0;

// A texture and the views it was made with (each null when the texture has no such use).
struct Texture : std::enable_shared_from_this<Texture> {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;      // sampled (a depth texture: its depth)
    ComPtr<ID3D11ShaderResourceView> stencil;   // a depth texture's stencil, where one was asked for
    ComPtr<ID3D11RenderTargetView> target;      // a colour target
    ComPtr<ID3D11DepthStencilView> depth;       // a depth and stencil target
    ComPtr<ID3D11DepthStencilView> depth_read;  // the same, read-only (sampled while tested)
    ComPtr<ID3D11UnorderedAccessView> storage;  // written by compute
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::uint32_t levels = 1u;
    std::uint32_t samples = 1u;
    std::uint64_t allocation_bytes = 0u;
    // A store texture staged as one or two channels (1: R8, 2: Rg8) and kept as RGBA8, widened when written: Direct3D 11
    // views cannot repeat a channel as the other renderers' do (R8 read as rrrr, Rg8 as rrrg).
    std::uint8_t widened = 0u;

    Texture() = default;
    Texture(const Texture&) = delete;
    Texture& operator=(const Texture&) = delete;
};

// How draws bind a buffer.
enum class BufferUse : std::uint8_t {
    Geometry,   // vertices and indices
    Constants,  // the source of windows copied into the slots' own constant buffers (no bind flags: boxed updates work)
    Rows,       // structured buffers of 16-byte elements (t16 the composed rows, t17 the instance table)
    Count
};

// Upload memory: the copy the CPU writes, its address range, and its video-memory buffers by use.
struct Buffer {
    std::byte* shadow = nullptr;  // VirtualAlloc with MEM_WRITE_WATCH
    std::uint64_t size = 0u;      // a multiple of 256
    std::uint64_t address = 0u;   // its first byte in the address space (gpu::Address)
    std::array<ComPtr<ID3D11Buffer>, static_cast<std::size_t>(BufferUse::Count)> gpu{};
    // The video-memory buffer for `use`, made now from the whole copy if there is none (render thread).
    [[nodiscard]] ID3D11Buffer* bound(BufferUse use);
    // A structured view of 16-byte elements from `offset` to the end (render thread; kept until the buffer goes, the
    // oldest dropped past kRowViews).
    [[nodiscard]] ID3D11ShaderResourceView* rows_view(std::uint64_t offset);
    static constexpr std::size_t kRowViews = 64u;
    std::vector<std::pair<std::uint64_t, ComPtr<ID3D11ShaderResourceView>>> row_views;

    Buffer() = default;
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer();
};

// One pipeline's state objects. core::Pipelines (core/pipelines_d3d11.cpp) shares identical state objects between
// pipelines: Direct3D 11 itself returns the same object for the same description.
struct Pipeline {
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;  // null: depth only
    ComPtr<ID3D11InputLayout> input;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11RasterizerState> rasterizer;
    ComPtr<ID3D11DepthStencilState> depth_stencil;
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    std::uint32_t stencil_reference = 0u;
    std::uint32_t sample_mask = 0xFFFFFFFFu;
    std::uint64_t vertex_id = 0u;  // the programs' ids (the names of their files in src/render/programs), for the draw trace
    std::uint64_t pixel_id = 0u;
};

// A draw's own table (the programs' NEBULA_BOUND_TABLES form): up to kBoundTableSlots views or samplers bound from slot 0
// of the pixel stage. Not owning: the texture store and the sampler cache keep what they name.
inline constexpr std::uint32_t kBoundTableSlots = 16u;
struct BoundTable {
    std::array<void*, kBoundTableSlots> items{};  // ID3D11ShaderResourceView* or ID3D11SamplerState*
    std::uint32_t count = 0u;                     // slots bound (the highest named plus one)
};

// The pipeline formats and what the programs were compiled for (Pipelines::RootLayout on Direct3D 11).
struct RenderLayout {
    DXGI_FORMAT scene_color = DXGI_FORMAT_R10G10B10A2_UNORM;
    DXGI_FORMAT wide_color = DXGI_FORMAT_R16G16B16A16_FLOAT;  // kSceneVariantHdr
    DXGI_FORMAT target_color = DXGI_FORMAT_R8G8B8A8_UNORM;    // kSceneVariantTarget
    DXGI_FORMAT depth = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    DXGI_FORMAT motion = DXGI_FORMAT_R16G16_FLOAT;
    DXGI_FORMAT reactive = DXGI_FORMAT_R8_UNORM;
    DXGI_FORMAT layer = DXGI_FORMAT_R16G16B16A16_FLOAT;
    bool layer_targets = false;
    unsigned max_samples = 1u;
};

// Whether an adapter with `dedicated_bytes` of video memory of its own (DXGI_ADAPTER_DESC1::DedicatedVideoMemory) shares
// the system's memory: an integrated GPU reserves at most a few hundred megabytes, WARP none.
[[nodiscard]] constexpr bool unified_memory(std::uint64_t dedicated_bytes) noexcept {
    return dedicated_bytes < (std::uint64_t{512} << 20u);
}

struct DeviceCaps {
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    bool tearing = false;               // always false: DXGI_FEATURE_PRESENT_ALLOW_TEARING is DXGI 1.5 (Windows 10)
    bool flip_model = false;            // always false: the swap chain is the DXGI 1.0 bit-block-transfer one (WDDM 1.1)
    bool unified_memory = false;        // the adapter has no video memory of its own (DXGI: DedicatedVideoMemory small)
    unsigned max_samples = 1u;          // the most samples a pixel the scene's formats take (MSAA)
    std::uint64_t dedicated_bytes = 0u;
    std::uint32_t vendor = 0u;
    // The optional Direct3D 11.1 constants path (NEBULA_D3D11_PATH: auto, 11_0, 11_1). On only where the device gives
    // ID3D11Device1 / ID3D11DeviceContext1 and reports ConstantBufferOffsetting; the draws' constants are then bound at an
    // offset (*SetConstantBuffers1) instead of being copied into a buffer of the slot's own.
    bool offsetting = false;
    bool partial_update = false;        // ConstantBufferPartialUpdate: UpdateSubresource1 into part of a constant buffer
    bool no_overwrite_constants = false;  // MapNoOverwriteOnDynamicConstantBuffer
    const char* path = "11_0";          // the constants path in use: "11_0" (copies) or "11_1" (offset binds)
};

class Context {
public:
    static Context& get() noexcept;

    // The device on the chosen adapter (`chosen_gpu`: the settings' name, empty for the system's choice) at feature level
    // 11_0 or above. False: failure() says why (an adapter of 10_x is named).
    bool initialize(const std::string& chosen_gpu, bool debug_layer);
    void shutdown() noexcept;
    [[nodiscard]] bool ready() const noexcept { return device_ != nullptr; }
    [[nodiscard]] const std::string& failure() const noexcept { return failure_; }

    // The interfaces: Direct3D 11.0's, always valid on a ready context (feature level 11_0).
    [[nodiscard]] ID3D11Device* device() const noexcept { return device_.Get(); }
    [[nodiscard]] ID3D11DeviceContext* immediate() const noexcept { return immediate_.Get(); }
    [[nodiscard]] IDXGIFactory1* factory() const noexcept { return factory_.Get(); }
    [[nodiscard]] IDXGIAdapter1* adapter() const noexcept { return adapter_.Get(); }
    [[nodiscard]] const DeviceCaps& caps() const noexcept { return caps_; }
    [[nodiscard]] const std::string& device_name() const noexcept { return device_name_; }
    // The debug layer's messages since the last call, written to stderr as [D3D11-LIVE-ERR] / [D3D11-LIVE-WARN];
    // returns how many were stored (0 without the debug layer).
    unsigned report_messages() noexcept;

    // The frame fence (ID3D11Fence where the driver offers ID3D11Device5, else an event query a frame): signal after a
    // frame's last command; completed_value the highest the GPU has passed; wait blocks for one.
    std::uint64_t signal();
    [[nodiscard]] std::uint64_t submitted_value() const noexcept { return submitted_; }
    [[nodiscard]] std::uint64_t completed_value() noexcept;
    bool wait(std::uint64_t value);

    // A texture of `levels` levels with the views `bind` asks for (D3D11_BIND_*); `samples` above one: a multisampled
    // target. `initial`: its levels' contents, one entry a level. Null when the device refuses it.
    [[nodiscard]] std::shared_ptr<Texture> create_texture(std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                                                          DXGI_FORMAT format, std::uint32_t bind, const char* name,
                                                          std::uint32_t samples = 1u,
                                                          const D3D11_SUBRESOURCE_DATA* initial = nullptr);
    // Upload memory of `size` bytes (zeroed), with its address range. Null when the memory cannot be had.
    [[nodiscard]] std::shared_ptr<Buffer> create_buffer(std::uint64_t size, const char* name);
    // Every upload buffer's bytes written since the last call reach the GPU (render thread, before draws that read them).
    void upload_written();

    // Constants the renderer's own draws and dispatches read (render thread): the constant ring, an arena in system
    // memory. Direct3D 11.0 cannot bind a window of a shared constant buffer (Direct3D 11.1's *SetConstantBuffers1), nor
    // map a constant buffer NO_OVERWRITE (a 11.1 option), so the GPU never reads the arena: bind_place copies the piece
    // into a constant buffer of the slot's own when it is bound. A piece is written once, at a place no piece still to
    // be bound holds: before a place comes round again the ring waits on the frame fence for the commands recorded while
    // it held the last piece there. The arena does not grow: a piece of more than a quarter of it is refused.
    struct ConstantPlace {
        ID3D11Buffer* buffer = nullptr;  // null: the piece could not be written; else a token (the arena has no GPU buffer)
        UINT first = 0u;                 // in 16-byte constants (a multiple of 16: 256-byte steps)
        UINT count = 0u;                 // in 16-byte constants (a multiple of 16)
    };
    static constexpr std::size_t kConstantRingBytes = std::size_t{8} << 20u;  // the arena
    // The most 16-byte constants one binding copies: the programs' constant blocks are a dozen constants (View 13, a
    // material 12 at most, a DrawRoot 2); a window cut at this reads as zero past it, as a shorter buffer does.
    static constexpr UINT kMostBoundConstants = 256u;
    // Room for `bytes` (rounded up to 256 bytes; at most a quarter of the arena) to write until end_constants; null
    // when it cannot be had. `place` names it; a range bound from it is at most kMostBoundConstants constants.
    [[nodiscard]] std::byte* begin_constants(std::size_t bytes, ConstantPlace& place);
    void end_constants();
    // `bytes` of `data` (at most 64 KB) as one piece, its rounding up to 256 bytes zeroed.
    [[nodiscard]] ConstantPlace put_constants(const void* data, std::size_t bytes);
    // The ring's generation: one more each time a ring is made (the first). A piece's place names a byte of the ring of
    // its generation (ConstantsWatch reports it).
    [[nodiscard]] std::uint32_t ring_generation() const noexcept { return ring_generation_; }

    // Binds a constant piece at `slot` of the stages in `stages`: its bytes are written (Map DISCARD) into the slot's own
    // DYNAMIC constant buffer, which is bound from byte 0 with the plain calls. A place without a buffer empties the slot.
    void bind_place(unsigned stages, UINT slot, const ConstantPlace& place) noexcept;
    // As bind_place, for the compute stage (slot 0, a scratch buffer of its own). Clears the slot first, then binds, then
    // leaves it clear when `clear_after` is set (ComputeConstants uses this).
    void bind_compute_place(const ConstantPlace& place, bool clear_after) noexcept;
    // Binds the `count` constants from constant `first` of `source` (a Buffer's Constants use: video memory) at `slot` of
    // the stages in `stages`, at most kMostBoundConstants of them: CopySubresourceRegion into the slot's own DEFAULT
    // constant buffer, in the order of the commands around it (the copy is recorded between the draws, so a draw already
    // recorded reads what it was recorded with). A null source or no constants empties the slot.
    void bind_buffer_window(unsigned stages, UINT slot, ID3D11Buffer* source, UINT first, UINT count) noexcept;
    // As bind_buffer_window, but the window's bytes come from `buffer`'s upload memory (system memory) through UpdateSubresource
    // into the slot's next pooled constant buffer: no video-memory copy of the buffer is needed or read. (The upload memory
    // does not change between a flush's start and its draws: the verify run found it equal to the video copy.)
    // NEBULA_D3D11_WINDOWS_FROM_SYSTEM=1 selects it.
    void bind_buffer_window_system(unsigned stages, UINT slot, Buffer* buffer, UINT first, UINT count) noexcept;

    // Counts the constant bindings above make (the renderer prints them now and then): bindings made, and those that fell
    // back to an empty slot because a buffer or its Map was missing.
    // Diagnostic (NEBULA_D3D11_VERIFY=1): reads back `bytes` (at most 4 KB) of the video-memory copy of `buffer` for `use`
    // at `offset` and compares them with the upload memory's own bytes; says what differs. Slow (it waits for the GPU).
    void verify_against_shadow(Buffer* buffer, BufferUse use, std::uint64_t offset, std::uint64_t bytes, const char* label);

    struct Diagnostics {
        std::uint64_t places = 0u, place_failures = 0u, windows = 0u, window_failures = 0u;
        std::uint64_t draws = 0u, flushes = 0u;                          // draws issued, flushes that held any
        std::uint64_t tables_run = 0u, run_real = 0u, run_null = 0u;     // texture tables bound by draws: slots with a texture, slots with the null one
        std::uint64_t table_slots = 0u, table_missed = 0u;               // texture table slots built; those named but reading the null texture
        std::uint64_t views_written = 0u, views_released = 0u, textures_made = 0u, textures_filled = 0u;
        std::uint64_t offset_binds = 0u;                                // bindings made at an offset (the 11.1 path)
        std::uint64_t uploads = 0u, upload_bytes = 0u;                  // upload_written: buffers brought up to date, bytes
        std::uint64_t place_ticks = 0u, window_ticks = 0u;               // inside bind_place, inside the window binds (also in bind_ticks)
        std::uint64_t upload_ticks = 0u, bind_ticks = 0u, present_ticks = 0u;  // QueryPerformanceCounter ticks spent
        std::uint64_t lock_ticks = 0u, watch_ticks = 0u, wait_ticks = 0u;       // in upload_written: the lock, GetWriteWatch; in wait()
        std::uint64_t buffers_watched = 0u, bytes_watched = 0u;                  // buffers whose pages GetWriteWatch read, their bytes
    };
    Diagnostics diag;

    // The address space (gpu::Address): an address's top bits name a buffer and its low kAddressShift bits a byte in it.
    static constexpr unsigned kAddressShift = 40;
    struct BufferOffset {
        Buffer* buffer = nullptr;  // not owned: the buffer's owner keeps it
        std::uint64_t offset = 0;
    };
    [[nodiscard]] BufferOffset resolve(std::uint64_t address) const noexcept {
        const std::uint64_t id = address >> kAddressShift;
        if (id == 0u) {
            return {};
        }
        const AddressPage* page = address_pages_[id >> kAddressPageBits].load(std::memory_order_acquire);
        return {page ? page->slots[id & (kAddressPageSize - 1u)].load(std::memory_order_acquire) : nullptr,
                address & ((std::uint64_t{1} << kAddressShift) - 1u)};
    }
    void release_address(std::uint64_t address) noexcept;

private:
    static constexpr unsigned kAddressPageBits = 12;
    static constexpr std::size_t kAddressPageSize = std::size_t{1} << kAddressPageBits;
    static constexpr std::uint32_t kAddressIds = std::uint32_t{1} << (64u - kAddressShift);
    struct AddressPage {
        std::array<std::atomic<Buffer*>, kAddressPageSize> slots{};
    };
    friend struct Buffer;  // its destructor leaves the upload list
    [[nodiscard]] std::uint64_t register_address(Buffer* buffer);
    [[nodiscard]] bool make_constant_ring(std::size_t bytes);
    // The slot's own constant buffers: slots 0 to 3 of the vertex and pixel stages, and the compute stage's slot 0 (index
    // kComputeScratch). A DYNAMIC one written by Map DISCARD (bind_place), grown to the piece's size; a DEFAULT one of
    // kMostBoundConstants constants that bind_buffer_window copies into.
    static constexpr unsigned kScratchSlots = 5u;
    static constexpr unsigned kComputeScratch = 4u;
    // Each slot has a ring of kScratchPool buffers, and every binding takes the next one: a draw's constants are written into
    // a buffer no draw still queued is reading, so the write never waits for the GPU (one buffer rewritten for every draw
    // made each write wait for the draw before it).
    static constexpr unsigned kScratchPool = 256u;
    struct ScratchEntry {
        ComPtr<ID3D11Buffer> buffer;
        std::size_t bytes = 0u;
    };
    [[nodiscard]] ScratchEntry* dynamic_scratch(unsigned index, std::size_t bytes) noexcept;
    [[nodiscard]] ID3D11Buffer* copy_scratch(unsigned index) noexcept;
    void bind_scratch(unsigned stages, UINT slot, ID3D11Buffer* buffer) noexcept;
    // A DYNAMIC buffer of at least `bytes` that upload_written packs a buffer's written runs into and copies them out of.
    [[nodiscard]] ID3D11Buffer* upload_scratch(std::size_t bytes) noexcept;
    // Size classes (16 KB, 64 KB, 256 KB, 1 MB, 4 MB, then one that grows): a DISCARD of a small upload does not rename a
    // megabyte.
    static constexpr unsigned kUploadClasses = 6u;
    std::array<ComPtr<ID3D11Buffer>, kUploadClasses> upload_scratch_{};
    std::array<std::size_t, kUploadClasses> upload_scratch_bytes_{};
    std::vector<std::pair<std::uint64_t, std::uint64_t>> upload_runs_;  // upload_written's runs: byte begin and end

    // The constant ring. Places count up through every byte ever handed out (ring_written_), a place's offset in the
    // buffer is its count modulo the size. A mark: the count reached by the pieces of the commands a fence value covers.
    struct RingMark {
        std::uint64_t fence = 0u;
        std::uint64_t written = 0u;
    };
    ComPtr<ID3D11Buffer> ring_;         // a token for ConstantPlace::buffer: the arena is ring_arena_, never bound
    std::vector<std::byte> ring_arena_;  // the pieces' bytes
    std::size_t ring_bytes_ = 0u;
    std::uint32_t ring_generation_ = 0u;
    std::uint64_t ring_written_ = 0u;
    std::uint64_t ring_done_ = 0u;     // every byte before this count is read by commands that have run
    std::vector<RingMark> ring_marks_;  // oldest first
    std::size_t ring_piece_at_ = 0u;    // the open piece (begin_constants to end_constants): its offset and size
    std::size_t ring_piece_bytes_ = 0u;
    std::array<std::array<ScratchEntry, kScratchPool>, kScratchSlots> dynamic_scratch_{};
    std::array<std::array<ComPtr<ID3D11Buffer>, kScratchPool>, kScratchSlots> copy_scratch_{};
    std::array<unsigned, kScratchSlots> dynamic_next_{};
    std::array<unsigned, kScratchSlots> copy_next_{};

    ComPtr<IDXGIFactory1> factory_;
    ComPtr<IDXGIAdapter1> adapter_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> immediate_;
    ComPtr<ID3D11Device1> device1_;           // only with caps_.offsetting (the 11.1 constants path)
    ComPtr<ID3D11DeviceContext1> immediate1_;  // as device1_
    ComPtr<ID3D11Buffer> gpu_ring_;           // the arena's mirror in video memory, bound at offsets (caps_.offsetting only)
    ComPtr<ID3D11Fence> fence_;  // null: event queries
    ComPtr<ID3D11InfoQueue> info_queue_;  // the debug layer's, null without it
    HANDLE fence_event_ = nullptr;
    std::vector<ComPtr<ID3D11Query>> fence_queries_;  // by value modulo their count, without ID3D11Fence
    std::uint64_t submitted_ = 0u;
    std::uint64_t completed_ = 0u;
    DeviceCaps caps_{};
    std::string device_name_;
    std::string failure_;
    std::mutex buffers_mutex_;
    std::vector<Buffer*> upload_buffers_;  // every buffer with a system-memory copy
    std::vector<void*> written_pages_;     // upload_written's page list, made once (P-064)
    std::array<std::atomic<AddressPage*>, kAddressIds / kAddressPageSize> address_pages_{};
    std::mutex address_mutex_;
    std::vector<std::uint32_t> free_address_ids_;
    std::uint32_t next_address_id_ = 1;  // 0 is the null address
};

// The stages bind_place binds at. The compute stage's constants are bound by ComputeConstants alone.
inline constexpr unsigned kVertexConstants = 1u;
inline constexpr unsigned kPixelConstants = 2u;

// A diagnostic switch (NEBULA_D3D11_*): on when the variable is set to anything but empty, 0, false, no or off. (Set to 0 it
// is off: a variable that merely exists is not a request.)
inline bool env_flag(const char* name) {
    char value[16]{};
    const DWORD length = GetEnvironmentVariableA(name, value, static_cast<DWORD>(sizeof(value)));
    if (length == 0u) {
        return false;
    }
    if (length >= sizeof(value)) {
        return true;
    }
    return !(_stricmp(value, "0") == 0 || _stricmp(value, "false") == 0 || _stricmp(value, "no") == 0 || _stricmp(value, "off") == 0);
}

// `place` (Context::put_constants) at constant slot `slot` of each stage in `stages`, through the Context's helper
// (`context` is the Context's own immediate context: the call is Context::bind_place).
inline void bind_place(ID3D11DeviceContext* context, unsigned stages, UINT slot, const Context::ConstantPlace& place) {
    (void)context;
    Context::get().bind_place(stages, slot, place);
}

// `place` at constant slot 0 of the compute stage for the dispatches recorded while this lives, and nothing bound there
// before or after them (P-332): the slot is emptied, the piece bound, and the slot emptied again when this goes. No
// compute constant stays bound between the renderer's dispatches. A place without a buffer leaves the slot empty.
class ComputeConstants {
public:
    ComputeConstants(ID3D11DeviceContext* context, const Context::ConstantPlace& place) noexcept {
        (void)context;
        Context::get().bind_compute_place(place, false);
    }
    ~ComputeConstants() {
        Context::get().bind_compute_place({}, true);
    }
    ComputeConstants(const ComputeConstants&) = delete;
    ComputeConstants& operator=(const ComputeConstants&) = delete;
};

}  // namespace galaxy::render::d3d11
