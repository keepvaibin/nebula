// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// What the tracer asks of a graphics API, one implementation per back end (rt/rt_backend_d3d12.cpp, vk/rt_vk_backend.cpp,
// mtl/rt_mtl_backend.mm) and a stand-in for tests (rt/rt_backend_fake.cpp), chosen when the back end is built. Kept small: memory for acceleration structures, their builds, and (later steps)
// a bound scene and compute dispatches. Inline ray queries only, so a back end without ray tracing pipelines can
// provide it. Render thread only.

#include "galaxy/render/gpu_types.h"
#include "galaxy/render/renderer_common.h"
#include "galaxy/render/rt/rt_shaders.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace galaxy::render::rt {

// The driver takes the tracer's shaders: the measuring pipeline is made from this build's bytes and let go. Logged.
// False when the build holds none for this back end or the driver refuses them.
[[nodiscard]] bool shaders_load(gpu::Device* device);

inline constexpr std::uint32_t kNoBuffer = ~0u;

// A triangle mesh a bottom-level structure is built from, in buffers the renderer already holds. With `own_buffer`,
// its vertices lie in a buffer of the tracer's (make_buffer: a pass wrote them) and `positions` is their byte there.
struct TriangleInput {
    std::uint32_t own_buffer = kNoBuffer;
    gpu::Address positions = 0u;  // three floats at the start of each `position_stride` bytes
    std::uint32_t position_stride = 12u;
    std::uint32_t vertex_count = 0u;
    gpu::Address indices = 0u;  // 0: none, the vertices in threes
    std::uint32_t index_count = 0u;
    std::uint32_t index_bytes = 4u;  // 2 or 4
    // An opacity micromap over its triangles: the micromap (Backend::make_micromap's handle), and the buffer
    // of the tracer's whose byte `micromap_indices` begins one uint a triangle, its index in the micromap.
    std::uint64_t micromap = 0u;
    std::uint32_t micromap_buffer = kNoBuffer;
    std::uint64_t micromap_indices = 0u;
    std::uint32_t micromap_level = 4u;
    bool once = false;  // a ray query names each triangle it crosses once, where otherwise it may name one twice
    [[nodiscard]] std::uint32_t triangles() const noexcept { return (indices != 0u ? index_count : vertex_count) / 3u; }
};

// What an opacity micromap is built from: a buffer of the tracer's (make_buffer) a pass wrote
// (RtShader::Omm): from byte 0 each triangle's states, 4^level of two bits (0 transparent, 1 opaque, 2 and 3 unknown),
// packed from each byte's lowest bit (level 4: 64 bytes a triangle); at `triangles_at` each triangle's 8 bytes (its
// states' first byte, its level as 16 bits, the format 2 = four states as 16 bits); at `indices_at` a uint a triangle
// (its own number). Both offsets are multiples of 256.
struct MicromapInput {
    std::uint32_t buffer = kNoBuffer;
    std::uint32_t triangles = 0u;
    std::uint32_t level = 4u;
    std::uint64_t triangles_at = 0u, indices_at = 0u;
};

// How a structure is built: once and traced often (compacted afterwards), or refitted as its vertices move.
enum class BuildKind : std::uint8_t { Static, Moving };

struct BuildSizes {
    std::uint64_t structure = 0u;       // the most the structure can take
    std::uint64_t build_scratch = 0u;   // working memory of a build
    std::uint64_t update_scratch = 0u;  // and of a refit (Moving)
};

// A range of a page of structure or scratch memory. `size` 0: none.
struct Range {
    std::uint32_t page = 0u;
    std::uint64_t offset = 0u;
    std::uint64_t size = 0u;
    [[nodiscard]] explicit operator bool() const noexcept { return size != 0u; }
};

// A structure in its range. `name`: what an instance of a top-level structure names it by (its address on the GPU).
struct Structure {
    Range range{};
    std::uint64_t name = 0u;
    std::uint64_t handle = 0u;  // Vulkan: its VkAccelerationStructureKHR; Direct3D 12: none
    [[nodiscard]] explicit operator bool() const noexcept { return name != 0u; }
};

// Ranges are aligned to this in both kinds of page (Direct3D 12's structure and scratch alignment; Vulkan's structure
// offsets are multiples of it, and every device's scratch alignment divides it: the limit's required maximum is 256).
inline constexpr std::uint64_t kRangeAlign = 256u;
// The forms of a scene's instances (Backend::instance_form), and the bytes of one in each.
enum class InstanceForm : std::uint32_t { Rows = 0u, MetalIndirect = 1u };
inline constexpr std::uint64_t instance_bytes(InstanceForm form) noexcept { return form == InstanceForm::MetalIndirect ? 72u : 64u; }
// Compacted sizes are asked through this many slots a frame.
inline constexpr std::uint32_t kSizeSlots = 1024u;
// What was last named in a frame's commands may go this many frames later (begin_frame has waited for it by then).
inline constexpr std::uint64_t kFramesToRelease = kFramesInFlight + 1u;
// The stretches of a frame's commands the GPU times (Backend::time_mark): the sun pass and the structures'
// builds (the build budget); with the pass times asked for (--diagnostics rt-pass-times, core/rt_walk.h RtPassTimes),
// the walk's passes from the first to the last, and each of its passes by its node (kTimedPassFirst + node);
// and the tracer's whole work on the graphics queue, from its structures' builds to its last pass (kTimedTracer: the
// graphics side of the queues' spans, Backend::queue_times). kTimedAhead: what the frame drew before the graphics queue's
// wait for the async work, from its first draw to the commands sent there (RtWaterFrame::timed); the tracer's own stretch
// then starts after the wait, so no time the graphics queue stood waiting counts as work.
inline constexpr unsigned kTimedSun = 0u, kTimedBuilds = 1u, kTimedWalk = 2u, kTimedPassFirst = 3u, kTimedPasses = 72u,
                          kTimedTracer = kTimedPassFirst + kTimedPasses, kTimedAhead = kTimedTracer + 1u,
                          kTimedStretches = kTimedAhead + 1u;

