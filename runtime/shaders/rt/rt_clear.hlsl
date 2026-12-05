// SPDX-License-Identifier: GPL-3.0-only
// The colour of the clear layer (water, glass, ice: core/rt_walk.h "clear"), which the renderer draws over the scene by its
// alpha where the game drew its first water or glass (RenderCore::rt_clear_over), the raster's own draws of it left out.
// At the surface, with the waves' normal (rt_surface.hlsl's second layer):
//   F, Schlick's reflectance at the surface's index (item word 15; water 1.333, glass 1.5) and the eye's angle to it;
//   R, what a mirror ray from the surface meets (rt_look past clear faces, the sky picture where it meets nothing),
//     shaded by the shared model with its sun traced, the radiance cache's light where it holds that place;
//   the sun's glint: the shared model's GGX lobe widened by the disc (shade_highlight) at the surface's roughness (water's
//     the slope its waves' filter took away, rt_surface.hlsl), at least a small one that stands for the ripples and the
//     scratches no mesh holds, by the sun's light and its visibility at the surface;
//   T, what comes through toward the eye (rt_transmit.hlsl: refracted, absorbed, a water's own scattered light);
// out = F R + glint + (1 - F) T, by the exposure and the display's key into the display's range (rt_tone.hlsli). Under
// water the surface is seen from inside: T alone (rt_transmit.hlsl's Snell window and total internal reflection).
// Where T was not traced the pixel is left to the opaque layer (a 0). In the developer's view 1 the pixel shows how T's walk
// ended (rt_transmit.hlsl transmit_why); in view 2 (1 - F) T alone, in view 5 (the specular picture) F R and the glint
// alone, in view 6 nothing (the opaque layer under it seen).
// Pass constants: g_pass.x 1 (the second layer), g_pass.w the shading frame's first byte in t4.
#define NEBULA_RT_SHARC 1
#include "rt_shade.hlsli"
#include "rt_sharc.hlsli"
#include "rt_tone.hlsli"

Texture2D<float4> g_guide : register(t9);     // the clear layer's guide (r its eye distance, a 0 where none)
Texture2D<float4> g_normals : register(t10);  // its normals (rg the waves' shading normal, ba the facet's)
Texture2D<float4> g_motion : register(t11);   // its motion (w: the smooth surface's lift)
Texture2D<float4> g_through : register(t12);  // T (rt_transmit.hlsl): rgb in light units, a 1 where traced
Texture2D<float4> g_sun_seen : register(t13); // the sun's visibility on it (rt_sun.hlsl's second layer)
Texture2D<float4> g_material : register(t14);  // its material (r the roughness: water's the waves' filtered slope)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);

static const float kWaterIor = 1.333f, kGlassIor = 1.5f;
// The glint's roughness: water's surface carries waves below a pixel's size, glass fine scratches.
static const float kWaterGlint = 0.15f, kGlassGlint = 0.06f;
static const float kMirrorReach = 4000000.0f;

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_out.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int3 here = int3(id.xy, 0);
    const float4 guide = g_guide.Load(here);
    const uint item = g_item_map.Load(here).x;
    const float4 through = g_through.Load(here);
    if (g_pass.x == 0u || guide.a == 0.0f || item == 0u || through.a == 0.0f) {
        g_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    const uint at = g_at.x + (item - 1u) * kItemBytes;
    const bool water = (g_items.Load(at + 44u) & 255u) == kClassWater;
    const bool sun_traced = (g_more.z & 1u) != 0u;
    const float3 sun = sun_traced ? max(g_sun_light.rgb, 0.0f) : float3(0.0f, 0.0f, 0.0f);
    const float3 sky = max(g_sky_light.rgb, 0.0f);
    const float exposure = rt_exposure(sun, sky);
    const float key = rt_display_key(sun, sky);
    const float3 t = max(through.rgb, 0.0f);
    const uint view = g_more.z >> 16u & 7u;
    if (view == 6u) {
        g_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);  // a developer's view: the clear layer withheld, the bed under it seen
        return;
    }
    if (view == 1u) {
        g_out[id.xy] = float4(rt_display(t * 0.25f), 1.0f);  // a developer's view: T's walk (rt_transmit.hlsl transmit_why)
        return;
    }
    if (water && (g_more.z & 4096u) != 0u) {
        g_out[id.xy] = float4(rt_tone(t * exposure, key), 1.0f);
        return;
    }
    rt_shade_begin(g_pass.w);
    const RtSurface s = rt_surface(int2(id.xy), guide, g_normals.Load(here), g_motion.Load(here).w);
    const float3 look = normalize(s.at);
    const float3 n = dot(s.smooth_, look) < 0.0f ? s.smooth_ : s.normal;
    const uint ior_bits = g_items.Load(at + 60u) >> 12u & 255u;
    const float ior = ior_bits != 0u ? 1.0f + float(ior_bits) / 100.0f : (water ? kWaterIor : kGlassIor);
    const float c = saturate(-dot(n, look));
    const float f0 = (ior - 1.0f) / (ior + 1.0f) * ((ior - 1.0f) / (ior + 1.0f));
    const float g = 1.0f - c;
    const float f = f0 + (1.0f - f0) * g * g * g * g * g;
    // R: the mirror ray's light, the radiance cache's at its hit where it holds that place, else the open sky's mean.
    const float3 dir = reflect(look, n);
    uint seed = rt_seed(id.xy, g_more.y, 59u);
    const RtLook l = rt_look(rt_ray_origin(s, dir), dir, kMirrorReach, abs(g_ray.x), kClearFaces, true);
    float3 o = rt_sky_mean();
    float3 cached;
    if (l.hit && rt_sharc_find_smooth(l.h.at, l.h.ns, cached)) {
        o = cached;
    }
    const float3 r = rt_look_shaded(l, kRtShadeSunRay | kRtShadeLightRay, o, seed);
    // The sun's glint, by its visibility at the surface (all of it where no sun is traced: then no sun's light either).
    const float rough = max(g_material.Load(here).r, water ? kWaterGlint : kGlassGlint);
    const ShadeMaterial m = shade_material(float3(0.0f, 0.0f, 0.0f), rough, 0.0f, ior,
                                           float3(0.0f, 0.0f, 0.0f), 0u);
    const ShadeLobes lobes = shade_lobes(m, max(c, kShadeNvLeast));
    const float3 v = sun_traced ? saturate(g_sun_seen.Load(here).rgb) : float3(1.0f, 1.0f, 1.0f);
    const float3 glint = shade_highlight(m, lobes, n, -look, g_sun.xyz, g_sun.w) * sun * v;
    const float3 colour = view == 2u ? (1.0f - f) * t : view == 5u ? f * r + glint : f * r + glint + (1.0f - f) * t;
    g_out[id.xy] = float4(rt_tone(colour * exposure, key), 1.0f);
}
