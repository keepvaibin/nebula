// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A stage's water, frame by frame, for the tracer: its fluid pak (cook/fluid_embed.rs, NebulaData/Fluid/<stage>/Fluid.nfld)
// loaded once, the pass's resources begun on the device, and each frame the planner's choices (water_plan.h
// WaterPlanner: which cascades, the ripple step, the bodies seen), the bodies' meshes about the eye (the
// clipmap's rings, a sphere's cube-sphere, a channel's sweep; each rebuilt only when what it depends on moved),
// plan_water_compute's dispatches and their recording (water_gpu_pass.h record_async). What the tracer's walk takes
// from it: the stage's medium (RtFrameInput::water_medium), the falls' table (RtFrameInput::falls at t8) and the ring
// BLAS refits. The render core owns one; its glue calls load on a stage change and record once a frame.

#include "galaxy/render/water/water_compute.h"
#include "galaxy/render/water/water_geometry.h"
#include "galaxy/render/water/water_gpu_pass.h"
#include "galaxy/render/water/water_plan.h"

#include <array>
#include <cstddef>
#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace galaxy::render::rt {

// The line a fall's foot strikes the water along: a point of it every kRtFallPlungeEvery units of its lip.
inline constexpr float kRtFallPlungeEvery = 8.0f;
inline constexpr std::uint32_t kRtFallPlungeLeast = 8u;
inline constexpr std::uint32_t kRtFallPlungeMost = 1024u;

// The game's own waves of the ring of water it moves and Mario's ray rides (OceanRing: the ride's height and normal are theirs):
// its two phases and heights, as its draw lists them (row kRtRingWavesRow of ocean_ring.hlsl's constants). The phases run on
// unwrapped, as the game keeps them (water_common.hlsli ring_height). A bowl's swell is the water's own (water_waves.h kSwell).
inline constexpr std::uint32_t kRtRingWavesRow = 15u;
struct RtSeaWaves {
    bool ring_known = false;
    std::array<float, 4> ring_wave{};   // OceanRing mWaveTheta0, mWaveTheta1, mWaveHeight1, mWaveHeight2
};

// What a frame of the game gives the water (world space, the stage's units).
struct RtWaterContact {
    water::Vec3 last{}, now{};   // world
    float radius = 40.0f;
};
inline constexpr float kRtPlayerRadius = 60.0f;   // Mario's body, units
// The body whose plane the ripple grids lie on: the nearest to `at` that has one (no sphere, no fall); kNoBody for none.
// The body a water draw is the surface of; kNoBody for none (its own water: it stays as drawn). `kind`: a code-drawn sea's, whose
// nearest body of that kind it is. Without one the draw is a model's sheet, its bound about `at` (world, `radius` across half of
// it), and a body owns it where the two surfaces are one: level bodies' planes within kRtSheetOff and over each other. Beach
// Bowl's model carries a flat sheet at the level of its OceanBowl (fluid.tsv superseded); known by its kind alone the sheet was
// nobody's, and stood out of every trough of the swell.
inline constexpr float kRtSheetOff = 25.0f;   // fluid_bodies.rs OWNER_MARGIN
[[nodiscard]] std::uint32_t rt_water_owner(const std::vector<water::FluidBodyDesc>& bodies, std::optional<water::FluidBodyKind> kind, water::Vec3 at,
                                           float radius) noexcept;
