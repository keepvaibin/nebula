// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// RtWalk: ray tracing's part of a frame (spec 2.1), the host side of the passes the tracer's shaders make. One RtWalk is
// made when ray tracing starts (RenderCore::rt_start, only after rt_start_allowed said yes) and let go when it stops, so
// with the setting off, on a device that cannot trace, or on Direct3D 11 and Android nothing of it exists: no back end, no
// pages, images or buffers, and the frame schedules no pass (spec row 14). Every entry below also asks rt_active() first.
//
// What a frame does, in order (kRtNodes below declares each pass with what it reads and writes):
//   the structures' builds within a budget (rt::Geometry::frame), the frame's scene (rt::Scene: every instance the game
//   drew, in the scene camera's eye space) and its top-level structure, then the passes:
//     Surface            the G-buffer of what the depth and the visibility map name
//     SharcClear         the radiance cache emptied (first frame, a camera cut, a stage change)
//     SharcUpdate        sparse rays add radiance to the cache's cells          (u10, u11)
//     SharcResolve       the cells' sums folded into averages                  (u10, u11)
//     Sun, Lights, NearRays, Indirect, Reflect, Transmit, Volume, RrGuides: the signals; Indirect, Reflect and Transmit
//     look the cache up at their hits                                                 (t30, t31)
//   The cache's two buffers are the tracer's (Backend::make_buffer, kSharcHashBytes and kSharcDataBytes): written by the
//   three SHaRC passes in write use, then put in read use (Backend::buffer_for) before the first pass that looks up, and
//   back in write use at the next frame's start. No pass binds one buffer for both.
//
// What a frame needs that today's game and renderer do not give is checked, not guessed: with no scene instance, no
// visibility map (the renderer's prepass of the items) or no depth, the frame records no pass and says why once
// (RtFrameReport::why). The registers each pass binds are kRtNodes' columns, in the order rt_bindings.hlsli numbers them.

#include "galaxy/render/affine.h"
#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/rt/rt_backend.h"
#include "render/rt/rt_geometry.h"
#include "render/rt/rt_scene.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <span>
#include <vector>

