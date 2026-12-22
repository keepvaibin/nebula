// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The surfaces' vertex displacement (audit 03 §5.3, O8, O9, T4), one thread a vertex, written to the buffer that both
// the raster pass draws and the body's BLAS refits from (ring-local: the clipmap's snap is the TLAS transform).
//
//   displace_clipmap  a planar body's clipmap ring (Beach Bowl, the WaterArea boxes and cylinders, the pools): the
//                     ring-local vertex, morphed toward its coarser neighbour, raised by the gameplay height h0(x, t)
//                     (Beach Bowl's OceanBowlPoint::calcHeightStatic, from the game's constants: W0), plus the detail.
//   gather_blas       the ring BLAS's fixed slots from a ring's displaced vertices (O8: refit, never rebuild).
//   displace_surface  a mesh body (OceanRing's channel, OceanSphere's cube-sphere): the cooked vertex moved along its
//                     normal by h0 (OceanRing's WaterPoint::calcHeight) plus the detail.
//
// The detail is the three FFT cascades, each attenuated by tanh(k d) over the bed's depth d (a wave shorter than the
// depth does not feel the bed; a longer one is damped by it), plus the ripple and wake heights, the whole vector capped
// within 600 units of Mario and the floaters so the visual waterline stays within min(12, 0.2 d) of the gameplay
// surface WaterInfo reports (T4; water_waves.cpp detail_cap and capped_detail, proved by water_tests.cpp).
//
// A clipped vertex never moves sideways past its clearance (the room the clip left it inside the boundary), so the
// displaced mesh stays inside the body (T1; water_geometry.cpp computes the clearance).
//
// Bindings: b0 the constants; t0 the clipmap ring's vertices or the surface's; t1/t2 the cascades' displacement and
// slopes (mipped); t3 the bed's depth field; t4 the ripple shade; s0 a linear wrapping sampler; u0 the displaced
// vertices.
#include "water_optics.hlsli"

struct DisplaceConstants {
    float3 origin;        // the body's surface frame (water_types.h FluidBodyDesc)
    uint kind;            // FluidBodyKind
    float3 side;
    float waves;          // the body's spectrum weight (fluid.tsv)
    float3 up;
    float open_cap;       // the cap far from the anchors; 0: the full spectrum (WaveSpectrum amplitude_cap_open)
    float3 front;
    uint ring;            // the clipmap ring (0-5)
    float2 ring_centre;   // frame plane
    float quad;           // the ring's quad, or a surface's mean edge: units
    uint vertex_count;
    float2 eye;           // the eye in the frame plane
    float bowl_clock;     // the swell's clock (the waves' own) and its share (0: a still sea); OceanRing: its waves' `turns` (ring_height)
    float bowl_share;
    float4 ring_wave;     // OceanRing: theta1, theta2, height1, height2 (WaterPoint)
    float ring_rate;      // OceanRing: the point's mHeight
    uint anchors;         // Mario and the floaters, in g_anchor
    float bowl_radius;    // OceanBowl: its rim, where the sea lies still (bowl_rate)
    float pad0;
    float4 tile;          // the cascades' tiles
    float4 k_mean;        // the cascades' mean wave numbers (CascadeConstants)
    float4 anchor[8];     // xyz world
    DepthFieldView depth;
    RippleView ripple[2];
};
ConstantBuffer<DisplaceConstants> g_displace : register(b0);

struct ClipVertex {
    float2 local;
    float2 morph_target;
    float clearance;
    uint flags;
};
static const uint kOnBoundary = 1u;
static const uint kOuterEdge = 2u;
static const uint kPinned = 4u;
static const uint kClipmapRings = 6u;
static const float kMorphStart = 24.0f;
static const float kMorphEnd = 30.0f;

struct SurfaceVertex {
    float3 position;
    float across;         // OceanRing: across the channel; sphere: unused
    float3 normal;        // OceanRing: how far off its bank is as well (ring_bank_of)
    float along;          // OceanRing: arc length along the rail
};

struct DisplacedVertex {
    float3 position;      // world
    float foam;           // folding + wash
    float3 normal;        // world
    float jacobian;
};

