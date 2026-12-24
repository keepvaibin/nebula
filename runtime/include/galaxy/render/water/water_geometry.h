// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The water surfaces' geometry (audit 03 §5.2, §5.5, §6.1; O8): the camera-centred clipmap clipped analytically to the
// body's boundary, the cube-sphere of an OceanSphere or globe, the rail-swept channel of an OceanRing, and a fall's
// closed ribbon. Every surface ends exactly at its body's wall: no triangle past it, no alpha, mask or discard.

#include "galaxy/render/water/water_types.h"

#include <array>
#include <cstdint>
#include <vector>

namespace galaxy::render::water {

// ---------------------------------------------------------------------------------------------------------------
// The body boundary, in the surface frame's plane (u along side, v along front).

// The region a surface may cover: the intersection of its parts. Disc (a bowl's top, a cylinder's top, a sphere area's
// top), the four half-planes of a box, and the bed field's shoreline (water depth > 0).
struct Boundary {
    bool has_disc = false;
    Vec2 disc_centre{};
    float disc_radius = 0.0f;

    bool has_box = false;
    Vec2 box_min{};
    Vec2 box_max{};

    const DepthField* shore = nullptr;  // the shoreline of water that keeps its level: inside where the bed lies below it
    float shore_level = 0.0f;            // the surface height above the frame plane used for the shoreline (rest)
    float shore_slope = 0.0f;            // the shore field's steepest slope (prepare(); 0: measured per call)

    // The arc tolerance: a boundary edge on the disc is split until its sagitta is below this (units) in ring 0; each
    // ring and far-apron square scales it by its quad over ring 0's (a constant error on screen, and a bounded number
    // of triangles a cell for the ring BLAS's fixed slots: water_compute.h kBlasSlotsPerCell).
    float arc_tolerance = 0.02f;

