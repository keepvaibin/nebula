// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Direct3D 11's objects as the renderer and its parts hold them: the device and its one immediate context, textures with
// their views, buffers with their place in the renderer's address space, pipelines, a draw's own tables, and the
// frame's fence.
//
// Every call on the immediate context is the render thread's (Direct3D 11 contexts are single-threaded). The other
// threads (texture decoding, pipeline workers) create objects on the device, which is free-threaded.
//
// Upload memory (gpu::create_upload_memory) is system memory the CPU writes through the mapped pointer as on the other back
// ends, pages of one reservation made with MEM_WRITE_WATCH (Context::upload_arena_), and the buffers in video memory
// draws read. Direct3D 11 fixes a buffer's binds
// when it is made, and a constant buffer can be nothing else, so a Buffer has one video-memory buffer for each way draws
// bind it (BufferUse), made at the first such bind from the whole copy. Before the draws that read it run, the pages written
// since the last upload reach each of them (Context::upload_written: one GetWriteWatch over the reservation, then
// UpdateSubresource1 of each run of a buffer's pages with D3D11_COPY_NO_OVERWRITE: a range written in a frame is never one a frame in flight still reads). The shared code
// needs no call of its own.
//
// The plain path (Context::constant_offsets false: a Direct3D 11.0 runtime without ID3D11Device1, as Windows 7 has, or a
// driver without constant buffer offsets, or --diagnostics d3d11-0): no constant buffer is bound at an offset. Each
// range a draw reads is copied, as the shaders declare it (dxbc_constant_counts), into a dynamic constant buffer of its
// own from a pool (Context::plain_constants): a buffer is written again only once the frame fence has passed the frame
// that read it, so its Map(WRITE_DISCARD) never renames memory a queued command still reads.
#pragma once

#include "galaxy/render/gpu_types.h"

#include <d3d11_4.h>
#include <dxgi1_6.h>

#include <array>
#include <map>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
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

    Texture() = default;
    Texture(const Texture&) = delete;
    Texture& operator=(const Texture&) = delete;
};

// How draws bind a buffer.
enum class BufferUse : std::uint8_t {
    Geometry,   // vertices and indices
    Constants,  // constant buffers bound at an offset (VSSetConstantBuffers1: 256-byte steps)
    Rows,       // structured buffers of 16-byte elements (t16 the composed rows, t17 the instance table)
    Count
};

// Upload memory: the copy the CPU writes, its address range, and its video-memory buffers by use.
struct Buffer {
    std::byte* shadow = nullptr;  // whole pages of the upload reservation (Context::upload_arena_)
    std::uint64_t size = 0u;      // a multiple of 256
    std::uint64_t address = 0u;   // its first byte in the address space (gpu::Address)
    std::array<ComPtr<ID3D11Buffer>, static_cast<std::size_t>(BufferUse::Count)> gpu{};
    // The video-memory buffer for `use`, made now from the whole copy if there is none (render thread; `late`: counted
    // as made after the memory's creation).
    [[nodiscard]] ID3D11Buffer* bound(BufferUse use, bool late = true);
    // A structured view of 16-byte elements from `offset` to the end (render thread; kept until the buffer goes, the
    // oldest dropped past kRowViews).
    [[nodiscard]] ID3D11ShaderResourceView* rows_view(std::uint64_t offset);
    // The rows buffer's whole as one unordered-access view of 16-byte elements (the compose pass's, compose_rows.hlsl);
    // null on a device whose rows buffer takes none.
    [[nodiscard]] ID3D11UnorderedAccessView* rows_storage();
    ComPtr<ID3D11UnorderedAccessView> rows_uav;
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
    // The plain path's (d3d11_context.h): the 16-byte constants of b0..b3 either stage reads (dxbc_constant_counts).
    std::array<std::uint16_t, 4> constants{};
};

// The 16-byte constants a shader model 5.0 program (DXBC) declares for each of constant buffers b0..b3
// (dcl_constantbuffer cbN[size]); 0 where it reads none. A buffer it declares in a form this cannot read (shader model
// 5.1 ranges) counts as the most one binding shows (4096).
[[nodiscard]] std::array<std::uint16_t, 4> dxbc_constant_counts(const void* bytes, std::size_t size) noexcept;