namespace galaxy::render::core {

// What a pass reads and writes. The first three are the renderer's own textures (PassBinds::textures t5 to t7); the rest
// are images of the tracer's (Backend::make_image), made when the first frame that needs one runs.
enum class RtRes : std::uint8_t {
    None,
    Depth, ItemMap, Motion,  // the renderer's: the scene's depth, the visibility map (item and triangle), the motion vectors
    Guide, Normals, Material, Base, Lift,  // the surfaces (spec 2.1 pass 5)
    SunRaw,
    DiDiffuse, DiSpecular, DiReservoirs, DiReservoirsBefore, DiHitDistance,
    NearRaw,
    GiRaw, GiReservoirs, GiReservoirsBefore,
    ReflectRaw, SpecularMotion,
    TransmitRaw,
    VolumeScatter,
    RrDiffuse, RrSpecular, RrNormalRoughness,  // the denoiser's guides (spec 4.1 tags 5 to 7)
    Count
};
inline constexpr std::size_t kRtResCount = static_cast<std::size_t>(RtRes::Count);

// Which of the cache's resources a pass binds.
enum class RtCache : std::uint8_t { None, Write, Read };

// One pass of the frame graph.
struct RtNode {
    RtShader shader;
    const char* name;
    RtRes reads[rt::kPassReads];    // t9 up, in this order (an external resource goes to its texture slot instead)
    RtRes writes[rt::kPassWrites];  // u0 up
    RtCache cache;
    std::uint8_t divisor;       // the pass's picture is the frame's size over this (1 full, 2 half, 4 quarter)
    bool second_layer;          // runs over the second layer (the nearest blended surface) only
};

// The frame graph in its order, spec 2.1 passes 5 to 9. A resource read must be written by an earlier node or be external
// (rt_walk_tests.cpp checks it for every node). A `Before` resource is the same image as its name's, of the frame before.
inline constexpr RtNode kRtNodes[] = {
    {RtShader::Surface, "surface", {RtRes::Depth, RtRes::ItemMap, RtRes::Motion}, {RtRes::Guide, RtRes::Normals, RtRes::Material, RtRes::Base, RtRes::Lift}, RtCache::None, 1u, false},
    {RtShader::SharcClear, "sharc-clear", {}, {}, RtCache::Write, 1u, false},
    {RtShader::SharcUpdate, "sharc-update", {RtRes::Guide, RtRes::Normals, RtRes::Material}, {}, RtCache::Write, 4u, false},
    {RtShader::SharcResolve, "sharc-resolve", {}, {}, RtCache::Write, 1u, false},
    {RtShader::Sun, "sun", {RtRes::Guide, RtRes::Normals, RtRes::Lift}, {RtRes::SunRaw}, RtCache::None, 1u, false},
    {RtShader::Lights, "lights", {RtRes::Guide, RtRes::Normals, RtRes::Material, RtRes::Motion, RtRes::DiReservoirsBefore},
     {RtRes::DiDiffuse, RtRes::DiSpecular, RtRes::DiReservoirs, RtRes::DiHitDistance}, RtCache::None, 1u, false},
    {RtShader::NearRays, "near", {RtRes::Guide, RtRes::Normals}, {RtRes::NearRaw}, RtCache::None, 1u, false},
    {RtShader::Indirect, "indirect", {RtRes::Guide, RtRes::Normals, RtRes::Material, RtRes::Motion, RtRes::GiReservoirsBefore, RtRes::NearRaw},
     {RtRes::GiRaw, RtRes::GiReservoirs}, RtCache::Read, 1u, false},
    {RtShader::Reflect, "reflect", {RtRes::Guide, RtRes::Normals, RtRes::Material, RtRes::Motion}, {RtRes::ReflectRaw, RtRes::SpecularMotion},
     RtCache::Read, 1u, false},
    {RtShader::Transmit, "transmit", {RtRes::Guide, RtRes::Normals, RtRes::Material, RtRes::SunRaw}, {RtRes::TransmitRaw}, RtCache::Read, 1u, true},
    {RtShader::Volume, "volume", {RtRes::Depth, RtRes::SunRaw}, {RtRes::VolumeScatter}, RtCache::None, 4u, false},
    {RtShader::RrGuides, "rr-guides", {RtRes::Normals, RtRes::Material, RtRes::Base, RtRes::ReflectRaw, RtRes::GiRaw},
     {RtRes::RrDiffuse, RtRes::RrSpecular, RtRes::RrNormalRoughness}, RtCache::None, 1u, false},
};
inline constexpr std::size_t kRtNodeCount = std::size(kRtNodes);

// An image the graph makes: its format, size divisor, and the resource it is the frame before's image of (None: its own).
struct RtResInfo {
    const char* name;
    rt::ImageFormat format;
    std::uint8_t divisor;
    bool history;  // two images, this frame's and the frame before's, by the frame's parity
};
[[nodiscard]] const RtResInfo& rt_res_info(RtRes res) noexcept;
[[nodiscard]] constexpr bool rt_res_external(RtRes res) noexcept {
    return res == RtRes::Depth || res == RtRes::ItemMap || res == RtRes::Motion;
}

// One instance of the frame's scene as the caller (RenderCore) knows it. `rows`: the mesh's space to the scene camera's
// eye space. `key`: the mesh's key in the geometry (rt::Geometry::want). `item`: the words of the item table's entry
// (t1, kItemWords of them), whatever the shaders read of the draw.
inline constexpr std::size_t kRtItemWords = 24u;  // 96 bytes an item (spec 2.1 pass 2)
struct RtInstanceIn {
    float rows[3][4];
    std::uint64_t key = 0u;
    std::uint32_t id = 0u;    // the frame's item (below rt::kItemsMost)
    std::uint32_t mask = 0u;  // rt::kMask*
    std::uint32_t kind = 0u;  // rt::kKind*
    rt::Faces faces = rt::Faces::Both;
    std::array<std::uint32_t, kRtItemWords> item{};
};

// Upload memory of this frame (the renderer's constant ring): written by the CPU, read by the GPU, 256-byte aligned.
struct RtUpload {
    void* cpu = nullptr;
    gpu::Address gpu = 0u;
};
using RtAllocate = std::function<RtUpload(std::size_t bytes, std::size_t alignment)>;

// b0: the frame's constants, one for every pass. The HLSL side mirrors it field for field (the shader lane's header).
struct RtFrameConstants {
    float ray[4];        // rt_eye_ray
    float depth[4];      // rt_eye_z
    float viewport[4];   // the scene's viewport in target pixels
    std::uint32_t frame;      // the frame's number (the noise's turn; parity of the images' pairs)
    std::uint32_t history;    // 1: the images of the frame before are this frame's history
    std::uint32_t reset;      // 1: a cut (spec trap 10): nothing of the frame before is read, the cache was emptied
    std::uint32_t item_count;
    float sun[4];             // xyz: the direction to the one celestial sun in the eye's space; w: tangent of its half angle
    float anchor[4];          // xyz: the cache's grid origin in the world, snapped to its cells; w: a cell's size (trap 2)
    float world_from_eye[3][4];
    float eye_from_before[3][4];  // the frame before's eye space from this frame's (reprojection)
    std::uint32_t width, height, groups_x, groups_y;
    float history_scale;      // clamp(frames a second / 60, 0.5, 4) (trap 7)
    float jitter[2];
    std::uint32_t flags;      // bit 0: the sun is traced; bit 1: the camera is under water
    std::uint32_t buffer_at[4];  // where each of t1 to t4 starts within its view (Backend::view_of's offset): items, sets, lights, emitters
    std::uint32_t reserved[4];
};
static_assert(sizeof(RtFrameConstants) == 256u);

// b1: a pass's own: its layer, a filter's step, the last step, free; four floats each of three values.
struct RtPassConstants {
    std::uint32_t pass[4];
    float value[3][4];
};
static_assert(sizeof(RtPassConstants) == 64u);

// Everything one frame hands the walk.
struct RtFrameInput {
    void* commands = nullptr;      // ID3D12GraphicsCommandList* or VkCommandBuffer, no pass open
    void* descriptors = nullptr;   // Direct3D 12: the renderer's DescriptorRing*
    unsigned frame_slot = 0u;
    std::uint64_t frame_index = 0u;
    unsigned width = 0u, height = 0u;      // the scene's picture in pixels
    rt::TextureView depth{}, item_map{}, motion{};  // the renderer's; a null texture: not there
    rt::BufferView lights{}, emitters{};   // t3, t4: the world light and emitter tables (empty: none this frame)
    std::uint32_t lights_at = 0u, emitters_at = 0u;  // where each starts within its view (Backend::view_of)
    rt::BufferView mesh[rt::kPassMeshBuffers]{};     // t21 up: the mesh arenas, then the frame's rows (renderer's registries)
    bool second_layer = false;             // the prepass drew a second layer (the nearest blended surface a pixel)
    RtAllocate allocate;
    float ray[4]{}, depth_terms[4]{}, viewport[4]{};
    float sun[4]{};                        // xyz 0: no sun
    float world_from_eye[3][4]{}, eye_from_before[3][4]{};
    float history_scale = 1.0f;
    float jitter[2]{};
    bool cut = false;                      // the camera cut or the stage changed: no history, the cache emptied
    bool still = false;                    // the frame shown is the same picture again (pause, a closed wipe: trap 8)
    bool under_water = false;
    std::uint64_t budget_triangles = 0u;   // structures' builds this frame (0: no limit; rt::Geometry::frame)
    std::span<const RtInstanceIn> instances;
};

// What a frame did.
struct RtFrameReport {
    std::uint32_t recorded = 0u;     // passes recorded
    std::uint32_t refused = 0u;      // passes the back end did not record (no shader in this build, or the driver)
    std::uint32_t instances = 0u;    // in the scene
    bool scene = false;              // the top-level structure was built
    const char* why = nullptr;       // the frame recorded no pass: why (null: it did)
    std::array<std::uint8_t, kRtNodeCount> ran{};  // per node: 1 recorded
};

class RtWalk {
public:
    RtWalk() noexcept;
    RtWalk(const RtWalk&) = delete;
    RtWalk& operator=(const RtWalk&) = delete;
    ~RtWalk();

