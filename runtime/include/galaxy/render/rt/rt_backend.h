// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// What the tracer asks of a graphics API, one implementation per back end (rt/rt_backend_d3d12.cpp, vk/rt_vk_backend.cpp,
// mtl/rt_mtl_backend.mm) and a stand-in for tests (rt/rt_backend_fake.cpp), chosen when the back end is built. Kept small: memory for acceleration structures, their builds, and (later steps)
// a bound scene and compute dispatches. Inline ray queries only, so a back end without ray tracing pipelines can
// provide it. Render thread only.

#include "galaxy/render/gpu_types.h"
#include "galaxy/render/renderer_common.h"
#include "galaxy/render/rt/rt_shaders.h"

#include <cstddef>
#include <cstdint>
#include <span>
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
// Compacted sizes are asked through this many slots a frame.
inline constexpr std::uint32_t kSizeSlots = 1024u;
// What was last named in a frame's commands may go this many frames later (begin_frame has waited for it by then).
inline constexpr std::uint64_t kFramesToRelease = kFramesInFlight + 1u;
// The stretches of a frame's commands the GPU times (Backend::time_mark): the sun pass and the structures'
// builds (the build budget); with the pass times asked for (--diagnostics rt-pass-times, core/rt_walk.h RtPassTimes),
// the walk's passes from the first to the last, and each pass of the frame graph by its node (kTimedPassFirst + node).
inline constexpr unsigned kTimedSun = 0u, kTimedBuilds = 1u, kTimedWalk = 2u, kTimedPassFirst = 3u, kTimedPasses = 64u,
                          kTimedStretches = kTimedPassFirst + kTimedPasses;

