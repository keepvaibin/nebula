// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The exact hit on the triangle a pixel names (galaxy/render/rt/vis_buffer.h vis_resolve; audit 02 2.5, 4.3.1): the camera
// ray met with the plane of the triangle the visibility buffer names, the hit's barycentrics, and their derivatives across
// the screen in closed form from the ray's own (the direction's change a pixel right and down), so the point's and the
// texture coordinates' gradients are exact. No depth is read and nothing is reconstructed from it: the triangle's
// corners are the mesh's own vertices through the rows that place them (a posed mesh's posed vertices, a curved mesh's
// refined ones: the same buffers its structure is built from).
//
// With VIS_RESOLVE_LIBRARY defined, only vis_resolve_triangle (for a pass that resolves its own pixels). Otherwise the pass
// (shaders.tsv `extra`, bound by the surface stage that reads it): for every pixel the visibility buffer names (t6),
// u0 its barycentrics b1, b2, its distance along the ray and 1 where the hit lies on the triangle; u1 its texture
// coordinates' gradients (du/dx, dv/dx, du/dy, dv/dy); u2 its texture coordinates and the point's depth gradient.
#ifndef NEBULA_VIS_RESOLVE_HLSL
#define NEBULA_VIS_RESOLVE_HLSL

static const float kVisInsideTolerance = 1.0e-3f;  // vis_buffer.h

struct VisResolved {
    float t;
    float2 b;       // b1, b2
    float2 db_dx;   // (b1, b2) a pixel right
    float2 db_dy;   // and down
    float3 dpdx;
    float3 dpdy;
    float2 uv;
    float2 duv_dx;
    float2 duv_dy;
    bool inside;
};

// `place`: the triangle's corners, `uv` their texture coordinates; the ray from `origin` along `d`, `ddx` and `ddy` its
// direction's change a pixel right and down. False for a ray parallel to the plane, a triangle of no area or a hit behind
// the origin (r cleared).
bool vis_resolve_triangle(float3 place[3], float2 uv[3], float3 origin, float3 d, float3 ddx, float3 ddy, out VisResolved r) {
    r = (VisResolved)0;
    const float3 e1 = place[1] - place[0], e2 = place[2] - place[0];
    const float3 n = cross(e1, e2);
    const float nn = dot(n, n), nd = dot(n, d);
    if (!(nn > 0.0f) || abs(nd) <= 1e-12f * sqrt(nn * dot(d, d))) {
        return false;
    }
    const float t = dot(n, place[0] - origin) / nd;
    if (!(t > 0.0f)) {
        return false;
    }
    const float3 q = origin + d * t - place[0];
    // Barycentrics by the dual vectors: linear in the point, so the derivatives are the same map of the point's.
    const float3 a1 = cross(e2, n) / nn, a2 = cross(n, e1) / nn;
    r.t = t;
    r.b = float2(dot(q, a1), dot(q, a2));
    r.dpdx = (ddx - d * (dot(n, ddx) / nd)) * t;
    r.dpdy = (ddy - d * (dot(n, ddy) / nd)) * t;
    r.db_dx = float2(dot(r.dpdx, a1), dot(r.dpdx, a2));
    r.db_dy = float2(dot(r.dpdy, a1), dot(r.dpdy, a2));
    const float2 du1 = uv[1] - uv[0], du2 = uv[2] - uv[0];
    r.uv = uv[0] + r.b.x * du1 + r.b.y * du2;
    r.duv_dx = r.db_dx.x * du1 + r.db_dx.y * du2;
    r.duv_dy = r.db_dy.x * du1 + r.db_dy.y * du2;
    const float b0 = 1.0f - r.b.x - r.b.y;
    r.inside = b0 >= -kVisInsideTolerance && r.b.x >= -kVisInsideTolerance && r.b.y >= -kVisInsideTolerance;
    return true;
}

#ifndef VIS_RESOLVE_LIBRARY

#include "rt_common.hlsli"

RT_FORMAT(rgba32f) RWTexture2D<float4> g_resolved : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_gradients : register(u1);
RT_FORMAT(rgba32f) RWTexture2D<float4> g_coordinates : register(u2);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_resolved.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const uint2 named = g_item_map.Load(int3(id.xy, 0));
    const float4 none = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (named.x == 0u) {
        g_resolved[id.xy] = none;
        g_gradients[id.xy] = none;
        g_coordinates[id.xy] = none;
        return;
    }
    const uint at = g_at.x + (named.x - 1u) * kItemBytes;
    const uint4 first = g_items.Load4(at), second = g_items.Load4(at + 16u);
    const uint stream = g_items.Load(at + 40u);
    float3 place[3];
    VisResolved r = (VisResolved)0;
    bool met = triangle_corners_eye(first, second, stream, named.y, place);
    if (met) {
        // The corners' first texture coordinates: stream 1's 24 bytes a vertex, uv0 at byte 16.
        const uint base = mesh_at(first.z);
        const uint3 corner = triangle_corners(first, second, named.y);
        float2 uv[3];
        [unroll] for (uint c = 0u; c < 3u; ++c) {
            uv[c] = asfloat(arena_words(first.z, base + first.w + corner[c] * 24u + 16u).xy);
        }
        const float2 centre = float2(id.xy) + 0.5f;
        const float3 d = rt_eye_ray(g_ray, centre);
        const float3 ddx = rt_eye_ray(g_ray, centre + float2(1.0f, 0.0f)) - d, ddy = rt_eye_ray(g_ray, centre + float2(0.0f, 1.0f)) - d;
        met = vis_resolve_triangle(place, uv, float3(0.0f, 0.0f, 0.0f), d, ddx, ddy, r);
    }
    g_resolved[id.xy] = met ? float4(r.b, r.t, r.inside ? 1.0f : 0.0f) : none;
    g_gradients[id.xy] = met ? float4(r.duv_dx, r.duv_dy) : none;
    g_coordinates[id.xy] = met ? float4(r.uv, r.dpdx.z, r.dpdy.z) : none;
}

#endif
#endif
