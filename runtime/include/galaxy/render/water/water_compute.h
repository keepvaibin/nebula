// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The water's compute work of one frame, scheduled (audit 03 §5.1-§5.3, O1, O3-O5, O8, O9; audit 05 §13.10). A
// backend-agnostic plan the frame graph records as it is: which dispatch runs on which queue, beside which graphics
// work, in which order, with which barriers, and what each water BLAS and TLAS instance does.
//
// Where the work runs (audit 05 §13.10, measured on the 5090). Compute beside the raster and shadow passes runs 59-76%
// free; beside the denoiser it costs 15-17% more; acceleration-structure refits beside raster are 89-99% free. So every
// water pass (the batched FFT, the fused ripple and wake step, the clipmap and surface displacement, the BLAS refits, the
// light-space caustics, the falls' material and plunge) is submitted on the async compute queue as soon as the game step
// reaches the render thread, overlapped with Pass 2 (visibility) and the shadow maps, and never beside the denoiser.
// The graphics queue waits on one fence (AsyncWait) before frame N's TLAS build; where the queues are separate
// families, each output the graphics queue reads is acquired there (GraphicsAcquire) before its first use. The outputs
// are double-buffered (frame parity), so frame N's compute never writes what frame N-1's graphics still reads. A device
// with no async compute queue runs the same passes on the graphics queue in the same window (serial fallback).
//
// The BLAS (O8). Each clipmap ring is one ring-local BLAS of fixed topology, built once at stage load and only ever
// refitted. The analytic clip (build_clipmap) gives a ring a different mesh wherever its square meets the body's wall,
// so the BLAS is not that mesh's index buffer: it is a non-indexed triangle list of a fixed number of slots, eight a
// grid cell of the ring's square (and of each far-apron square), each slot holding one of the clipped mesh's triangles
// in its cell or, unused, a speck at its cell's centre (blas_slot_corners: never a point). The gather pass
// (water_displace_clipmap.hlsl gather_blas) writes the slots' corners from the displaced vertices each frame; the slot
// map (ring_blas_slots) changes only when the ring snaps, and only in the cells the wall crosses. The clipmap's snap
// (water_geometry.h ring_centre) is the ring's TLAS instance translation, so the vertices stay on a world-fixed lattice
// as the eye moves (no swim) and the translation moves only in whole steps of two quads (no flicker): ring_instance,
// ring_blas_slots and the tests prove all three.
//
// The caustics (O5) take the stage's one sun, Celestial::toward in stage space (galaxy/render/pbr/celestial.h): never
// the camera's light, never a second sun. Their two light-space cascades are snapped to their texels about the focus.

#include "galaxy/render/water/water_geometry.h"
#include "galaxy/render/water/water_types.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace galaxy::pbr {
struct Celestial;
}