// A draw's own table (the programs' NEBULA_BOUND_TABLES form): up to kBoundTableSlots views or samplers bound from slot 0
// of the pixel stage. Not owning: the texture store and the sampler cache keep what they name.
inline constexpr std::uint32_t kBoundTableSlots = 16u;
struct BoundTable {
    std::array<void*, kBoundTableSlots> items{};  // ID3D11ShaderResourceView* or ID3D11SamplerState*
    std::uint32_t count = 0u;                     // slots bound (the highest named plus one)
    // A texture table's views' channel forms (TextureBackend::form_at), four bits a map from map 0: the programs read
    // them (program.hlsli NEBULA_VIEW_FORMS), since Direct3D 11 views cannot repeat a channel.
    std::uint64_t forms = 0u;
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
    bool tearing = false;               // DXGI_FEATURE_PRESENT_ALLOW_TEARING
    bool unified_memory = false;        // the adapter has no video memory of its own (DXGI: DedicatedVideoMemory small)
    bool no_overwrite_constants = false;  // a dynamic constant buffer can be mapped NO_OVERWRITE (D3D11.1 options)
    unsigned max_samples = 1u;          // the most samples a pixel the scene's formats take (MSAA)
    std::uint64_t dedicated_bytes = 0u;
    std::uint32_t vendor = 0u;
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

    [[nodiscard]] ID3D11Device* device() const noexcept { return device_.Get(); }
    [[nodiscard]] ID3D11DeviceContext* immediate() const noexcept { return immediate_.Get(); }
    // The Direct3D 11.1 interfaces; null on a Direct3D 11.0 runtime (Windows 7 without its platform update) and under
    // --diagnostics d3d11-0.
    [[nodiscard]] ID3D11Device1* device1() const noexcept { return device1_.Get(); }
    [[nodiscard]] ID3D11DeviceContext1* immediate1() const noexcept { return immediate1_.Get(); }
    [[nodiscard]] IDXGIFactory1* factory() const noexcept { return factory_.Get(); }
    // DXGI 1.2's factory (CreateSwapChainForHwnd); null on Windows 7 without its platform update.
    [[nodiscard]] IDXGIFactory2* factory2() const noexcept { return factory2_.Get(); }
    // Constant buffers bound at an offset and written in part (Direct3D 11.1 and its driver): the constant ring. False:
    // the plain path (d3d11_context.h).
    [[nodiscard]] bool constant_offsets() const noexcept { return constant_offsets_; }
    // The factory answers IDXGIFactory4 (DXGI 1.4, Windows 10): the flip-model swap chain. False: a bit-block-transfer
    // swap chain (DXGI_SWAP_EFFECT_DISCARD), as Windows 7 has.
    [[nodiscard]] bool flip_model() const noexcept { return flip_model_; }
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
    // False when the device is removed while waiting.
    bool wait(std::uint64_t value);
    static constexpr unsigned long kWaitSliceMs = 500u;  // the fence's wait, between reads of the device's state
    static constexpr unsigned kQuerySleepUs = 100u;      // the event queries' wait, between reads

    // A texture of `levels` levels with the views `bind` asks for (D3D11_BIND_*); `samples` above one: a multisampled
    // target. `initial`: its levels' contents, one entry a level. Null when the device refuses it; `no_memory`, when given,
    // says whether it refused it for want of memory (E_OUTOFMEMORY).
    [[nodiscard]] std::shared_ptr<Texture> create_texture(std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                                                          DXGI_FORMAT format, std::uint32_t bind, const char* name,
                                                          std::uint32_t samples = 1u,
                                                          const D3D11_SUBRESOURCE_DATA* initial = nullptr,
                                                          bool* no_memory = nullptr);
    // Upload memory of `size` bytes (zeroed), with its address range. Null when the memory cannot be had. `use`: its video
    // memory copy for that use made now (Buffer::bound), before upload_written sees the buffer: any thread may call it.
    [[nodiscard]] std::shared_ptr<Buffer> create_buffer(std::uint64_t size, const char* name,
                                                        std::optional<BufferUse> use = std::nullopt);
    // Every upload buffer's bytes written since the last call reach the GPU (render thread, before draws that read them).
    void upload_written();

