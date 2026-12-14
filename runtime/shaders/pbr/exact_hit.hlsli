// SPDX-License-Identifier: GPL-3.0-only
// The pixel's place on the triangle the raster drew there, worked out in closed form: the eye's ray met with the
// triangle's plane, the place's weights among the corners, and how the place and its coordinates change a pixel right and
// down. The one text for the tracer's surface pass (rt/rt_surface.hlsl), the enhanced raster's shading
// (enhanced_shade.hlsl) and C++ (galaxy/render/pbr/enhanced_pbr.h); rt/vis_resolve.hlsl and rt/vis_buffer.h have the same
// arithmetic for a pass of its own, and enhanced_pbr_tests.cpp holds this to them.
//
// It always has an answer: the raster places a triangle to 1/256 of a pixel, so on a sliver or at a grazing look the
// pixel's middle is past the triangle's edge by the exact plane, and then the place is the triangle's own nearest by its
// weights; a triangle seen on edge gives its middle. One way out, no early return (the Vulkan compiler makes an OpSwitch of
// each).
#ifndef NEBULA_PBR_EXACT_HIT_HLSLI
#define NEBULA_PBR_EXACT_HIT_HLSLI

static const float kPbrInside = 1.0e-3f;  // rt/vis_buffer.h kVisInsideTolerance

struct PbrExactHit {
    float t;         // the distance along the ray, in lengths of its direction
    float3 weight;   // the corners' (they sum to 1, none under 0)
    float3 dpdx;     // the place a pixel right
    float3 dpdy;     // and down
    float2 duv_dx;   // its coordinates a pixel right
    float2 duv_dy;   // and down
    bool met;        // the ray meets the plane in front of the eye
    bool inside;     // and on the triangle
};

// Corners `p` and their coordinates `uv`; the eye's ray `d` from the origin, `ddx` and `ddy` its change a pixel right and
// down.
inline PbrExactHit pbr_exact_hit(float3 p0, float3 p1, float3 p2, float2 uv0, float2 uv1, float2 uv2, float3 d, float3 ddx, float3 ddy) {
    const float3 e1 = p1 - p0;
    const float3 e2 = p2 - p0;
    const float3 n = cross(e1, e2);
    const float nn = dot(n, n);
    const float nd = dot(n, d);
    const bool faces = nn > 0.0f && abs(nd) > 1e-12f * sqrt(nn * dot(d, d));
    const float over_nd = faces ? 1.0f / nd : 0.0f;
    const float over_nn = faces ? 1.0f / nn : 0.0f;
    const float t = dot(n, p0) * over_nd;
    PbrExactHit r;
    r.met = faces && t > 0.0f;
    // The weights by the dual vectors: linear in the place, so their change is the same map of the place's.
    const float3 q = d * t - p0;
    const float3 a1 = cross(e2, n) * over_nn;
    const float3 a2 = cross(n, e1) * over_nn;
    const float b1 = dot(q, a1);
    const float b2 = dot(q, a2);
    const float b0 = 1.0f - b1 - b2;
    r.inside = r.met && b0 >= -kPbrInside && b1 >= -kPbrInside && b2 >= -kPbrInside;
    const float3 held = max(float3(b0, b1, b2), float3(0.0f, 0.0f, 0.0f));
    const float third = 1.0f / 3.0f;
    r.weight = r.met ? held / max(held.x + held.y + held.z, 1e-6f) : float3(third, third, third);
    const float3 place = p0 * r.weight.x + p1 * r.weight.y + p2 * r.weight.z;
    r.t = r.inside ? t : max(dot(place, d) / max(dot(d, d), 1e-30f), 1e-3f);
    const float there = r.met ? t : 0.0f;
    r.dpdx = (ddx - d * (dot(n, ddx) * over_nd)) * there;
    r.dpdy = (ddy - d * (dot(n, ddy) * over_nd)) * there;
    const float2 m1 = uv1 - uv0;
    const float2 m2 = uv2 - uv0;
    r.duv_dx = m1 * dot(r.dpdx, a1) + m2 * dot(r.dpdx, a2);
    r.duv_dy = m1 * dot(r.dpdy, a1) + m2 * dot(r.dpdy, a2);
    return r;
}

#endif