// One frame's work on the two queues as the GPU ran it, in milliseconds on one clock both share (Backend::queue_times):
// the tracer's on the graphics queue (kTimedTracer) and the async compute queue's submission (begin_async to
// end_async, each timestamp when every command before it finished). `async` false: the frame sent no async work.
// `aside`: the same of the walk's own passes there (kAsyncWalk).
// `ahead`: the graphics work sent before the wait for it was timed apart (kTimedAhead).
struct QueueTimes {
    double graphics_begin_ms = 0.0, graphics_end_ms = 0.0;
    double async_begin_ms = 0.0, async_end_ms = 0.0;
    bool async = false;
    double aside_begin_ms = 0.0, aside_end_ms = 0.0;
    bool aside = false;
    double ahead_begin_ms = 0.0, ahead_end_ms = 0.0;
    bool ahead = false;
};

// The async compute queue's submissions of a frame (Backend::begin_async), each on commands of its own: the water's simulation, and the walk's
// passes that run beside the graphics queue's (core/rt_walk.h RtSchedule::aside).
inline constexpr unsigned kAsyncWater = 0u, kAsyncWalk = 1u, kAsyncLanes = 2u;

// A pass: one of the tracer's compute shaders (rt_shaders.h) and what it binds, by the registers of rt_bindings.hlsli.
// Rg32ui: two uints a pixel, the visibility buffer's word (vis_buffer.h kVisFormat, kWaterVisFormat); R32ui one.
// Rg32f, R16ui: the water's ripple state and depth fields (programs of their own layout, below). The last five are the denoiser plug-in's
// (rt_nrd_pass.h); Rgba16 and Rg16 hold parts of one.
enum class ImageFormat : std::uint8_t { Rgba8, Rgba16f, Rg16f, R16f, R8, Rgb10a2, Rgba32f, Rgba32ui, Rg32ui, R32ui, Rg32f, R16ui, R11g11b10f, R32f, Rg8, Rgba16, Rg16 };
// The bytes of one texel of a format.
[[nodiscard]] constexpr std::uint32_t image_texel_bytes(ImageFormat format) noexcept {
    switch (format) {
    case ImageFormat::R8: return 1u;
    case ImageFormat::R16f: case ImageFormat::R16ui: case ImageFormat::Rg8: return 2u;
    case ImageFormat::Rgba8: case ImageFormat::Rg16f: case ImageFormat::Rgb10a2: case ImageFormat::R32ui:
    case ImageFormat::R11g11b10f: case ImageFormat::R32f: case ImageFormat::Rg16: return 4u;
    case ImageFormat::Rgba16f: case ImageFormat::Rg32ui: case ImageFormat::Rg32f: case ImageFormat::Rgba16: return 8u;
    case ImageFormat::Rgba32f: case ImageFormat::Rgba32ui: return 16u;
    }
    return 4u;
}
inline constexpr std::uint32_t kNoImage = ~0u;
// The use a pass to come has for one of the tracer's images (Backend::prepare, change): it writes it, or reads it.
struct ImageUse {
    std::uint32_t image = kNoImage;
    bool write = false;
};
// A heap of device memory that placed images share (Backend::make_heap; rt_transient_heap.h).
inline constexpr std::uint32_t kNoHeap = ~0u;
// What an image of the tracer's takes in a heap: its bytes and the alignment its offset needs (Direct3D 12:
// GetResourceAllocationInfo; Vulkan: the image's memory requirements).
struct ImageFootprint {
    std::uint64_t bytes = 0u;
    std::uint64_t alignment = 0u;
};
inline constexpr unsigned kPassBuffers = 4u, kPassTextures = 4u, kPassReads = 12u, kPassWrites = 8u;
// The images a pass reads past those twelve (t36 up): the denoiser's passes alone ask for so many.
inline constexpr unsigned kPassMore = 7u, kPassMoreRegister = 36u, kPassReadsAll = kPassReads + kPassMore;
// The sea's images a pass that meets water reads (t32 up, rt_sea.hlsli; water_gpu_pass.h SeaImages): the wave sets' shift, their
// slopes and the ripples, arrays with every mip, then the stage's beds.
inline constexpr unsigned kPassSea = 4u, kPassSeaRegister = 32u, kPassSeaArrays = 3u;
// Mesh memory a pass reads to know a surface where a ray or a pixel meets it (t21 up): the arenas the scene's meshes
// lie in, then the frame's rows (their matrices).
inline constexpr unsigned kPassMeshArenas = 8u, kPassMeshBuffers = kPassMeshArenas + 1u;
// The counters a pass may add to (u8), read back a frame later: numbers for proofs and diagnostics.
inline constexpr unsigned kCounters = 64u;
// After them, a diagnostic's bins (--diagnostics rt-items, rt-signals), cleared and read back only while one counts
// (Backend::count_occluders).
inline constexpr unsigned kOccluderBins = 4096u;
inline constexpr unsigned kCounterWords = kCounters + 2u * kOccluderBins;
// The SHaRC radiance cache's registers (rt_bindings.hlsli): two buffers of the tracer's, each read as a ByteAddressBuffer
// (t30 the hash's keys, t31 the cells' data) by the passes that only look up, and written as an RWByteAddressBuffer (u10,
// u11) by the passes that add radiance and resolve it. Only 32-bit atomics (InterlockedAdd, InterlockedCompareExchange):
// a key is two uint32 halves, so no API needs a 64-bit atomic. A pass never binds one buffer for both a read and a write
// (buffer_for puts a buffer in the use the next passes have for it).
inline constexpr unsigned kSharcHashReadRegister = 30u, kSharcDataReadRegister = 31u;
inline constexpr unsigned kSharcHashWriteRegister = 10u, kSharcDataWriteRegister = 11u;
// The cache's size: 2^19 cells, a hash slot a uint2 key (4 MB), a cell a uint4 of summed radiance and count and, kSharcCells on, one of
// the direct light beside it (16 MB in all). At most 230 000 are held (the Observatory at 1440p).
inline constexpr std::uint32_t kSharcCells = 1u << 19;
inline constexpr std::uint64_t kSharcHashBytes = std::uint64_t{kSharcCells} * 8u, kSharcDataBytes = std::uint64_t{kSharcCells} * 32u;