StructuredBuffer<ClipVertex> g_clip : register(t0);
StructuredBuffer<SurfaceVertex> g_surface : register(t0, space1);
Texture2DArray<float4> g_cascade_displacement : register(t1);
Texture2DArray<float2> g_cascade_slopes : register(t2);
Texture2D<uint> g_depth : register(t3);
Texture2DArray<float4> g_ripple_shade : register(t4);
SamplerState g_wrap : register(s0);
RWStructuredBuffer<DisplacedVertex> g_out : register(u0);

static const uint kKindBowl = 0u;
static const uint kKindRing = 1u;
static const uint kKindSphere = 2u;

// water_geometry.cpp morph_factor.
float morph_factor(ClipVertex v) {
    if (g_displace.ring + 1u >= kClipmapRings) {
        return 0.0f;
    }
    if ((v.flags & kOuterEdge) != 0u) {
        return 1.0f;
    }
    const float2 p = g_displace.ring_centre + v.local;
    const float2 d2 = abs(p - g_displace.eye);
    const float d = max(d2.x, d2.y) / g_displace.quad;
    return saturate((d - kMorphStart) / (kMorphEnd - kMorphStart));
}

float anchor_distance(float3 world) {
    float best = 1.0e9f;
    for (uint i = 0; i < g_displace.anchors && i < 8u; ++i) {
        const float3 d = world - g_displace.anchor[i].xyz;
        best = min(best, length(d - g_displace.up * dot(d, g_displace.up)));   // in the surface's plane
    }
    return best;
}

struct Detail {
    float3 displacement;   // frame: x side, y up, z front
    float2 slopes;         // d/dside, d/dfront
    float jacobian;
};

// The sea at plane place `p` over a bed `depth` units down (water_common.hlsli), as a mesh of `spacing` units holds it.
Detail sea_at(float2 p, float depth, float spacing) {
    const float3 heights = sea_heights(p, g_displace.waves, depth, g_displace.k_mean.xyz);
    const SeaPlace place = sea_place(p);
    const float4 shift = sea_shift(g_cascade_displacement, g_wrap, g_displace.tile.xyz, heights, place, spacing);
    Detail d;
    d.displacement = shift.xyz;
    d.jacobian = shift.w;
    d.slopes = float2(0.0f, 0.0f);
    [unroll] for (uint c = 0; c < kCascades; ++c) {
        d.slopes += heights[c] * sea_slope(g_cascade_slopes, g_wrap, g_displace.tile[c], c, place.at, sea_lod(spacing, g_displace.tile[c]));
    }
    d.slopes = sea_by_place(place, d.slopes);
    return d;
}

// The ripples at a place: the grids lie on their body's own plane (its side and front), none on another body's surface.
float4 ripples_at(float3 world) {
    const float3 d = world - g_displace.origin;
    const float2 at = float2(dot(d, g_displace.side), dot(d, g_displace.front));
    return ripples_shade_at(g_ripple_shade, g_displace.ripple[0], g_displace.ripple[1], at);
}