[[nodiscard]] std::uint32_t rt_ripple_body(const std::vector<water::FluidBodyDesc>& bodies, water::Vec3 at) noexcept;
struct RtWaterView {
    std::array<float, 16> world_to_clip{};  // row-major, D3D's 0..1 depth (the frustum's)
    water::Vec3 eye{};
    float viewport_height = 1080.0f;        // pixels
    float fov_y = 1.0f;                     // radians
    float near_plane = 10.0f;
    water::Vec3 focus{};                    // Mario: the ripple grids' centre
    double time = 0.0;                      // seconds of display time
    double frame_dt = 1.0 / 60.0;
    bool game_step = false;                 // a game step reached the render thread since the last frame
    std::uint64_t game_step_index = 0u;
    std::uint64_t frame = 0u;               // the frame's number (its parity picks the double buffer)
    std::uint64_t fence_value = 0u;         // the value the async queue signals this frame (counting up)
    RtSeaWaves waves;                       // the game's own waves this step (none known: still water)
    bool water_drawn = false;               // the frame draws water (a body of the stage's or not): it is lit by the sea's waves
    std::vector<RtWaterContact> contacts;   // what else moves near water: where its middle was a game step ago and is now
    // The stage's zones and the layers the chosen scenario placed (nebula_frame_list.h zones; none: not named yet), and
    // the stamp that moves when they do: the falls' table holds the placed bodies' falls (water_pak.h nfld_body_placed).
    std::vector<water::NfldZonePlaced> zones;
    std::uint32_t zones_stamp = 0u;
};

// The frame list's bodies moving through water (nebula_frame_list.h NebulaWaterContact: last[3], now[3], radius,
// reserved: eight 32-bit words each) as the ripples take them: none but at a game step (the list's contacts are the
// step's; a held world or a frame between steps stirs nothing again), at most kRtWaterContactsMost (the game's own
// NEBULA_WATER_CONTACTS_MOST: past it the list is at fault and the rest is left), and none that is not finite or has no
// size. The player is not among them (the ripples take him from the view's focus).
inline constexpr std::uint32_t kRtWaterContactsMost = 64u;
[[nodiscard]] std::vector<RtWaterContact> rt_take_water_contacts(const float (*rows)[8], std::uint32_t count, bool game_step);

// An OceanRing draw's `waves` row into `waves`, from a draw of more than kRtRingWavesRow rows; false for any other kind or too few
// rows (a draw without the row: the waves stay unknown). Rows that are not finite are refused.
bool rt_take_sea_waves(water::FluidBodyKind kind, const float (*rows)[4], std::uint32_t count, RtSeaWaves& waves) noexcept;
// A body's state for the pass (water_gpu_pass.h WaterBodyState): a bowl's swell at the waves' `clock`, a ring's
// phases and heights at its whole rate where they are known; for every other kind, and for waves not known, the still state.
[[nodiscard]] water::WaterBodyState rt_water_body_state(water::FluidBodyKind kind, const RtSeaWaves& waves, float clock) noexcept;

// The points along a fall's foot that stir the water under it.
[[nodiscard]] std::uint32_t rt_fall_plunge(const water::WaterfallRibbonDesc& fall) noexcept;
// A body's rail as the channel builder's (water_geometry.h ChannelDesc): each point's width its first argument where the
// placement gave one (the game's OceanRing point width), else the body's default width (size.x), else 1200.
[[nodiscard]] water::ChannelDesc rt_channel_of(const water::WaterStageData& stage, std::uint32_t body);
// The eye in a body's frame plane: (side, front) from its origin.
[[nodiscard]] water::Vec2 rt_body_plane(const water::FluidBodyDesc& body, water::Vec3 world) noexcept;
// The world's clip matrix from the renderer's projection (row-major, clip = P [eye, 1]) and the camera's view (3 x 4
// row-major, twelve floats: eye = V [world, 1]): RtWaterView::world_to_clip. The host's reversed depth (1 at the near plane) only swaps which of
// the frustum's two depth planes is near: the bodies' culling is the same.
[[nodiscard]] std::array<float, 16> rt_water_clip(const float (&projection)[4][4], std::span<const float, 12> view) noexcept;

// A body's still surface for the tracer's hits on its traced rings (rt_common.hlsli rt_ring_normal), in the world: one row
// for a flat body (its normal) or a round one (no normal: its place is the centre), a channel's rail in order for the
// rest, at most kRtWaterRowsMost. A ring's hit cannot read its own triangle (the rings' vertices are bound to no pass).
struct RtWaterRow {
    water::Vec3 place, normal;
};
inline constexpr std::uint32_t kRtWaterRowsMost = 64u;
[[nodiscard]] std::vector<RtWaterRow> rt_water_rows(const water::FluidBodyDesc& body, const water::ChannelDesc& channel);
// Whether a body's rows are a slide's track (Loopdeeloop's, Loopdeeswoop's): its rail falls and turns over, its rows' normals a sixth of a
// turn from the first's or more. A ring that lies level (Sea Slide's) is none.
[[nodiscard]] bool rt_water_slide(std::span<const RtWaterRow> rows) noexcept;

