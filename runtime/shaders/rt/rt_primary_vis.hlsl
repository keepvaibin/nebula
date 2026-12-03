// SPDX-License-Identifier: GPL-3.0-only
// The visibility buffer the surface pass reads (t6, rt_common.hlsli g_item_map), made by the tracer itself: a camera ray
// a pixel through the frame's scene, its nearest opaque hit (a cutout's alpha asked as a shadow ray asks it) named by its
// item from 1 and its triangle. The raster draws nothing more for it: no prepass, no program form of the game's.
// The scene's depth stays what the pixel shows (the surface pass reads it): a hit is kept only where it lies on the drawn
// depth (rt_view.hlsl mode 1's test), so where the tracer's scene holds another surface than the frame drew (a mesh still
// waiting for its structure, a skinned one, a blended draw) the pixel names no item and keeps the frame's own light.
#include "rt_common.hlsli"

RT_FORMAT(rg32ui) RWTexture2D<uint2> g_vis : register(u0);
// No triangle named (rt_surface.hlsl kItemNoTriangle).
static const uint kItemNoTriangle = 0xFFFFFFFFu;

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_vis.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const float2 centre = float2(id.xy) + 0.5f;
    const float depth = g_depth_map.Load(int3(id.xy, 0));
    if (!in_viewport(centre) || rt_far(g_depth, depth)) {
        g_vis[id.xy] = uint2(0u, kItemNoTriangle);
        return;
    }
    const float drawn_at = -rt_eye_z(g_depth, depth);
    // The ray's direction has z = -1: its length along the ray is the distance in front of the eye.
    const float3 direction = rt_eye_ray(g_ray, centre);
    uint item, triangle_;
    float2 where_;
    float met_at;
    const bool met = nearest_on_ray(float3(0.0f, 0.0f, 0.0f), direction, drawn_at * 1.05f + 4.0f, kMaskOpaque | kMaskCutout, false,
                                    0xFFFFFFFFu, item, triangle_, where_, met_at);
    const float slack = max(0.005f * drawn_at, 1.0f);
    if (!met || abs(met_at - drawn_at) > slack) {
        rt_count(31u);  // a drawn pixel whose surface the tracer's scene does not hold
        g_vis[id.xy] = uint2(0u, kItemNoTriangle);
        return;
    }
    rt_count(30u);  // a drawn pixel the tracer names
    g_vis[id.xy] = uint2(item + 1u, triangle_);
}