[numthreads(64, 1, 1)]
void displace_clipmap(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_displace.vertex_count) {
        return;
    }
    const ClipVertex v = g_clip[id.x];
    const float morph = morph_factor(v);
    const float2 local = v.local + (v.morph_target - v.local) * morph;
    const float2 p = g_displace.ring_centre + local;
    const float3 plane = g_displace.origin + g_displace.side * p.x + g_displace.front * p.y;
    const float depth = depth_at(g_depth, g_displace.depth, p);

    // W0: the surface the waves lie on. A bowl's rises along world Y by its long swell (water_common.hlsli kSwell).
    float h0 = 0.0f;
    float2 h0_gradient = float2(0.0f, 0.0f);
    float low = 1.0f;                       // the share of the waves that is left so near the rim
    float2 low_rise = float2(0.0f, 0.0f);
    if (g_displace.kind == kKindBowl) {
        float2 rate_rise;
        const float rate = bowl_rate(p, g_displace.bowl_radius, kBowlRimFade, rate_rise);
        low = bowl_rate(p, g_displace.bowl_radius, kWavesRimFade, low_rise);
        const float swell = bowl_height(g_displace.bowl_clock, g_displace.bowl_share, plane.x, plane.z);
        h0 = rate * swell;
        h0_gradient = rate * bowl_gradient(g_displace.bowl_clock, g_displace.bowl_share, plane.x, plane.z) + swell * rate_rise;
    }
    const float3 surface = plane + float3(0.0f, h0, 0.0f);

    const float spacing = g_displace.quad * (1.0f + morph);
    const Detail detail = sea_at(p, depth, spacing);
    const float4 ripple = ripples_at(surface);
    const float cap = detail_cap(anchor_distance(surface), depth, g_displace.open_cap);
    const float slope_bound = g_displace.kind == kKindBowl
                                  ? bowl_slope_bound(g_displace.bowl_clock, g_displace.bowl_share, plane.x, plane.z, cap)
                                  : 0.0f;
    float3 d = capped_detail(detail.displacement, ripple.w, cap, slope_bound);
    float scale = abs(detail.displacement.y + ripple.w) > 1e-6f ? d.y / (detail.displacement.y + ripple.w) : 1.0f;
    h0_gradient += d.y * low_rise;
    scale *= low;
    d *= low;
    // T1: sideways, no farther than the clip left room for.
    const float sideways = length(d.xz);
    if (sideways > v.clearance) {
        d.xz *= v.clearance / max(sideways, 1e-6f);
    }

    DisplacedVertex o;
    o.position = surface + g_displace.side * d.x + g_displace.up * d.y + g_displace.front * d.z;
    o.jacobian = 1.0f + scale * (detail.jacobian - 1.0f);
    const float2 slopes = h0_gradient + sea_drawn_together(scale * (detail.slopes + ripple.xy), o.jacobian);
    o.normal = normalize(g_displace.up - g_displace.side * slopes.x - g_displace.front * slopes.y);
    o.foam = saturate(jacobian_foam(o.jacobian) + wash_foam(depth, ripple.z));
    g_out[id.x] = o;
}

[numthreads(64, 1, 1)]
void displace_surface(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_displace.vertex_count) {
        return;
    }
    SurfaceVertex v = g_surface[id.x];
    float h0 = 0.0f, bank = 1.0f;
    if (g_displace.kind == kKindRing) {
        float slope;
        const float half_ = ring_bank_of(v.normal);
        bank = ring_bank(v.across, half_, slope);
        v.normal = normalize(v.normal);
        // WaterPoint::calcHeight at the point's own place (ring_across, along); the game moves the point along its up (the normal).
        const float share = ring_share(half_, dot(v.normal, g_displace.up), g_displace.anchors != 0u ? length(v.position - g_displace.anchor[0].xyz) : kRingFar);
        h0 = bank * share * ring_height(g_displace.ring_wave.x, g_displace.ring_wave.y, g_displace.ring_wave.z, g_displace.ring_wave.w,
                                        ring_across(v.across), v.along, g_displace.ring_rate, float2(g_displace.bowl_clock, g_displace.bowl_share));
    }
    const float3 surface = v.position + v.normal * h0;
    // The sea on the world's three planes (water_common.hlsli sea_plane), heights only: a curved surface takes no sideways shift.
    const float3 w = sea_weights(v.normal);
    float height = 0.0f, jac = 1.0f;
    float3 up_by = float3(0.0f, 0.0f, 0.0f);  // how the height rises along the world's axes
    [loop] for (uint plane = 0u; plane < 3u; ++plane) {
        float weight;
        const float2 on = sea_plane(surface, w, plane, weight);
        if (weight > 0.0f) {
            const Detail d = sea_at(on, kDeepDepth, g_displace.quad);
            height += weight * d.displacement.y;
            jac += weight * (d.jacobian - 1.0f);
            up_by += weight * sea_plane_back(d.slopes, plane);
        }
    }
    height *= bank;
    jac = 1.0f + bank * (jac - 1.0f);
    up_by *= bank;
    const float4 ripple = bank * (g_displace.kind == kKindSphere ? float4(0.0f, 0.0f, 0.0f, 0.0f) : ripples_at(surface));
    const float cap = detail_cap(anchor_distance(surface), kDeepDepth, g_displace.open_cap);
    const float lifted = capped_detail(float3(0.0f, height, 0.0f), ripple.w, cap, 0.0f).y;

    up_by += g_displace.side * ripple.x + g_displace.front * ripple.y;
    const float3 rise = up_by - v.normal * dot(up_by, v.normal);
    const float scale = abs(height + ripple.w) > 1e-6f ? lifted / (height + ripple.w) : 1.0f;

    DisplacedVertex o;
    o.position = surface + v.normal * lifted;
    o.normal = normalize(v.normal - scale * rise);
    o.jacobian = 1.0f + scale * (jac - 1.0f);
    o.foam = jacobian_foam(o.jacobian);
    g_out[id.x] = o;
}