// How far the surface as it is drawn stands over its still level at `at`, a place by it, at `seconds` of display time (RtWaterView::time): a
// sea's swell, under 0 in its hollows; 0 for all other water (a ring's: RtWaterScene::raised). The wind's waves over it are the card's alone.
inline constexpr float kRtRaisedBy = 200.0f;  // a place this far over or under a sea's level is by it
[[nodiscard]] float rt_water_raised(std::span<const water::FluidBodyDesc> bodies, water::Vec3 at, double seconds) noexcept;

class RtWaterScene {
public:
    RtWaterScene() = default;
    RtWaterScene(const RtWaterScene&) = delete;
    RtWaterScene& operator=(const RtWaterScene&) = delete;

    // A stage's pak (none: a stage without water). The resources of the stage before are freed on `device`.
    [[nodiscard]] water::PakError load(water::WaterGpuDevice& device, std::span<const std::byte> nfld);
    // The same from a stage already made ready (rt_fluid_stage.h; null: a stage without water).
    void load(water::WaterGpuDevice& device, std::shared_ptr<const water::WaterGpuStage> stage);
    void clear(water::WaterGpuDevice& device) noexcept;
    [[nodiscard]] bool loaded() const noexcept { return stage_ != nullptr; }
    [[nodiscard]] bool begun() const noexcept { return begun_; }

    // A frame's water recorded on `device` (which must be recording: its pass's resources are begun the first frame,
    // filled into its commands). Empty when sound (or no stage); else why the frame's water was refused (nothing of it
    // recorded: the walk then traces last frame's water).
    [[nodiscard]] std::vector<std::string> record(water::WaterGpuDevice& device, const RtWaterView& view);

    // The stage's resources made ahead, some a call (WaterGpuPass::begin_stage_some), within the device's frame, while the clipmap
    // bodies' rings are built for an eye at `eye`. True once the first record finds them all made, or they were refused
    // (that record then says so), or there is no stage.
    [[nodiscard]] bool warm(water::WaterGpuDevice& device, water::Vec3 eye, const std::chrono::steady_clock::time_point* until);

    // The walk's inputs: the medium (zero without a stage: the calibrated water), the falls' view (null without falls),
    // the refits the last record asked for.
    [[nodiscard]] const water::RtWaterMedium& medium() const noexcept;
    [[nodiscard]] const void* falls_view(water::WaterGpuDevice& device, std::uint32_t& format) const;
    // The sea's images for the passes (rt_backend.h PassBinds sea), in its order; false before any waves are made.
    struct View {
        const void* texture = nullptr;
        std::uint32_t format = 0u;
    };
    [[nodiscard]] bool sea_views(water::WaterGpuDevice& device, std::array<View, 4>& views) const;
    [[nodiscard]] const std::vector<water::BlasUpdate>& refits() const noexcept { return pass_.refits(); }
    [[nodiscard]] const water::WaterGpuPass& pass() const noexcept { return pass_; }
    [[nodiscard]] const water::WaterComputePlan& last_plan() const noexcept { return plan_; }

