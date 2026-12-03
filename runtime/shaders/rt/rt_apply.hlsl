// SPDX-License-Identifier: GPL-3.0-only
// What the traced light changes in the frame's own picture: a factor a pixel the renderer multiplies the scene's colour
// by (its multiply blend over the scene, the occlusion's way), so the game's materials, painted light and colours stay
// the game's and the tracer adds what a raster cannot know. Today the sun: the light a surface takes is the lighting
// sky's and the sun's on a face square to it (g_sky_light, g_sun_light) by its facing; the factor is that light with the
// sun's traced visibility (the sun filter's V) over it without, so a pixel in full sun keeps its colour and one in a
// traced shadow keeps the sky's share. A pixel with no surface the tracer named keeps 1.
#include "rt_common.hlsli"

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_sun_v : register(t11);     // rgb V filtered (rt_sun_blur's last step)
Texture2D<float4> g_material : register(t12);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_factor : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_factor.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int3 pixel = int3(id.xy, 0);
    const float4 guide = g_guide.Load(pixel);
    if (guide.a == 0.0f || (g_more.z & 1u) == 0u) {
        g_factor[id.xy] = float4(1.0f, 1.0f, 1.0f, 1.0f);
        return;
    }
    const float3 smooth_ = rt_unoct(g_normals.Load(pixel).rg);
    const uint flags = uint(g_material.Load(pixel).b * 255.0f + 0.5f);
    const float turned = dot(smooth_, g_sun.xyz);
    // A sheet drawn from both sides takes the sun on either (rt_sun.hlsl's facing).
    const float facing = saturate((flags & kSurfaceTwoSided) != 0u ? abs(turned) : turned);
    const float3 v = saturate(g_sun_v.Load(pixel).rgb);
    const float3 sky = max(g_sky_light.rgb, 0.0f), sun = max(g_sun_light.rgb, 0.0f) * facing;
    const float3 whole = sky + sun;
    const float3 lit = step(1e-5f, whole);  // a channel with no light at all keeps 1
    const float3 factor = lit * (sky + sun * v) / max(whole, 1e-5f) + (1.0f - lit);
    rt_count_sum(32u, dot(factor, float3(0.2126f, 0.7152f, 0.0722f)) < 0.98f ? 1u : 0u);  // pixels the traced sun darkens
    g_factor[id.xy] = float4(saturate(factor), 1.0f);
}