    // Starts the back end and makes the cache's buffers. False, with nothing made, when rt_start_allowed refuses (the
    // setting is off, the device cannot trace, the build holds no shaders) or the device has no memory for the cache.
    [[nodiscard]] bool start(gpu::Device* device, void* texture_layout);
    // The GPU has finished with everything recorded (the caller waited): frees all, stops the back end.
    void stop() noexcept;
    [[nodiscard]] bool started() const noexcept { return backend_.started(); }
    // The tracer cannot go on: the back end failed, or its images could not be made for kGiveUpAfter frames in a row.
    [[nodiscard]] bool gave_up() const noexcept { return backend_.failed() || image_failures_ >= kGiveUpAfter; }

    // A mesh of the renderer's wants a structure of its vertices as they lie, and goes (RenderCore's registry). Cheap and
    // harmless while not started.
    void want(std::uint64_t key, const rt::TriangleInput& input);
    void forget(std::uint64_t key);

    // Once a frame, where the scene's depth is final. Nothing, no allocation, no call into the back end, when rt_active()
    // is false.
    RtFrameReport frame(const RtFrameInput& in);

    [[nodiscard]] rt::Backend& backend() noexcept { return backend_; }
    [[nodiscard]] const rt::Geometry& geometry() const noexcept { return geometry_; }
    [[nodiscard]] std::uint32_t sharc_hash() const noexcept { return sharc_hash_; }
    [[nodiscard]] std::uint32_t sharc_data() const noexcept { return sharc_data_; }
    // The image `res` is made as, in this frame's parity (kNoImage: not made).
    [[nodiscard]] std::uint32_t image(RtRes res) const noexcept;