// Bytes in a buffer of the renderer's (an upload ring's).
struct BufferView {
    gpu::Address at = 0u;
    std::uint64_t bytes = 0u;
};

// A texture of the renderer's, in a use a compute shader reads. Direct3D 12: its ID3D12Resource and the DXGI_FORMAT to
// read it as. Vulkan: its VkImageView and the VkImageLayout it is in.
struct TextureView {
    void* texture = nullptr;
    std::uint32_t format = 0u;
};

struct PassBinds {
    Structure scene{};                         // t0
    BufferView buffers[kPassBuffers]{};        // t1-t4
    TextureView textures[kPassTextures]{};     // t5-t8
    std::uint32_t reads[kPassReadsAll] = {kNoImage, kNoImage, kNoImage, kNoImage, kNoImage, kNoImage,
                                          kNoImage, kNoImage, kNoImage, kNoImage, kNoImage, kNoImage,   // t9-t20: images of the tracer's
                                          kNoImage, kNoImage, kNoImage, kNoImage, kNoImage, kNoImage, kNoImage};  // t36-t42: more of them
    BufferView mesh[kPassMeshBuffers]{};       // t21-t29: mesh arenas, then the rows
    std::uint32_t writes[kPassWrites] = {kNoImage, kNoImage, kNoImage, kNoImage, kNoImage, kNoImage, kNoImage, kNoImage};  // u0-u7
    TextureView sea[kPassSea]{};               // t32-t35: the sea's images (kPassSea)
    BufferView constants{};                    // b0: 256-byte aligned, in an upload ring
    BufferView pass_constants{};               // b1: the same
    bool counters = false;                     // u8
    std::uint32_t write_buffer = kNoBuffer;    // u9: a buffer of the tracer's, whole (make_buffer)
    bool write_apart = false;                  // the dispatches so marked each write a part of their own of u9 and of the images: they run
                                               // side by side, and beside the one before them
    std::uint32_t groups = kNoBuffer;          // a buffer of the tracer's in read use whose three uint32 at byte `groups_at` are the
    std::uint32_t groups_at = 0u;              // dispatch's groups, counted by a pass before it; none: the groups `dispatch` is given
    std::uint32_t sharc_hash_read = kNoBuffer;   // t30: a buffer of the tracer's, whole (make_buffer), in read use (buffer_for)
    std::uint32_t sharc_data_read = kNoBuffer;   // t31: the same
    std::uint32_t sharc_hash_write = kNoBuffer;  // u10: a buffer of the tracer's, whole, in write use
    std::uint32_t sharc_data_write = kNoBuffer;  // u11: the same
    TextureView write_texture{};               // u7 in writes[7]'s place: an image of the renderer's (the reactive mask),
                                               // in the use the renderer gave it (Direct3D 12: its format; Vulkan: a
                                               // storage view, general layout)
};