    // A body's kind (none past the stage's bodies, or without a stage).
    [[nodiscard]] std::optional<water::FluidBodyKind> body_kind(std::uint32_t body) const noexcept {
        return body < descs_.size() ? std::optional<water::FluidBodyKind>(descs_[body].kind) : std::nullopt;
    }
    // The body a draw is the water of (rt_water_owner over the stage's).
    [[nodiscard]] std::uint32_t owner(std::optional<water::FluidBodyKind> kind, water::Vec3 at, float radius) const noexcept {
        return rt_water_owner(descs_, kind, at, radius);
    }
    // A body's still surface (rt_water_rows; none past the stage's bodies).
    [[nodiscard]] std::span<const RtWaterRow> body_rows(std::uint32_t body) const noexcept {
        return body < bodies_.size() ? std::span<const RtWaterRow>(bodies_[body].rows) : std::span<const RtWaterRow>{};
    }
    // Whether a body's triangles face down into its water: a flat body's lie in its frame's side and front, which turn round the way down; a
    // channel's and a ball's face out of it.
    [[nodiscard]] bool wound_under(std::uint32_t body) const noexcept { return body < bodies_.size() && bodies_[body].clipmap; }
    // rt_water_raised over the stage's, and a ring's own waves (OceanRing's, those Mario swims on) as the last frame recorded drew them: Sea
    // Slide's stand up to 180 units over its rail, and its water drew as from over it with the camera that far under it.
    [[nodiscard]] float raised(water::Vec3 at, double seconds) const;
    // The bed under a body (null past the stage's bodies, or where its stage gives it none).
    [[nodiscard]] const water::DepthField* bed(std::uint32_t body) const noexcept {
        return body < beds_.size() && beds_[body].width != 0u ? &beds_[body] : nullptr;
    }
    // Where a clipmap body's surface ends.
    [[nodiscard]] const water::Boundary* boundary(std::uint32_t body) const noexcept {
        return body < bodies_.size() && bodies_[body].clipmap ? &bodies_[body].boundary : nullptr;
    }

private:
    water::Vec3 last_focus_{};
    water::Vec3 last_eye_{};
    bool focus_known_ = false;
    std::vector<water::WaterBodyState> drawn_;  // each body's waves as the last frame recorded drew them (none before the first), Mario there
    water::Vec3 drawn_focus_{};
    // What a body is drawn with, whole for one place of the eye.
    struct Mesh {
        bool built = false;
        water::Vec3 eye{};
        water::Vec2 plane{};  // a clipmap body's: the eye in its frame plane (clipmap_eye)
        water::WaterBodyGeometry geometry;
    };
    struct Body {
        water::WaterComputeBody compute;
        water::Boundary boundary{};
        bool clipmap = false;
        Mesh mesh;
        water::ChannelDesc channel;
        std::vector<RtWaterRow> rows;  // rt_water_rows
    };
    struct Ask {
        std::uint32_t body = 0u;
        water::Vec2 plane{};
        float urgency = 0.0f;
    };
    using Meshes = std::vector<std::pair<std::uint32_t, Mesh>>;
    void prepare_bodies();
    [[nodiscard]] static float behind(const Body& body, water::Vec3 eye, water::Vec2 plane, float pixels_per_radian) noexcept;
    [[nodiscard]] static Mesh build_mesh(const Body& body, water::Vec3 eye, water::Vec2 plane, float pixels_per_radian);
    void build_meshes(std::vector<Ask> asks, water::Vec3 eye, float pixels_per_radian, std::chrono::microseconds most);
    void take_meshes(std::chrono::microseconds wait);  // building_ is valid after it: not ready yet

    std::shared_ptr<const water::WaterGpuStage> stage_;
    bool refused_ = false;  // the device would not make this stage's resources
    water::WaterGpuPass pass_;
    std::unique_ptr<water::WaterPlanner> planner_;
    std::vector<Body> bodies_;
    // Each body's bed (Fluid.nfld's depth field, WaterStageData::field_of) in its surface frame, width 0 where it has
    // none: the descs' `depth` and so each clipmap Boundary's shoreline point here (sized once a stage, never moved).
    std::vector<water::DepthField> beds_;
    std::vector<water::FluidBodyDesc> descs_;
    std::vector<water::WaterComputeBody> compute_;
    std::vector<water::WaterBodyGeometry> geometry_;
    std::vector<bool> occluded_;
    water::WaterComputePlan plan_{};
    bool begun_ = false;
    std::optional<std::uint32_t> zones_stamp_;   // the zones the falls' table was last made for (none: every fall's)
    bool told_ = false;  // the stage's first plan logged (its dispatches)
    std::future<Meshes> building_;  // last: it reads the bodies, which stay as they are until its meshes are taken
};

}  // namespace galaxy::render::rt