namespace galaxy::render::water {

enum class WaterQueue : std::uint8_t { AsyncCompute, Graphics };

// The graphics queue's work of a frame, in order (the frame graph's phases). Water compute overlaps one of them.
enum class GraphicsPhase : std::uint8_t {
    VisibilityAndShadows,  // Pass 2: the visibility buffer and the shadow maps
    TlasBuild,             // frame N's top-level structure
    Lighting,              // the traced and raster lighting
    Denoise,               // the denoiser (the previous frame's overlaps the next frame's start)
    Composite,
};

enum class WaterPass : std::uint8_t {
    FftRows,
    FftColumns,
    FftMips,
    RippleFused,
    DisplaceClipmap,
    DisplaceSurface,
    BlasGather,
    BlasRefit,
    CausticsClear,
    CausticsSplat,
    CausticsResolve,
    RibbonMaterial,
    RibbonPlunge,
};
[[nodiscard]] const char* water_pass_name(WaterPass pass) noexcept;
// Whether the pass is part of the simulation that must never run beside the denoiser (every water pass is).
[[nodiscard]] bool is_wave_pass(WaterPass pass) noexcept;
[[nodiscard]] bool is_water_simulation(WaterPass pass) noexcept;

// The resources the passes write and the graphics queue reads, each double-buffered by frame parity.
enum class WaterResource : std::uint8_t {
    Cascades,         // displacement + slopes, mips (FFT)
    RippleState,      // the ripple and wake grids (ping-pong inside the compute queue)
    RippleShade,
    DisplacedVertices,
    Blas,             // the water BLAS (refitted)
    CausticsAccum,
    Caustics,
    RibbonAtlas,
    Splashes,
    BlasVertices,     // the ring BLAS's slot corners (gather_blas), read by its refit
};
inline constexpr std::uint32_t kWaterResources = 10;

struct ComputeDispatch {
    WaterPass pass = WaterPass::FftRows;
    WaterQueue queue = WaterQueue::AsyncCompute;
    GraphicsPhase overlaps = GraphicsPhase::VisibilityAndShadows;  // the graphics work it runs beside
    const char* shader = "";   // runtime/shaders/water file
    const char* entry = "";
    std::array<std::uint32_t, 3> groups{};
    std::uint32_t body = kNoBody;   // the body (displacement, refit, falls); kNoBody for stage-wide work
    std::uint32_t ring = 0;         // the clipmap ring (DisplaceClipmap, BlasRefit of a clipmap body)
    std::uint32_t cascade = 0;      // the caustics cascade (0 fine, 1 coarse)
    std::uint32_t buffer = 0;       // the copy written
    std::vector<WaterResource> reads;
    std::vector<WaterResource> writes;
    static constexpr std::uint32_t kNoBody = 0xFFFFFFFFu;
};

enum class BlasOp : std::uint8_t { Refit, Rebuild };
struct BlasUpdate {
    std::uint32_t body = 0;
    std::uint32_t ring = 0;      // a clipmap body's ring; 0 for a surface body
    BlasOp op = BlasOp::Refit;
    std::uint32_t primitive_count = 0;   // the ring's fixed slot count (or the surface's triangles): its topology
};

enum class BarrierKind : std::uint8_t {
    ComputeSignal,    // the compute queue signals the frame's fence after its last water dispatch
    AsyncWait,        // the graphics queue waits on that fence before the phase named
    GraphicsAcquire,  // the graphics queue acquires a resource written on the compute family (Vulkan: a queue family
                      // ownership transfer's acquire half; Direct3D 12: the common-state promotion it implies)
    UavToRead,        // serial fallback: one queue, a UAV-to-read barrier before the phase named
};
struct WaterBarrier {
    BarrierKind kind = BarrierKind::AsyncWait;
    WaterQueue queue = WaterQueue::Graphics;
    GraphicsPhase before = GraphicsPhase::TlasBuild;
    std::uint64_t fence_value = 0;
    std::uint32_t buffer = 0;
    std::vector<WaterResource> resources;
};

// A ring's TLAS instance: its translation in the body's frame plane (the clipmap's snap) and in world space.
struct TlasInstanceSnap {
    std::uint32_t body = 0;
    std::uint32_t ring = 0;
    Vec2 plane_translation{};
    Vec3 world_translation{};
};

// The caustics' light space: the stage's sun (Celestial::toward, stage space) and the two cascades about the focus.
struct CausticsCascade {
    float texel = 1.0f;          // units
    std::uint32_t size = 1024;   // texels across
    Vec2 origin{};               // light-space coordinate of texel (0, 0)'s corner, snapped to the texel
    bool run = false;            // recomputed this frame (O5: fine every frame, coarse every second)
};
struct CausticsLight {
    Vec3 toward{};      // toward the sun, unit, stage space (Celestial::toward)
    Vec3 sun_dir{};     // the light's way, toward the bed: -toward
    Vec3 right{};       // light space's axes, perpendicular to sun_dir, fixed by the sun alone
    Vec3 up{};
    std::array<CausticsCascade, 2> cascades{};
};
inline constexpr float kCausticsFineTexel = 1.0f;
inline constexpr float kCausticsCoarseTexel = 4.0f;
inline constexpr std::uint32_t kCausticsSize = 1024;

// The stage's sun for the caustics: the brightest body of the record (by its illuminance's luminance), none for an
// interior stage or one with no body.
[[nodiscard]] std::optional<Vec3> caustics_toward(const galaxy::pbr::Celestial& celestial) noexcept;
// The light space of a sun `toward` (unit, stage space) about `focus` (the player): the axes from the sun alone, each
// cascade's origin snapped to its texel.
[[nodiscard]] CausticsLight caustics_light(Vec3 toward, Vec3 focus) noexcept;

// A clipmap ring's TLAS instance for the eye (the body's frame-plane coordinates): ring_centre's snap.
[[nodiscard]] TlasInstanceSnap ring_instance(const FluidBodyDesc& body, std::uint32_t body_index, std::uint32_t ring, Vec2 eye) noexcept;

// The ring BLAS's fixed layout (O8): eight slots a grid cell; a ring's own 64 x 64 cells, and for the last ring of a
// bounded body each far-apron square's 64 x 64 (their holes' slots stay unused). The slot count bounds the clipped
// triangles of any one cell for every body the game has (the tests sweep the eye over each kind of boundary and count).
inline constexpr std::uint32_t kBlasSlotsPerCell = 8;
inline constexpr std::uint32_t kBlasCellsAcross = kClipmapQuads;
inline constexpr std::uint32_t kBlasNoVertex = 0xFFFFFFFFu;

struct RingBlasLayout {
    std::uint32_t ring = 0;
    std::uint32_t levels = 1;   // the ring's own square, then its far-apron squares
    [[nodiscard]] std::uint32_t cells() const noexcept { return levels * kBlasCellsAcross * kBlasCellsAcross; }
    [[nodiscard]] std::uint32_t triangles() const noexcept { return cells() * kBlasSlotsPerCell; }
};
// The layout of a body's ring: for the last ring of a bounded body as many far-apron squares as any eye in its bounds
// (clipmap_eye) needs, so the slot count never changes while the stage runs.
[[nodiscard]] RingBlasLayout ring_blas_layout(const Boundary& boundary, std::uint32_t ring) noexcept;
// The eye the clipmap of a bounded body is built for: the eye, held inside the body's bounds (the finest rings on the
// water nearest the eye; the raster and the BLAS both take this eye).
[[nodiscard]] Vec2 clipmap_eye(const Boundary& boundary, Vec2 eye) noexcept;

// A ring's slot map: for each slot its three ring vertices (kBlasNoVertex: unused).
struct RingBlasSlots {
    std::vector<std::uint32_t> corners;   // 3 a slot, layout.triangles() slots
    std::uint32_t used = 0;               // slots holding a triangle
    std::uint32_t overflow = 0;           // triangles past their cell's slots (refused: never in the game's bodies)
    std::uint32_t stray = 0;              // triangles outside every cell of the layout (refused)
    std::uint32_t most_in_a_cell = 0;     // the fullest cell's triangles
};
[[nodiscard]] RingBlasSlots ring_blas_slots(const ClipmapRing& ring, const RingBlasLayout& layout);
// A slot's cell centre, ring-local: where its speck sits while it is unused.
[[nodiscard]] Vec2 blas_slot_rest(const RingBlasLayout& layout, std::uint32_t slot) noexcept;
// A slot's corners as the gather writes them (gather_blas is this function): `placed`, its triangle's displaced corners
// off the ring's instance; null: unused. No slot is ever a point: an unused one, at its cell's centre on the rest plane,
// and one whose triangle the morph has folded up, at its first corner, hold a triangle kBlasSpeck of their cell's quad
// across, far under a pixel. A refit may leave out a triangle that was a point when its structure was built (Mesa's
// driver for Intel Arc does), and the sea then has a hole where the triangle opens.
inline constexpr float kBlasSpeck = 1.0e-4f;
[[nodiscard]] std::array<Vec3, 3> blas_slot_corners(const RingBlasLayout& layout, std::uint32_t slot, const std::array<Vec3, 3>* placed,
                                                    Vec3 side, Vec3 front) noexcept;

// What the planner is given.
struct WaterComputeBody {
    std::uint32_t index = 0;
    FluidBodyDesc desc{};
    std::uint32_t surface_vertices = 0;                      // a surface body's (ring, sphere) vertex count
    std::array<std::uint32_t, kClipmapRings> ring_vertices{};  // a clipmap body's rings' vertex counts
    std::array<std::uint32_t, kClipmapRings> ring_blas_triangles{};   // their RingBlasLayout::triangles()
    std::uint32_t surface_triangles = 0;                     // a surface body's (fixed: its mesh never clips)
    bool fall = false;
    std::uint32_t fall_atlas_across = 0;
    std::uint32_t fall_atlas_along = 0;
    std::uint32_t fall_plunge_samples = 0;
};
// Which of its two copies each lasting state was written to last. A state that a frame leaves as it is stays there, however
// many frames pass: its readers take this index and its next step writes the other copy. (Chosen by the frame's number, a
// skipped step read the copy of two steps before, and the sea alternated between two shapes.)
struct WaterCopies {
    std::uint32_t waves = 0u;     // the cascades
    std::uint32_t ripples = 0u;   // the ripple and wake grids and their shade
    bool waves_made = false, ripples_made = false;   // whether it was ever written
};
struct WaterComputeInput {
    WaterCopies last;                 // WaterGpuPass::copies()
    std::uint64_t frame = 0;          // the frame's number: its parity picks the copy of what is written every frame
    std::uint64_t fence_value = 0;    // the value the compute queue signals this frame
    bool async_compute = true;        // the device has an async compute queue
    bool separate_families = true;    // and it is another queue family (Vulkan) than graphics
    std::vector<Vec2> body_eyes;      // per body (index into bodies), the eye in its frame plane
    Vec3 focus{};                     // the caustics' focus (Mario), stage space
    std::optional<Vec3> sun;          // caustics_toward's (none: no caustics)
    // Whether anything this frame reads the caustics image: the raster path's water does (water_enhanced.hlsl,
    // water_froxels.hlsl: WaterGpuPass::record_rt_off); the tracer does not, it lights its water's caustics itself
    // (rt_common.hlsli). False: no caustics pass is planned.
    bool caustics_read = true;
    bool falls_read = true;   // and the falls' material atlas (the raster path's)
};

// Planted faults for the invariant tests (never set in the engine).
struct ComputeFaults {
    bool beside_denoiser = false;    // the FFT and caustics put beside the denoiser
    bool rebuild_blas = false;       // a BLAS rebuilt instead of refitted
    bool drop_async_wait = false;
    bool drop_acquire = false;
    bool stale_buffer = false;       // frame N writes the buffer frame N-1 read
    bool state_by_frame = false;     // the lasting states' copy chosen by the frame's number
    bool unread_caustics = false;    // the caustics planned for a frame that reads none
};

struct WaterComputePlan {
    std::uint64_t frame = 0;
    std::uint32_t buffer = 0;          // the copy of what every frame writes (its vertices, its splashes)
    WaterCopies now;                   // where each lasting state stands after this frame's steps: what every reader binds
    bool ripple_decay = false;         // no one near: the grids come to rest (kRippleRestDamping)
    bool wake_substep = false;         // the wake grid takes its substep with this ripple step
    bool serial = false;               // no async compute queue: every pass on the graphics queue
    std::vector<ComputeDispatch> dispatches;   // in submission order
    std::vector<BlasUpdate> blas;
    std::vector<WaterBarrier> barriers;        // in order
    std::vector<TlasInstanceSnap> instances;   // the clipmap rings' TLAS instances this frame
    std::optional<CausticsLight> caustics;
};

// The frame's plan from the water frame plan (water_plan.h WaterPlanner: the waves, the ripple
// step, the bodies displaced and refitted, the caustics cascades) and the bodies.
[[nodiscard]] WaterComputePlan plan_water_compute(const WaterFramePlan& frame, const std::vector<WaterComputeBody>& bodies,
                                                  const WaterComputeInput& input, const ComputeFaults& faults = {});

// The plan's invariants, each a reason it is refused (empty: the plan is sound):
//   every water dispatch beside Pass 2 (VisibilityAndShadows) and never the denoiser; on the async queue unless serial;
//   every BLAS update a refit of the ring's fixed slot count, one a displaced body's ring, after that ring's
//   displacement and its slot gather;
//   the passes in their dependency order (rows, columns, mips before displacement and caustics; ripple before
//   displacement; clear, splat, resolve; the falls' material before their plunge);
//   one ComputeSignal after the last compute dispatch and one AsyncWait for that fence value before the TLAS build
//   (serial: UavToRead barriers instead, no fence);
//   a GraphicsAcquire before the TLAS build for every resource the compute family wrote, where the families differ;
//   every dispatch writing this frame's buffer (frame parity), not the one the previous frame read;
//   no caustics pass in a frame that reads no caustics (WaterComputeInput::caustics_read).
[[nodiscard]] std::vector<std::string> validate_water_compute(const WaterComputePlan& plan, const std::vector<WaterComputeBody>& bodies,
                                                            const WaterComputeInput& input);

}  // namespace galaxy::render::water