    [[nodiscard]] static Boundary of_body(const FluidBodyDesc& body);
    // Measures what the clearance needs of the shore field (call after setting `shore` by hand).
    void prepare();
    // The signed distance-like value of each part: <= 0 inside. `inside` is all parts <= tolerance.
    [[nodiscard]] float disc_value(Vec2 p) const noexcept;
    [[nodiscard]] float box_value(Vec2 p) const noexcept;
    // The cook stores a bed at or above the surface as 0: the shoreline is where the water is kShoreMinDepth deep.
    static constexpr float kShoreMinDepth = 1.0f;
    [[nodiscard]] float shore_value(Vec2 p) const noexcept;  // kShoreMinDepth minus the water depth (units)
    [[nodiscard]] bool inside(Vec2 p, float tolerance = 1e-3f) const noexcept;
    // A lower bound on the distance from p to the boundary of the convex parts (disc and box): how far p may move and
    // stay inside. The shore part adds its own bound (depth / the field's steepest slope).
    [[nodiscard]] float clearance(Vec2 p) const noexcept;
};

// The bed field's water depth at a frame-plane point (bilinear on the fine level), units; < 0 above the surface;
// kNoBedDepth where no bed lies within reach.
inline constexpr float kNoBedDepth = 1.0e6f;
[[nodiscard]] float depth_at(const DepthField& field, Vec2 p) noexcept;

// ---------------------------------------------------------------------------------------------------------------
// The clipmap (§5.2, O8).

inline constexpr std::uint32_t kClipmapRings = 6;
inline constexpr std::uint32_t kClipmapQuads = 64;      // quads across a ring
inline constexpr float kClipmapInnerQuad = 6.25f;      // ring 0's quad, units
// Morphing (continuous, CDLOD style): a ring's vertices morph to the next ring's grid between these Chebyshev distances
// from the eye, in units of the ring's quad. The outer edge is always fully morphed (it is shared with the next ring).
inline constexpr float kMorphStart = 24.0f;
inline constexpr float kMorphEnd = 30.0f;

[[nodiscard]] constexpr float ring_quad(std::uint32_t ring) noexcept {
    return kClipmapInnerQuad * static_cast<float>(1u << ring);
}

// A ring's snap: its centre in the frame plane, a multiple of twice its quad (so the next ring's grid lines up). The
// snap is the ring's TLAS instance transform (O8): the vertices are ring-local and do not move when the ring follows
// the eye within its cell.
[[nodiscard]] Vec2 ring_centre(std::uint32_t ring, Vec2 eye) noexcept;
// The eye that six rings built for an eye at `built` are drawn for: `eye`, held inside their cell. The snaps nest, so ring 0's cell
// gives every ring's, and rings behind the eye fit together and morph as they did for an eye a little behind.
[[nodiscard]] Vec2 net_eye(Vec2 built, Vec2 eye) noexcept;

// A clipmap vertex, ring-local (24 bytes; water_displace_clipmap.hlsl ClipVertex).
struct ClipVertex {
    Vec2 local{};          // ring-local frame-plane position
    Vec2 morph_target{};   // ring-local position at full morph (itself when pinned)
    float clearance = 0.0f;  // how far the displaced vertex may move sideways and stay inside (units, kClearanceMost at most)
    std::uint32_t flags = 0;
    static constexpr std::uint32_t kOnBoundary = 1u << 0;   // made by the clip: on the wall, never morphs
    static constexpr std::uint32_t kOuterEdge = 1u << 1;    // on the ring's outer edge: always fully morphed
    static constexpr std::uint32_t kPinned = 1u << 2;       // its morph target would leave the body: no morph
};
static_assert(sizeof(ClipVertex) == 24);

// Ten times the farthest the sea draws a vertex. Held to it, a ring no shore is near has the same vertices wherever it lies.
inline constexpr float kClearanceMost = 512.0f;

struct ClipmapRing {
    std::uint32_t ring = 0;
    Vec2 centre{};                    // the snap (TLAS instance transform)
    std::vector<ClipVertex> vertices;
    std::vector<std::uint32_t> indices;
    bool clipped = false;             // the boundary crossed this ring
    bool empty() const noexcept { return indices.empty(); }
};

struct ClipmapOptions {
    bool clip = true;   // false only for the planted fault of T1 (an unclipped grid)
    // The far apron: past ring 5's 64x64 square, squares of doubling quads out to the boundary's bounds, so a body larger
    // than the clipmap (Beach Bowl: 14632 across, ring 5 spans 12800) has no hole at its rim, at log2(extent) squares.
    bool far_apron = true;
    // Each apron square's quads along its hole fan from the shared edge's midpoint to meet the finer square crack-free;
    // false only for the planted fault of the seam test (plain quads: T-junctions).
    bool apron_fans = true;
};

// The six rings of a body's clipmap for an eye at `eye` (frame-plane coordinates). Ring i covers its 64x64 quads
// minus ring i-1's square (no overlap, no gap). Every triangle is clipped to `boundary`; a triangle crossing the wall
// is split at it, the disc's arc followed within its tolerance.
[[nodiscard]] std::array<ClipmapRing, kClipmapRings> build_clipmap(const Boundary& boundary, Vec2 eye,
                                                                   const ClipmapOptions& options = {});
// One of them, and whether the one built for an eye at `was` is another for an eye at `now`: a ring changes with its own centre
// and, for its hole, with the centre of the ring inside it.
[[nodiscard]] ClipmapRing build_clipmap_ring(const Boundary& boundary, Vec2 eye, std::uint32_t ring, const ClipmapOptions& options = {});
[[nodiscard]] bool clipmap_ring_moved(std::uint32_t ring, Vec2 was, Vec2 now) noexcept;

// The region's bounds in the frame plane (the far apron's reach); false for an unbounded region (an open sea).
[[nodiscard]] bool region_bounds(const Boundary& boundary, Vec2& lo, Vec2& hi) noexcept;

// The morph factor of a vertex for an eye (the shader's: water_displace_clipmap.hlsl morph_factor).
[[nodiscard]] float morph_factor(const ClipmapRing& ring, const ClipVertex& v, Vec2 eye) noexcept;
// The vertex's frame-plane position at a morph factor.
[[nodiscard]] Vec2 morphed_position(const ClipmapRing& ring, const ClipVertex& v, float morph) noexcept;

// The checks the T1 test makes: the vertices (at morph 0, 1 and between, and moved sideways by their clearance) and
// triangles of a ring past the boundary.
struct ClipCount {
    std::uint32_t vertices_outside = 0;
    std::uint32_t triangles_outside = 0;
    double area = 0.0;  // the triangles' area at morph 0
};
[[nodiscard]] ClipCount count_outside(const ClipmapRing& ring, const Boundary& boundary, float tolerance);

// ---------------------------------------------------------------------------------------------------------------
// The cube-sphere (§5.2): an OceanSphere's or a globe's one interface, inside and outside alike.

struct SurfaceMesh {
    std::vector<Vec3> positions;
    std::vector<Vec3> normals;
    std::vector<Vec2> coords;      // per kind: sphere (face u, v); channel (across, along); ribbon (across, s)
    std::vector<std::uint32_t> indices;
};

// The subdivisions of each cube face for a sphere of `radius` seen from `distance` (to its centre): edges of about
// `pixels` on screen at `pixels_per_radian`. A power of two in [4, 128].
[[nodiscard]] std::uint32_t cube_sphere_subdivisions(float radius, float distance, float pixels_per_radian,
                                                     float pixels = 8.0f) noexcept;
// A watertight cube-sphere: 6 faces of n x n quads, the tangent warp (even edges), welded at the faces' seams.
[[nodiscard]] SurfaceMesh build_cube_sphere(Vec3 centre, float radius, std::uint32_t n);

// ---------------------------------------------------------------------------------------------------------------
// The rail-swept channel (§5.2): an OceanRing's water surface.

// A rail point as the game reads it (BezierRail.cpp: a part is pnt0 of point i, pnt2 of point i, pnt1 of point i+1, pnt0
// of point i+1), with the channel's width there and the surface's up.
struct ChannelPoint {
    Vec3 point{};
    Vec3 control_in{};    // pnt1
    Vec3 control_out{};   // pnt2
    float width = 1200.0f;
    Vec3 up{0.0f, 1.0f, 0.0f};
};
struct ChannelDesc {
    std::vector<ChannelPoint> points;
    bool closed = false;
};

inline constexpr std::uint32_t kChannelAcross = 15;   // quads across (§5.2)
// The along spacing: about `pixels` on screen at the point's distance, clamped to [kChannelStepMin, kChannelStepMax].
inline constexpr float kChannelStepMin = 25.0f;
inline constexpr float kChannelStepMax = 600.0f;

// A point and tangent on the rail at parameter t in [0, parts] (part index + local t).
struct RailSample {
    Vec3 position{};
    Vec3 tangent{};
    float width = 0.0f;
    Vec3 up{};
};
[[nodiscard]] RailSample sample_rail(const ChannelDesc& rail, float t) noexcept;
[[nodiscard]] std::uint32_t rail_parts(const ChannelDesc& rail) noexcept;

// The channel's surface for an eye: 15 quads across, the along spacing adaptive to the eye's distance. A closed rail's
// last row is its first (no seam). coords = (across in [-0.5, 0.5] x width, distance along the rail).
[[nodiscard]] SurfaceMesh build_channel(const ChannelDesc& rail, Vec3 eye, float pixels_per_radian, float pixels = 8.0f);

// ---------------------------------------------------------------------------------------------------------------
// The fall ribbon (§6.1-6.3).

inline constexpr float kRibbonRowStep = 25.0f;  // units between rows down the fall

[[nodiscard]] float fall_speed(float v0, float s) noexcept;          // v(s) = sqrt(v0^2 + 2 g s)
[[nodiscard]] float fall_thickness(float s, float drop) noexcept;    // 40 at the lip to 120 at the base
[[nodiscard]] float fall_aeration(float s, float length) noexcept;   // a(s) = 1 - exp(-s / L_a)

// The ribbon vertex the shader reads (waterfall_ribbon.hlsl RibbonVertex): position, normal, the flow (direction *
// v(s)), s and the across coordinate.
struct RibbonVertex {
    Vec3 position{};
    Vec3 normal{};
    Vec3 flow{};
    float s = 0.0f;
    float across = 0.0f;
};
struct RibbonMesh {
    std::vector<RibbonVertex> vertices;
    std::vector<std::uint32_t> indices;
};
// One closed thin volume: front and back sheets (thickness 40 -> 120 about the centre sheet), sides, top and bottom.
// The flow follows the art's scroll projected onto the sheet, turned downward (the art encodes the flow).
[[nodiscard]] RibbonMesh build_ribbon(const WaterfallRibbonDesc& fall);

// True when every edge of the triangle list is shared by exactly two triangles (a closed surface).
[[nodiscard]] bool is_closed(const std::vector<std::uint32_t>& indices, std::uint32_t vertex_count);

}  // namespace galaxy::render::water