// ---- Programs of their own layout: shaders.tsv's `extra` rows (rt_shaders.h rt_extra_shader), each binding what its
// HLSL declares rather than rt_bindings.hlsli's registers: the water's simulation (render/water/water_gpu_pass.h,
// through rt/rt_water_device.h).
//
// A layout is its bindings in order: constants (b, a root CBV / uniform buffer), textures (t, read), buffers (t,
// structured with `stride` bytes an element, raw with 0), read-write textures (u), read-write buffers (u), samplers (s,
// linear, made with the layout). `count` above 1 is an array of views of consecutive mips (a mip chain written at once).
// Direct3D 12: one root signature a layout: constants and buffers root descriptors, the textures one descriptor table,
// the samplers static. Vulkan: one descriptor set a register space, binding reg + the shift its class has
// (compile_rt_shaders.py: t +0, s +100, u +200, b +300); the samplers immutable.
enum class ProgramBind : std::uint8_t { Constants, Texture, Buffer, RwTexture, RwBuffer, Sampler };
enum class ProgramDim : std::uint8_t { None, Tex2D, Tex2DArray, Tex3D, Cube };
enum class ProgramSampler : std::uint8_t { None, Clamp, Wrap };
struct ProgramBinding {
    ProgramBind kind = ProgramBind::Texture;
    std::uint32_t reg = 0u, space = 0u, count = 1u;
    ProgramDim dim = ProgramDim::None;
    ProgramSampler sampler = ProgramSampler::None;
    std::uint32_t stride = 0u;
};
inline constexpr std::uint32_t kNoProgram = ~0u;
inline constexpr std::uint32_t kProgramBindingsMost = 24u;
inline constexpr std::uint32_t kProgramMipsMost = 16u;
inline constexpr std::uint32_t kProgramSpaces = 2u;   // register spaces a layout may use (0 and 1)
// Whether a layout can be made: each binding of a known kind, a texture's dimension given, no register taken twice in
// its class and space, spaces below kProgramSpaces, counts from 1 (above 1 only for read-write textures, at most
// kProgramMipsMost), a sampler's filter named, and at most kProgramBindingsMost bindings. Empty when it can, else why not.
[[nodiscard]] std::string_view program_layout_fault(std::span<const ProgramBinding> layout) noexcept;
// An image of a program's: a 2D image (`layers` above 1: an array; Cube: six layers), or a volume of `depth` slices,
// with `mips` levels (each half the last, at least 1 texel).
struct ProgramImageDesc {
    ImageFormat format = ImageFormat::Rgba16f;
    ProgramDim dim = ProgramDim::Tex2D;
    std::uint32_t width = 0u, height = 0u;
    std::uint32_t layers = 1u, depth = 1u, mips = 1u;
};
// Whether a description can be made: a size, a dimension of an image (2D, array, volume, cube of six square layers),
// layers only on arrays and cubes, depth only on volumes, mips from 1 to kProgramMipsMost and no more than the size
// halves to 1. Empty when it can, else why not.
[[nodiscard]] std::string_view program_image_fault(const ProgramImageDesc& desc) noexcept;
// The bytes of mip 0 of every layer (slice) of an image, tightly packed (make_filled_program_image's texels).
[[nodiscard]] constexpr std::uint64_t program_image_bytes(const ProgramImageDesc& desc) noexcept {
    return std::uint64_t{desc.width} * desc.height * image_texel_bytes(desc.format) *
           (desc.dim == ProgramDim::Tex3D ? desc.depth : desc.dim == ProgramDim::Cube ? 6u : desc.layers);
}
// What a binding is given: an image of a program's from mip `mip` (a texture reads from it to the image's last mip
// that this dispatch does not write; a read-write texture writes mip `mip`, an array of them mips `mip` up), a buffer of
// the tracer's (make_buffer, whole), or a texture of the renderer's (a texture binding: in a use compute reads; a
// read-write one, whole at mip 0: in compute write use, as PassBinds::write_texture's: Direct3D 12 its resource and
// format, Vulkan a storage view in the general layout). `layer`: a 2D
// read-write binding given one layer of an array image (kAllLayers: the image as its binding's dimension sees it whole);
// Direct3D 12 has no 2D view of an array's layer, so the program writes a 2D image of the back end's and a copy puts it in
// the layer, ordered as the write was.
struct ProgramRef {
    enum class Kind : std::uint8_t { None, Image, Buffer, View } kind = Kind::None;
    std::uint32_t handle = kNoImage;
    std::uint32_t mip = 0u;
    std::uint32_t layer = kAllLayers;
    TextureView view{};
    static constexpr std::uint32_t kAllLayers = ~0u;
};
struct ProgramBinds {
    std::array<ProgramRef, kProgramBindingsMost> refs{};   // by binding index in the program's layout
    std::array<BufferView, 2> constants{};                 // the layout's first and second constant blocks: 256-byte
                                                           // aligned, in an upload ring
};

// A dispatch's references checked against its program's layout, every back end's first step (rt_program.cpp): `ok`
// when each reference is of its binding's kind and names an image (its dimension the binding's; a layer only of an
// array, by a 2D read-write binding of one view) or buffer that is there, its mip inside the image, no mip written by two
// bindings and none both read and written; `written`, by binding, the mips a read-write texture binding writes (a mask);
// `read_end`, by binding, where a texture binding's read of a program image stops: its mip up to the first mip written
// here, or the image's last. `image_of` gives an image's description (null: no such image), `buffer_is` whether a
// buffer of the tracer's is there.
struct ProgramCheck {
    bool ok = false;
    const char* why = nullptr;   // not ok: what was refused
    std::uint32_t binding = 0u;  // and at which binding
    std::array<std::uint32_t, kProgramBindingsMost> written{};
    std::array<std::uint32_t, kProgramBindingsMost> read_end{};
};
using ProgramImageOf = const ProgramImageDesc* (*)(const void* context, std::uint32_t handle);
using ProgramBufferIs = bool (*)(const void* context, std::uint32_t handle);
[[nodiscard]] ProgramCheck program_check(std::span<const ProgramBinding> layout, const ProgramBinds& binds, const void* context,
                                         ProgramImageOf image_of, ProgramBufferIs buffer_is) noexcept;

// ---- Programs from outside this build (rt_nrd_library.h: the denoiser plug-in's), all of one shape: a block of constants, the tracer's images they
// read and those they write, in the registers' order, and two clamping samplers, nearest then linear. `bytes`: DXIL on Direct3D 12, SPIR-V on
// Vulkan, on Metal the library that holds the function; they and the names stay where they are while the back end lives. The four places are the
// first register of each kind on Direct3D 12 and the first binding number on Vulkan, the images' in picture_space (a register space, a set), the
// constants' and the samplers' in other_space; on Metal the first index of each kind.
struct ProgramCode {
    const char* name = nullptr;   // one shader's alone: the pipeline caches and a capture's marks know it by this
    const char* entry = nullptr;  // Metal: the function's name in the library
    std::span<const std::uint8_t> bytes{};
    std::uint32_t reads = 0u, writes = 0u, group_x = 8u, group_y = 8u;
    std::uint32_t read_at = 0u, write_at = 0u, constants_at = 0u, sampler_at = 0u;
    std::uint32_t picture_space = 0u, other_space = 1u;
};
inline constexpr std::uint32_t kCodeReadsMost = kPassReadsAll, kCodeWritesMost = kPassWrites, kCodeConstantsMost = 1024u, kStartCodesMost = 48u;
// Whether a back end can make a program of `code`: a name and an entry, some bytes, one image written at least and no more of either kind than the
// most. Empty when it can, else why not (rt_program.cpp).
[[nodiscard]] std::string_view program_code_fault(const ProgramCode& code) noexcept;
// Those a start makes with its own passes, on the same threads: set before the start, at most kStartCodesMost.
inline std::span<const ProgramCode> g_start_codes{};