// ---------------------------------------------------------------------------------------------------------------
// gather_blas: the ring BLAS's slot corners (O8; water_compute.h ring_blas_slots, kBlasSlotsPerCell), one thread a slot.
// The ring BLAS is a non-indexed triangle list of a fixed slot count, built once at stage load and only ever refitted:
// each slot takes its three displaced vertices, made relative to the ring's TLAS instance (the body's origin plus the
// snap: water_compute.cpp ring_instance). No slot is ever a point: an unused one, at its cell's centre on the rest
// plane, and one whose triangle the morph has folded up, at its first corner, hold a triangle kBlasSpeck quads across,
// far under a pixel. A refit may leave out a triangle that was a point when its structure was built (Mesa's driver for
// Intel Arc does), and the sea then has a hole where the triangle opens.
// Bindings: b1 the gather's constants; t5 the slot map (3 vertex indices a slot, kBlasNoVertex: unused); t6 the
// displaced vertices displace_clipmap wrote; u1 the BLAS's vertex stream (float3 a corner, 12 bytes).
struct GatherConstants {
    float3 instance;      // the ring's TLAS translation, world
    uint slots;           // RingBlasLayout::triangles()
    float3 side;          // the body's frame (the rest plane's axes)
    float quad;           // the ring's quad, units
    float3 front;
    uint pad0;
};
ConstantBuffer<GatherConstants> g_gather : register(b1);
StructuredBuffer<uint> g_slot_corners : register(t5);
StructuredBuffer<DisplacedVertex> g_displaced : register(t6);
RWByteAddressBuffer g_blas_vertices : register(u1);
static const uint kBlasSlotsPerCell = 8u;
static const uint kBlasCellsAcross = 64u;
static const uint kBlasNoVertex = 0xFFFFFFFFu;
static const float kBlasSpeck = 1.0e-4f;  // water_compute.h

// water_compute.cpp blas_slot_rest: the slot's cell centre, ring-local (xy), and its cell's quad (z).
float3 blas_slot_rest(uint slot) {
    const uint cell = slot / kBlasSlotsPerCell;
    const uint per_level = kBlasCellsAcross * kBlasCellsAcross;
    const uint level = cell / per_level;
    const uint at = cell % per_level;
    const float q = g_gather.quad * float(1u << level);
    const float half_ = float(kBlasCellsAcross / 2u);
    return float3((float(at % kBlasCellsAcross) - half_ + 0.5f) * q, (float(at / kBlasCellsAcross) - half_ + 0.5f) * q, q);
}

[numthreads(64, 1, 1)]
void gather_blas(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_gather.slots) {
        return;
    }
    const uint a = g_slot_corners[id.x * 3u];
    const uint b = g_slot_corners[id.x * 3u + 1u];
    const uint c = g_slot_corners[id.x * 3u + 2u];
    const float3 rest = blas_slot_rest(id.x);
    const float speck = rest.z * kBlasSpeck;
    float3 corner[3];
    bool open = false;
    if (a == kBlasNoVertex || b == kBlasNoVertex || c == kBlasNoVertex) {
        corner[0] = g_gather.side * rest.x + g_gather.front * rest.y;
    } else {
        corner[0] = g_displaced[a].position - g_gather.instance;
        corner[1] = g_displaced[b].position - g_gather.instance;
        corner[2] = g_displaced[c].position - g_gather.instance;
        open = length(cross(corner[1] - corner[0], corner[2] - corner[0])) >= speck * speck;
    }
    if (!open) {
        corner[1] = corner[0] + g_gather.side * speck;
        corner[2] = corner[0] + g_gather.front * speck;
    }
    [unroll]
    for (uint k = 0u; k < 3u; ++k) {
        g_blas_vertices.Store3((id.x * 3u + k) * 12u, asuint(corner[k]));
    }
}