// A pass: one of the tracer's compute shaders (rt_shaders.h) and what it binds, by the registers of rt_bindings.hlsli.
// Rg32ui: two uints a pixel, the visibility buffer's word (vis_buffer.h kVisFormat, kWaterVisFormat); R32ui one.
enum class ImageFormat : std::uint8_t { Rgba8, Rgba16f, Rg16f, R16f, R8, Rgb10a2, Rgba32f, Rgba32ui, Rg32ui, R32ui };
inline constexpr std::uint32_t kNoImage = ~0u;
inline constexpr unsigned kPassBuffers = 4u, kPassTextures = 4u, kPassReads = 12u, kPassWrites = 8u;
// Mesh memory a pass reads to know a surface where a ray or a pixel meets it (t21 up): the arenas the scene's meshes
// lie in, then the frame's rows (their matrices).
inline constexpr unsigned kPassMeshArenas = 8u, kPassMeshBuffers = kPassMeshArenas + 1u;
// The counters a pass may add to (u8), read back a frame later: numbers for proofs and diagnostics.
inline constexpr unsigned kCounters = 64u;
// After them, a diagnostic's bins (rt_dev sun_occluders): each sun ray's blocker counted by its item, the item's index
// in the frame's list (kOccluderBins - 1: past the bins); first for the second layer's water surfaces, then for every
// other surface. Cleared and read back only while the diagnostic counts (Backend::count_occluders).
inline constexpr unsigned kOccluderBins = 4096u;
inline constexpr unsigned kCounterWords = kCounters + 2u * kOccluderBins;
// The SHaRC radiance cache's registers (rt_bindings.hlsli): two buffers of the tracer's, each read as a ByteAddressBuffer
// (t30 the hash's keys, t31 the cells' data) by the passes that only look up, and written as an RWByteAddressBuffer (u10,
// u11) by the passes that add radiance and resolve it. Only 32-bit atomics (InterlockedAdd, InterlockedCompareExchange):
// a key is two uint32 halves, so no API needs a 64-bit atomic. A pass never binds one buffer for both a read and a write
// (buffer_for puts a buffer in the use the next passes have for it).
inline constexpr unsigned kSharcHashReadRegister = 30u, kSharcDataReadRegister = 31u;
inline constexpr unsigned kSharcHashWriteRegister = 10u, kSharcDataWriteRegister = 11u;
// The cache's size: 2^20 cells, a hash slot a uint2 key (8 MB), a cell a uint4 of summed radiance and count (16 MB).
inline constexpr std::uint32_t kSharcCells = 1u << 20;
inline constexpr std::uint64_t kSharcHashBytes = std::uint64_t{kSharcCells} * 8u, kSharcDataBytes = std::uint64_t{kSharcCells} * 16u;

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
    std::uint32_t reads[kPassReads] = {kNoImage, kNoImage, kNoImage, kNoImage, kNoImage, kNoImage,
                                       kNoImage, kNoImage, kNoImage, kNoImage, kNoImage, kNoImage};  // t9-t20: images of the tracer's
    BufferView mesh[kPassMeshBuffers]{};       // t21-t29: mesh arenas, then the rows
    std::uint32_t writes[kPassWrites] = {kNoImage, kNoImage, kNoImage, kNoImage, kNoImage, kNoImage, kNoImage, kNoImage};  // u0-u7
    BufferView constants{};                    // b0: 256-byte aligned, in an upload ring
    BufferView pass_constants{};               // b1: the same
    bool counters = false;                     // u8
    std::uint32_t write_buffer = kNoBuffer;    // u9: a buffer of the tracer's, whole (make_buffer)
    std::uint32_t sharc_hash_read = kNoBuffer;   // t30: a buffer of the tracer's, whole (make_buffer), in read use (buffer_for)
    std::uint32_t sharc_data_read = kNoBuffer;   // t31: the same
    std::uint32_t sharc_hash_write = kNoBuffer;  // u10: a buffer of the tracer's, whole, in write use
    std::uint32_t sharc_data_write = kNoBuffer;  // u11: the same
    TextureView write_texture{};               // u7 in writes[7]'s place: an image of the renderer's (the reactive mask),
                                               // in the use the renderer gave it (Direct3D 12: its format; Vulkan: a
                                               // storage view, general layout)
};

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
    // The tracer can no longer run (Vulkan: a pass the driver refused when begin brought another texture layout): the
    // caller stops it. False on the other APIs, whose passes are all made at the start.
    [[nodiscard]] bool failed() const noexcept;
    // The start's pipelines all made: from then (and only then) the tracer counts as started (rt_active.h) and its
    // passes run. False while they are being made, or when one was refused (`failed`). `wait`: until they are made or
    // refused (a test's start: its pictures traced from the scene's first frame, as when the start made them).
    [[nodiscard]] bool poll() noexcept;
    // The clear layer's passes made too (rt_shader_clear_layer): poll is true once every other pass is made, and the
    // tracer runs without the clear layer (the raster draws its water, glass and crystals) until this is true. True
    // with poll on a start whose pipelines were all made at once (a warm driver cache, the fake).
    [[nodiscard]] bool clear_ready() noexcept;
    void wait() noexcept;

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
    void free_buffer(std::uint32_t buffer) noexcept;
    // Where a buffer of the tracer's starts on the GPU, as a build reads it (build_scene's instances a pass wrote, in
    // build use: buffer_for(buffer, true)). 0 where there is none, or where the back end builds its scene from the CPU's
    // copy of the instances (Metal).
    [[nodiscard]] gpu::Address buffer_address(std::uint32_t buffer) const noexcept;
    // The images and buffers of the tracer's alive, and the memory they take (a long run's report shows no
    // growth).
    struct Live {
        std::uint32_t images = 0u, buffers = 0u;
        std::uint64_t image_bytes = 0u, buffer_bytes = 0u;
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
    // The image as a later pass reads it in a renderer's texture slot (PassBinds::textures: the visibility buffer a pass
    // made, at t6), put in that use. A null texture when there is no such image.
    [[nodiscard]] TextureView image_to_read(std::uint32_t image);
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
    // The milliseconds of one of the GPU's ticks as timed_ticks counts them (0: the device has no timestamps).
    [[nodiscard]] double ms_per_tick() const noexcept;
    // The passes about to be recorded, one after another with no pass between them that reads what another writes
    // (core/rt_walk.h rt_schedule: one level of the frame graph): each image put in the use its pass has for it, and
    // one written again waited for, all in one batch of barriers, so the passes of a level run side by side and their
    // dispatches add none. A dispatch after it changes the use of nothing prepare already changed. Nothing on the APIs
    // whose own tracking places the barriers (Vulkan waits only where a pass reads what one before wrote; Metal).
    void prepare(const PassBinds* passes, std::size_t count);

private:
    struct State;
    State* state_ = nullptr;
};

}  // namespace galaxy::render::rt