    // Constants the renderer's own draws and dispatches read (render thread): the constant ring. Each piece is written
    // once, at a place no command still waiting to run reads: before a place comes round again the ring waits on the
    // frame fence for the commands recorded while it held the last piece there (and grows instead, while it is smaller
    // than kConstantRingMostBytes). Where the device maps a dynamic constant buffer NO_OVERWRITE (Direct3D 11.1) the CPU
    // writes the ring in place, else a piece is copied in (UpdateSubresource1, D3D11_COPY_NO_OVERWRITE). Nothing is
    // written with D3D11_MAP_WRITE_DISCARD: one buffer DISCARDed for each of several commands in flight leaves it to the
    // driver to keep every command's copy, and a driver short of video memory gave a queued dispatch a later DISCARD's
    // values (P-242: the sun test's count).
    struct ConstantPlace {
        ID3D11Buffer* buffer = nullptr;  // null: the piece could not be written
        UINT first = 0u;                 // in 16-byte constants (a multiple of 16: 256-byte steps)
        UINT count = 0u;                 // in 16-byte constants (a multiple of 16)
    };
    static constexpr std::size_t kConstantRingBytes = std::size_t{8} << 20u;       // the first ring
    static constexpr std::size_t kConstantRingMostBytes = std::size_t{128} << 20u;  // grown no further: waits instead
    // Room for `bytes` (rounded up to 256 bytes; at most a quarter of the ring, which grows for a larger piece) to write
    // until end_constants; null when it cannot be had. `place` names it; a range bound from it is at most 4096
    // constants (64 KB, the most one binding takes).
    [[nodiscard]] std::byte* begin_constants(std::size_t bytes, ConstantPlace& place);
    void end_constants();
    // `bytes` of `data` (at most 64 KB) as one piece, its rounding up to 256 bytes zeroed.
    [[nodiscard]] ConstantPlace put_constants(const void* data, std::size_t bytes);
    // The plain path (d3d11_context.h; render thread): a constant buffer of at least `shown` bytes (at most 64 KB) holding
    // `bytes` of `data` and zeros after them, bound whole by the draws recorded before the next signal. Null when it
    // cannot be had.
    [[nodiscard]] ID3D11Buffer* plain_constants(const void* data, std::size_t bytes, std::size_t shown);
    // The event queries that stand in for ID3D11Fence: signal waits once that many frames are in flight, so the frames
    // not yet passed are at most this many, with the one being recorded beside them.
    static constexpr std::size_t kFenceQueries = 8u;
    // How many buffers the plain path's pool holds (its buffers made so far, all sizes).
    [[nodiscard]] std::size_t plain_buffers() const noexcept { return plain_made_; }
    // The ring's generation: one more each time a ring is made (the first, and each growth). A piece's place names a
    // byte of the ring of its generation (ConstantsWatch reports it).
    [[nodiscard]] std::uint32_t ring_generation() const noexcept { return ring_generation_; }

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
    // The plain path's pool: buffers of 256 << k bytes, oldest first, each with the fence value of the frame that last read
    // it. A buffer is taken again once the fence has passed that value, else a new one is made.
    struct PlainBuffer {
        ComPtr<ID3D11Buffer> buffer;
        std::uint64_t fence = 0u;
    };
    static constexpr std::size_t kPlainSizes = 9u;  // 256 bytes to 64 KB
    std::array<std::vector<PlainBuffer>, kPlainSizes> plain_pool_{};
    std::array<std::size_t, kPlainSizes> plain_next_{};  // each pool's oldest entry (a ring over its vector)
    std::size_t plain_made_ = 0u;
    ID3D11Buffer* plain_open_ = nullptr;  // the plain path's piece between begin_constants and end_constants
    // A pool buffer of at least `bytes` (at most 64 KB) mapped WRITE_DISCARD at `mapped`: unmapped by the caller.
    [[nodiscard]] ID3D11Buffer* plain_take(std::size_t bytes, std::byte*& mapped);

    // The constant ring. Places count up through every byte ever handed out (ring_written_), a place's offset in the
    // buffer is its count modulo the size. A mark: the count reached by the pieces of the commands a fence value covers.
    struct RingMark {
        std::uint64_t fence = 0u;
        std::uint64_t written = 0u;
    };
    ComPtr<ID3D11Buffer> ring_;
    std::size_t ring_bytes_ = 0u;
    std::uint32_t ring_generation_ = 0u;
    bool ring_mapped_writes_ = false;  // Map NO_OVERWRITE; else ring_copy_ copied in by UpdateSubresource1
    bool ring_fresh_ = true;           // not yet mapped: the first Map is DISCARD (nothing reads it yet)
    std::uint64_t ring_written_ = 0u;
    std::uint64_t ring_done_ = 0u;     // every byte before this count is read by commands that have run
    std::vector<RingMark> ring_marks_;  // oldest first
    std::size_t ring_piece_at_ = 0u;    // the open piece (begin_constants to end_constants): its offset and size
    std::size_t ring_piece_bytes_ = 0u;
    std::vector<std::byte> ring_copy_;