// Before the device goes: the passes of a start turned off while they were being made go too.
void rt_release_left() noexcept;

class Backend {
public:
    Backend();
    Backend(const Backend&) = delete;
    Backend& operator=(const Backend&) = delete;
    ~Backend();

    // Every pass's pipeline is begun here, but the reference's (rt_shader_made_on_first_use), on threads of their own
    // (poll). False when the device cannot build (the caller checked rt_caps first: then it can); a pass the driver
    // refuses makes `failed` true once poll finds it: a tracer missing a pass is no tracer. `texture_layout`: Vulkan's image array set layout (TextureTable::layout, the renderer's for the
    // device's life), which the passes' pipeline layout names; none there, no tracer. The other APIs ignore it.
    [[nodiscard]] bool start(gpu::Device* device, void* texture_layout = nullptr);
    void stop() noexcept;
    [[nodiscard]] bool started() const noexcept;
    // The tracer can no longer run (a pass the driver refused; Vulkan: also when begin brought another texture layout): the
    // caller stops it.
    [[nodiscard]] bool failed() const noexcept;
    // The start's pipelines all made: from then (and only then) the tracer counts as started (rt_active.h) and its
    // passes run. False while they are being made, or when one was refused (`failed`). `wait`: until they are made or
    // refused (a test's start: its pictures traced from the scene's first frame, as when the start made them).
    [[nodiscard]] bool poll() noexcept;
    void wait() noexcept;
    // Every pass of the table made now (after the start's, which it waits for), the reference's too that are otherwise
    // made at their first dispatch: a device test's proof that the driver takes the whole table. The passes still
    // without a pipeline afterwards (refused by the driver, or no shader bytes); every pass of the table when the
    // tracer was not started. Never while a frame is recorded.
    [[nodiscard]] std::uint32_t make_every_pass();

    [[nodiscard]] BuildSizes sizes(const TriangleInput& input, BuildKind kind) const;

    // A page of memory for structures, or for scratch; ~0u when the device has none left. A page is freed only when
    // nothing recorded can still read it (the caller waits kFramesToRelease frames).
    [[nodiscard]] std::uint32_t make_page(std::uint64_t bytes, bool scratch);
    void free_page(std::uint32_t page) noexcept;

    // The structure object over a range of a structure page, and its end (the range itself stays the caller's).
    [[nodiscard]] Structure make_structure(const Range& range, bool top_level);
    void free_structure(Structure& structure) noexcept;

    // Once a frame, before its first begin: frame slot `frame_slot` (the renderer's) comes round, and the GPU has
    // finished that slot's last frame (what a pass bound there may go).
    void frame(unsigned frame_slot) noexcept;
    // Vulkan: what `descriptors` of begin points at, the renderer's textures as the draws' programs see them (its
    // image array's set and that set's layout). The passes read them as set 1.
    struct TextureTable {
        void* set = nullptr;
        void* layout = nullptr;
    };
    // Recording, into the frame's commands (ID3D12GraphicsCommandList* or VkCommandBuffer, no pass open), in frame slot
    // `frame_slot`: each slot's size answers are kept apart. `descriptors`: where a pass's views go this frame on
    // Direct3D 12 (the renderer's DescriptorRing*; null when only builds follow); Vulkan keeps pools of its own.
    void begin(void* commands, unsigned frame_slot, void* descriptors = nullptr) noexcept;
    // The tracer's commands since begin end here, before the renderer records into `commands` again (Metal closes its
    // acceleration-structure encoder; the other APIs have nothing to close). Nothing when none was begun.
    void end() noexcept;
    // A build into `to` with working memory `scratch`, or with `refit` a refit of `to` in place (Moving structures).
    // Builds between two barriers have ranges of their own in every page.
    void build(const TriangleInput& input, BuildKind kind, const Structure& to, const Range& scratch, bool refit);
    // The top-level structure: its sizes for up to `instances` instances, and its build into `to` (made with
    // `top_level`) from `count` instances lying at `instances` in a buffer of the renderer's (64 bytes each, the layout
    // both APIs share), every structure they name whole.
    [[nodiscard]] BuildSizes scene_sizes(std::uint32_t instances) const;
    void build_scene(gpu::Address instances, std::uint32_t count, const Structure& to, const Range& scratch);
    // What was built before is whole for what follows: a refit of it, a copy of it, a structure over it; and the
    // scratch may be used again.
    void barrier();
    // The compacted size of a Static structure built before the last barrier, into slot `slot` (< kSizeSlots).
    void ask_compacted_size(const Structure& structure, std::uint32_t slot);
    // Makes the sizes asked this frame readable: once, after the frame's last ask_compacted_size.
    void end_size_asks();
    // A slot's answer, once the GPU has finished the frame that asked in frame slot `frame_slot` (the renderer waits for
    // it before the slot's next frame) and until that slot asks again.
    [[nodiscard]] std::uint64_t compacted_size(std::uint32_t slot, unsigned frame_slot) const;
    // The compacted copy of `from` into `to` (a range of that size).
    void compact(const Structure& from, const Structure& to);
    // Opacity micromaps: whether this device builds them; a micromap's sizes (`structure` its own, then its
    // build's scratch); the micromap over a range of a structure page (`handle` and `name` the API's object); and its
    // build, which first waits for the pass's writes and the scratch's last use, and leaves the micromap whole for a
    // structure built over it next (TriangleInput::micromap).
    [[nodiscard]] bool micromaps() const noexcept;
    [[nodiscard]] BuildSizes micromap_sizes(const MicromapInput& input) const;
    [[nodiscard]] Structure make_micromap(const Range& range);
    void free_micromap(Structure& micromap) noexcept;
    void build_micromap(const MicromapInput& input, const Structure& to, const Range& scratch);