    // The scene camera's world-to-eye matrix of the frame before (the caller keeps it here; reprojection's eye_from_before).
    Affine34 view_before{};
    bool view_before_known = false;

    static constexpr std::uint32_t kGiveUpAfter = 30u;
    // The cache's passes' groups: one thread a cell (8 x 8 threads a group), the update one thread a 4 x 4 block of pixels.
    static constexpr std::uint32_t kSharcGroupsX = 128u, kSharcGroupsY = 128u;
    static_assert(std::uint64_t{kSharcGroupsX} * kSharcGroupsY * 64u == rt::kSharcCells);

private:
    bool ensure_images(unsigned width, unsigned height, bool layer2);
    void free_images(std::uint64_t frame_index) noexcept;
    void release_retired(std::uint64_t frame_index) noexcept;
    bool bind_node(const RtNode& node, const RtFrameInput& in, rt::PassBinds& binds, unsigned width, unsigned height) const;

    rt::Backend backend_;
    rt::Geometry geometry_{backend_};
    rt::Scene scene_{backend_};
    std::uint32_t sharc_hash_ = rt::kNoBuffer, sharc_data_ = rt::kNoBuffer;
    bool sharc_empty_ = true;  // never written since the start: the first frame empties it
    std::array<std::uint32_t, kRtResCount> images_[2];
    unsigned images_width_ = 0u, images_height_ = 0u;
    bool images_layer2_ = false;
    std::uint32_t parity_ = 0u;
    bool history_ = false;
    std::uint64_t last_frame_ = 0u;
    std::uint32_t image_failures_ = 0u;
    std::vector<std::pair<std::uint64_t, std::uint32_t>> retired_;  // frame, image
    const char* told_ = nullptr;  // the last `why` logged
};

// The passes of a frame in the order they run, or none: false rt_active(), or a frame with nothing to trace. Pure, so a
// test plans without a GPU. `layer2`: the frame has a second layer (blended surfaces).
struct RtPlanInput {
    bool scene = false;
    bool item_map = false;
    bool depth = false;
    bool layer2 = false;
    bool cache_reset = false;
};
struct RtPlan {
    std::array<std::uint8_t, kRtNodeCount> nodes{};  // the nodes' indices in kRtNodes, in order
    std::uint32_t count = 0u;
    const char* why = nullptr;  // count 0: why
};
[[nodiscard]] RtPlan rt_plan(const RtPlanInput& in) noexcept;

}  // namespace galaxy::render::core