    ComPtr<IDXGIFactory1> factory_;
    ComPtr<IDXGIFactory2> factory2_;
    ComPtr<IDXGIAdapter1> adapter_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> immediate_;
    ComPtr<ID3D11Device1> device1_;
    ComPtr<ID3D11DeviceContext1> immediate1_;
    bool constant_offsets_ = false;
    bool flip_model_ = false;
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
    std::vector<Buffer*> upload_buffers_;  // every buffer with a system-memory copy, by its copy's address
    // The upload memory (P-064): one reservation of kUploadArenaBytes made with MEM_WRITE_WATCH at the first buffer, kept
    // for the process's life. A buffer has whole pages of it, committed when it is made and given back (decommitted,
    // their written state reset) when it goes, so a page is one buffer's; upload_written reads the written pages of all
    // of it below arena_high_ in one GetWriteWatch. arena_free_: the ranges given back, by offset, joined when adjacent.
    static constexpr std::uint64_t kUploadArenaBytes = std::uint64_t{64} << 30u;
    std::byte* upload_arena_ = nullptr;
    std::uint64_t arena_high_ = 0u;
    std::map<std::uint64_t, std::uint64_t> arena_free_;
    [[nodiscard]] std::byte* arena_take(std::uint64_t bytes);  // buffers_mutex_ held; null when it is full
    void arena_give(std::byte* at, std::uint64_t bytes);       // buffers_mutex_ held
    std::vector<void*> written_pages_;     // upload_written's page list, made once (P-064)

public:
    // What upload_written did since the last report (R3.12's measure, P-060 and P-064; diagnostics gpu-passes): its
    // calls, GetWriteWatch calls, pages written, UpdateSubresource1 copies and their bytes, and video-memory buffers made
    // after the memory's creation (Buffer::bound on the render thread, P-297).
    struct UploadCounts {
        std::uint64_t calls = 0u, watch_calls = 0u, pages = 0u, copies = 0u, copy_bytes = 0u, late_buffers = 0u;
    };
    [[nodiscard]] UploadCounts take_upload_counts() {
        std::lock_guard guard(buffers_mutex_);
        const UploadCounts out = upload_counts_;
        upload_counts_ = {};
        return out;
    }
    void count_late_buffer() {
        std::lock_guard guard(buffers_mutex_);
        ++upload_counts_.late_buffers;
    }

private:
    UploadCounts upload_counts_;
    std::array<std::atomic<AddressPage*>, kAddressIds / kAddressPageSize> address_pages_{};
    std::mutex address_mutex_;
    std::vector<std::uint32_t> free_address_ids_;
    std::uint32_t next_address_id_ = 1;  // 0 is the null address
};

// The stages bind_place binds at. The compute stage's constants are bound by ComputeConstants alone.
inline constexpr unsigned kVertexConstants = 1u;
inline constexpr unsigned kPixelConstants = 2u;

// `place` (Context::put_constants) at constant slot `slot` of each stage in `stages`; a place without a buffer unbinds
// the slot. `context` is the immediate context. The plain path's place is a buffer of its own, bound whole.
inline void bind_place(ID3D11DeviceContext* context, unsigned stages, UINT slot, const Context::ConstantPlace& place) {
    if (ID3D11DeviceContext1* const offsets = Context::get().constant_offsets() ? Context::get().immediate1() : nullptr) {
        const bool any = place.buffer != nullptr;
        const UINT* const first = any ? &place.first : nullptr;
        const UINT* const count = any ? &place.count : nullptr;
        if ((stages & kVertexConstants) != 0u) {
            offsets->VSSetConstantBuffers1(slot, 1u, &place.buffer, first, count);
        }
        if ((stages & kPixelConstants) != 0u) {
            offsets->PSSetConstantBuffers1(slot, 1u, &place.buffer, first, count);
        }
        return;
    }
    if ((stages & kVertexConstants) != 0u) {
        context->VSSetConstantBuffers(slot, 1u, &place.buffer);
    }
    if ((stages & kPixelConstants) != 0u) {
        context->PSSetConstantBuffers(slot, 1u, &place.buffer);
    }
}

// `place` at constant slot 0 of the compute stage for the dispatches recorded while this lives, and nothing bound there
// before or after them (P-332): the slot is emptied with the plain call, the piece bound with the offset call (the
// runtime's documented way to have an offset binding taken whatever was bound before), and the slot emptied again when
// this goes. No compute constant stays bound between the renderer's dispatches. A place without a buffer leaves the
// slot empty.
class ComputeConstants {
public:
    ComputeConstants(ID3D11DeviceContext* context, const Context::ConstantPlace& place) noexcept : context_(context) {
        ID3D11Buffer* const none = nullptr;
        context_->CSSetConstantBuffers(0u, 1u, &none);
        if (place.buffer == nullptr) {
            return;
        }
        if (ID3D11DeviceContext1* const offsets = Context::get().constant_offsets() ? Context::get().immediate1() : nullptr) {
            offsets->CSSetConstantBuffers1(0u, 1u, &place.buffer, &place.first, &place.count);
        } else {
            context_->CSSetConstantBuffers(0u, 1u, &place.buffer);  // the plain path's piece: a buffer of its own
        }
    }
    ~ComputeConstants() {
        ID3D11Buffer* const none = nullptr;
        context_->CSSetConstantBuffers(0u, 1u, &none);
    }
    ComputeConstants(const ComputeConstants&) = delete;
    ComputeConstants& operator=(const ComputeConstants&) = delete;

private:
    ID3D11DeviceContext* context_;
};

}  // namespace galaxy::render::d3d11