    // An image of the tracer's: written by one pass, read by the next; `depth` above 1 a volume of that many slices
    // (Texture3D). kNoImage when the device has no memory. Freed only when nothing recorded can still read it (the
    // caller waits kFramesToRelease frames).
    [[nodiscard]] std::uint32_t make_image(ImageFormat format, std::uint32_t width, std::uint32_t height, const char* name,
                                           std::uint32_t depth = 1u);
    void free_image(std::uint32_t image) noexcept;
    // Placed images (rt_transient_heap.h): an image's footprint in a heap; a heap of `bytes` of device
    // memory for UAV textures (kNoHeap when the device has none left); an image as make_image makes one, but placed at
    // `offset` in `heap` (aligned to its footprint's alignment, inside the heap; kNoImage otherwise), so images whose lives
    // never meet share memory. A heap is freed after its images, once nothing recorded can still read it.
    [[nodiscard]] ImageFootprint image_footprint(ImageFormat format, std::uint32_t width, std::uint32_t height,
                                                 std::uint32_t depth = 1u) const;
    [[nodiscard]] std::uint32_t make_heap(std::uint64_t bytes, const char* name);
    // Whether make_heap of these bytes returns at once. On Direct3D 12 a heap takes 20 us a MB, 10 ms and more for the tracer's
    // at 3840x2160: false while a thread makes it, begun by the first call; make_heap then takes it. Another size, or 0, drops
    // what was made ahead. The others' heaps take a few ms at the most: always true.
    [[nodiscard]] bool heap_ready(std::uint64_t bytes);
    // Whether sizes() returns at once. NVIDIA's Direct3D 12 driver takes 80 ms for a device's first answer: a thread asks that
    // one from the start on, and this is false until it has it. The others answer at once: always true.
    [[nodiscard]] bool sizes_ready() const;
    void free_heap(std::uint32_t heap) noexcept;
    [[nodiscard]] std::uint32_t make_placed_image(std::uint32_t heap, std::uint64_t offset, ImageFormat format, std::uint32_t width,
                                                  std::uint32_t height, const char* name, std::uint32_t depth = 1u);
    // The placed image takes its part of the heap: the work of every image that held any of it is finished and their
    // contents end; it begins with undefined contents, in write use (Direct3D 12: aliasing barriers; Vulkan: a memory
    // dependency on all earlier work and a layout change from undefined). Recorded into the frame's commands; nothing
    // outside a begin.
    void alias(std::uint32_t image);
    // The async compute queue (the water's simulation, the walk's passes aside: core/rt_walk.cpp): whether this device runs one beside the graphics
    // queue; the commands of this frame's async steps (begun on first call in a frame, in frame slot `frame_slot`; null without the queue; the
    // submission `lane` of the frame's, kAsyncWater or kAsyncWalk, one open at a time; null where the API has no such one: Vulkan the walk's);
    // their submission, which signals the queue's timeline fence and returns the value; and the graphics queue's wait
    // for that value before the submission that holds the top-level build. Direct3D 12 records it on `graphics_queue`
    // (ID3D12CommandQueue*: its own compute queue made at the start). Vulkan orders a wait only inside the submission
    // that names it: wait_async keeps the value and the renderer adds async_semaphore() at that value to its next graphics
    // submission; the queue is the renderer's (use_async_queue), a second queue of the graphics family (nothing the tracer
    // owns changes family), refused otherwise. Begin the async commands as the frame's are (begin), then end, then begin
    // the frame's again.
    [[nodiscard]] bool async_compute() const noexcept;
    [[nodiscard]] void* begin_async(unsigned frame_slot, unsigned lane = kAsyncWater);
    [[nodiscard]] std::uint64_t end_async();
    // The async commands open now start once the graphics queue has finished all it was given: it wrote what they take up.
    void async_follows(void* graphics_queue);
    void wait_async(void* graphics_queue, std::uint64_t value);
    void use_async_queue(void* queue, std::uint32_t family) noexcept;
    // Vulkan: the async queue's timeline semaphore (VkSemaphore) and the value wait_async last asked for (null elsewhere).
    [[nodiscard]] void* async_semaphore(std::uint64_t& value) const noexcept;
    // The pass, `groups_x` by `groups_y` groups; true when it was recorded. Nothing, and false, when the shader is not in
    // this build or the driver refused it (told once), no descriptors are given, or no group: what it would write stays
    // unwritten, so a caller that hands its output on (a micromap's input, an image copied out) checks.
    bool dispatch(RtShader shader, const PassBinds& binds, std::uint32_t groups_x, std::uint32_t groups_y);
    // A buffer of the tracer's that passes write and builds or passes read (skinned vertices, the SHaRC cache). kNoBuffer
    // when the device has no memory. `buffer_for` puts it in the use its next commands have for it: written by passes
    // (`builds` false), or read by builds or by passes' t30/t31 (`builds` true).
    [[nodiscard]] std::uint32_t make_buffer(std::uint64_t bytes, const char* name);
    // A buffer of the tracer's holding `bytes` from the CPU (a cooked micromap: rt_omm_upload.h), made as make_buffer
    // makes one (write use, its address a multiple of kRangeAlign) and filled by a copy recorded into the frame's
    // commands now (between begin and end), ordered before every build and pass recorded after it. The CPU's copy of the
    // bytes is held by the back end until no frame in flight can read it. kNoBuffer with no bytes, outside a begin, or when
    // the device has no memory.
    [[nodiscard]] std::uint32_t make_filled_buffer(std::span<const std::uint8_t> bytes, const char* name);
    // An image of the tracer's (make_image's kind: passes read it at a t slot, image_to_read hands it to the renderer)
    // holding `texels` from the CPU, rows of `width` texels top to bottom, tightly packed (width x height x
    // image_texel_bytes(format) bytes in all): a stage's fall table (water_gpu_pass.h, 3 x N RGBA32F). Filled by a copy
    // recorded into the frame's commands now, ordered before every pass recorded after it; the CPU's copy held until no
    // frame in flight can read it. kNoImage with a size that is not the image's, outside a begin, or with no memory.
    [[nodiscard]] std::uint32_t make_filled_image(ImageFormat format, std::uint32_t width, std::uint32_t height,
                                                  std::span<const std::uint8_t> texels, const char* name);
    void free_buffer(std::uint32_t buffer) noexcept;
    // Where a buffer of the tracer's starts on the GPU, as a build reads it (build_scene's instances a pass wrote, in
    // build use: buffer_for(buffer, true)). 0 where there is none. Metal's is an address of the back end's own, which
    // only it reads (its builds and passes resolve it to the buffer).
    [[nodiscard]] gpu::Address buffer_address(std::uint32_t buffer) const noexcept;
    // The form of the scene's instances this back end's build_scene reads, as the instances pass writes them
    // (rt_instances.hlsl g_count's form): Direct3D 12's and Vulkan's 64-byte rows (rt_scene.h Instance), or Metal's
    // 72-byte indirect descriptors (MTLIndirectAccelerationStructureInstanceDescriptor).
    [[nodiscard]] InstanceForm instance_form() const noexcept;
    // The images and buffers of the tracer's alive, and the memory they take (a long run's report shows no
    // growth).
    struct Live {
        std::uint32_t images = 0u, buffers = 0u;
        std::uint64_t image_bytes = 0u, buffer_bytes = 0u;
        std::uint32_t heaps = 0u;       // placed heaps alive, and their memory (a placed image counts none of its own)
        std::uint64_t heap_bytes = 0u;
    };
    [[nodiscard]] Live live() const noexcept;
    // The device memory the OS or driver lets this process use, in bytes (Direct3D 12: the local segment's budget;
    // Vulkan: the largest device-local heap's, both asked of the API at most every 100 ms; Metal: the recommended working
    // set, read once at the device's start); 0 when not known.
    [[nodiscard]] std::uint64_t memory_budget() const noexcept;
    void buffer_for(std::uint32_t buffer, bool builds);
    // What a pass binds to read `bytes` at `at` in a buffer of the renderer's: a view starting where the API lets one
    // start, and where `at` is in it (`offset`, bytes).
    [[nodiscard]] BufferView view_of(gpu::Address at, std::uint64_t bytes, std::uint32_t& offset) const;
    // The image as the renderer's own texture (ID3D12Resource*; vk::Texture*), put in copy-source use: the renderer
    // copies from it in these commands. The next pass that binds it changes its use again.
    [[nodiscard]] void* image_to_copy(std::uint32_t image);
    // The image as a texture of the renderer's that the draws' programs sample (the traced light), put in that use.
    [[nodiscard]] void* image_to_sample(std::uint32_t image);
    // The image as a texture of the renderer's that work outside the tracer writes as a storage image (an upscaler).
    [[nodiscard]] void* image_to_write(std::uint32_t image);
    // The image as a later pass reads it in a renderer's texture slot (PassBinds::textures: the visibility buffer a pass
    // made, at t6), put in that use. A null texture when there is no such image.
    [[nodiscard]] TextureView image_to_read(std::uint32_t image);
    // Programs of their own layout (above). make_program: the pipeline of shaders.tsv's `extra` row `name` over `layout`
    // (program_layout_fault empty), made now; kNoProgram when this build has no such shader, the layout is refused, or
    // the driver refuses either (told once a name). Programs live until stop.
    [[nodiscard]] std::uint32_t make_program(std::string_view name, std::span<const ProgramBinding> layout);
    // An image of a program's (program_image_fault empty), its every mip in write use; kNoImage otherwise or with no
    // memory. The filled kind takes mip 0 of each layer from `texels` (program_image_bytes of them), copied by commands
    // recorded now (between begin and end) before every program recorded after them; kNoImage outside a begin. Freed as
    // make_image's are: once nothing recorded can still read it.
    [[nodiscard]] std::uint32_t make_program_image(const ProgramImageDesc& desc, const char* name);
    [[nodiscard]] std::uint32_t make_filled_program_image(const ProgramImageDesc& desc, std::span<const std::uint8_t> texels, const char* name);
    void free_program_image(std::uint32_t image) noexcept;
    // A program's dispatch, groups_x x groups_y x groups_z groups, into the commands begun last (the frame's, or the async
    // queue's): every image and buffer put in the use its binding has (a texture's mips read, a read-write texture's mip
    // written, a buffer read or written), ordered after every program recorded before that wrote it. A binding given
    // nothing is bound to an empty view (a binding the entry point never reads). False, and nothing recorded, with no
    // such program, no group, an image or buffer that is not there, a reference of the wrong kind or dimension for its
    // binding, a layer of an image that is no array, or a mip both read and written.
    bool dispatch_program(std::uint32_t program, const ProgramBinds& binds, std::uint32_t groups_x, std::uint32_t groups_y,
                          std::uint32_t groups_z);
    // A program from outside this build (ProgramCode): made now, or taken as the start's threads made it (g_start_codes), through the caches the
    // passes use. kNoProgram when it is refused (told once a name). A name made before is the same program. Programs live until stop.
    [[nodiscard]] std::uint32_t make_program_bytecode(const ProgramCode& code);
    // Its dispatch: `images` the tracer's (make_image, make_placed_image), first those read, then those written, as many as the code names; `constants`
    // at most kCodeConstantsMost bytes, 256-byte aligned in an upload ring. Every change of use and every wait between two writes is placed
    // here. False, and nothing recorded, when an image is not there, no such program, no group, or outside a begin.
    bool dispatch_bytecode(std::uint32_t program, std::span<const std::uint32_t> images, const BufferView& constants, std::uint32_t groups_x,
                           std::uint32_t groups_y);
    // What programs wrote to these images and buffers, ordered before what reads them next outside the programs (the
    // tracer's passes, its builds, the renderer): images put in compute read use, buffers in read use.
    void program_reads(std::span<const std::uint32_t> images, std::span<const std::uint32_t> buffers);
    // An image of a program's as a pass reads it in a renderer's texture slot (PassBinds::textures), in compute read use.
    [[nodiscard]] TextureView program_image_to_read(std::uint32_t image);
    // Program images alive and their memory (as live()).
    [[nodiscard]] std::uint32_t program_images_live(std::uint64_t& bytes) const noexcept;
    // The counters: zeroed before the frame's first pass that binds them; `end_counters` makes what was added so far
    // readable (after each pass that counts: the frame's last call holds them all). `read_counters`: the values of
    // the frame slot's last finished frame (zero before one).
    void end_counters();
    void read_counters(unsigned frame_slot, std::uint32_t out[kCounters]) const;
    // The occluder bins (kOccluderBins): counted from the next frame while `on`; read as the counters are (two runs of
    // kOccluderBins: water, then the rest; zero where not counted).
    void count_occluders(bool on) noexcept;
    void read_occluders(unsigned frame_slot, std::uint32_t out[2u * kOccluderBins]) const;
    // The GPU's time over stretches of this frame's commands (kTimedStretches): time_mark(stretch, false) before one,
    // time_mark(stretch, true) after, each once a frame at most. timed_ticks: the stretch's time in the frame slot's
    // last finished frame in the GPU's ticks (the renderer's gpu_ms_per_tick converts), 0 when that frame timed none
    // or the device has no timestamps; reading clears it.
    void time_mark(unsigned stretch, bool end);
    [[nodiscard]] std::uint64_t timed_ticks(unsigned stretch, unsigned frame_slot) const;
    // The ticks from stretch `from`'s first mark to stretch `to`'s end in the frame slot's last finished frame, read
    // before timed_ticks clears either: what lets the walk's passes tile its stretch (rt_walk.cpp read_pass_times). ~0
    // when either was not timed, the end comes first, or the backend times by its own spans (Metal: the encoders').
    [[nodiscard]] std::uint64_t timed_since(unsigned from, unsigned to, unsigned frame_slot) const;
    // The milliseconds of one of the GPU's ticks as timed_ticks counts them (0: the device has no timestamps).
    [[nodiscard]] double ms_per_tick() const noexcept;
    // The frame slot's last finished frame on both queues (QueueTimes), read before its kTimedTracer stretch is (reading
    // that clears it): Direct3D 12 puts each queue's timestamps on the CPU's clock by its own calibration
    // (GetClockCalibration on `graphics_queue`, the renderer's ID3D12CommandQueue*, and on the async queue); Vulkan's
    // queues share the device's time domain. False when the frame did not time the tracer's stretch, or the device has
    // no timestamps. Reading clears the async submission's.
    [[nodiscard]] bool queue_times(unsigned frame_slot, void* graphics_queue, QueueTimes& out) const;
    // The passes about to be recorded, one after another with no pass between them that reads what another writes
    // (core/rt_walk.h rt_schedule: one level of the frame graph): each image put in the use its pass has for it, and
    // one written again waited for, all in one batch of barriers, so the passes of a level run side by side and their
    // dispatches add none. A dispatch after it changes the use of nothing prepare already changed. Nothing on the APIs
    // whose own tracking places the barriers (Vulkan waits only where a pass reads what one before wrote; Metal).
    // `ahead`: images no pass of this level touches and the use a later level has for each. Their change begins with this level's barriers
    // and is waited for where that use comes (Direct3D 12's split barriers), so the card has the levels between to finish it in.
    void prepare(const PassBinds* passes, std::size_t count, std::span<const ImageUse> ahead = {});
    // Every change begun ahead is ended here, and the images of `uses` are put in the use named (each once): before the commands are sent in the
    // middle of a frame, `uses` then what the async queue's passes find (its commands name no use of the raster's), and where a walk's passes end.
    void change(std::span<const ImageUse> uses);

private:
    struct State;
    State* state_ = nullptr;
};

}  // namespace galaxy::render::rt
