// SPDX-License-Identifier: GPL-3.0-only
// The colour of the clear layer (water, glass, ice: core/rt_walk.h "clear"), which the renderer draws over the scene by its
// alpha where the game drew its first water or glass (RenderCore::rt_clear_over), the raster's own draws of it left out.
// At the surface, with the waves' normal (rt_surface.hlsl's second layer):
//   F, Schlick's reflectance at the surface's index (item word 15; water 1.333, glass 1.5) and the eye's angle to it;
//   R, what a mirror ray from the surface meets (rt_look past clear faces, the sky picture where it meets nothing),
//     shaded by the shared model with its sun traced, the radiance cache's light where it holds that place; where it
//     meets nothing, the surface's own painted reflection where that is brighter than the sky (rt_environment.hlsli,
//     as the reflections pass's: open space's black mirrored made Space Junk's pull-star bubbles and crystal pillar
//     black glass where the game paints them bright);
//   the sun's glint: the shared model's GGX lobe widened by the disc (shade_highlight) at the surface's roughness (water's
//     the slope its waves' filter took away, rt_surface.hlsl), at least a small one that stands for the ripples and the
//     scratches no mesh holds, by the sun's light and its visibility at the surface;
//   T, what comes through toward the eye (rt_transmit.hlsl: refracted, absorbed, a water's own scattered light);
//   glass's optics (rt_optics, RTMT): its clear share c = transmission x (1 - body), the rest its painted art lit by
//     the sun (its visibility) and the sky, and its glint times its shine;
// out = F R + glint + (1 - F) (c T + (1 - c) art lit), by the display's key into the display's range (rt_tone.hlsli). Under
// water the surface is seen from inside: T alone (rt_transmit.hlsl's Snell window and total internal reflection).
// Where T was not traced the pixel is left to the opaque layer (a 0). In the developer's view 1 the pixel shows how T's walk
// ended (rt_transmit.hlsl transmit_why); in view 2 (1 - F) T alone, in view 5 (the specular picture) F R and the glint
// alone, in view 6 nothing (the opaque layer under it seen).
// The air between the eye and the surface (a stage with air): its light added, the rest let through by its share.
// Pass constants: g_pass.x 1 (the second layer), g_pass.z bit 1 the air's scatter is bound (t18), g_pass.w the shading
// frame's first byte in t4.
#define NEBULA_RT_SHARC 1
#include "rt_shade.hlsli"
#include "rt_sharc.hlsli"
#include "rt_tone.hlsli"
#include "rt_air.hlsli"
#include "rt_environment.hlsli"

Texture2D<float4> g_guide : register(t9);     // the clear layer's guide (r its eye distance, a 0 where none)
Texture2D<float4> g_normals : register(t10);  // its normals (rg the waves' shading normal, ba the facet's)
Texture2D<float4> g_motion : register(t11);   // its motion (w: the smooth surface's lift)
Texture2D<float4> g_through : register(t12);  // T (rt_transmit.hlsl): rgb in light units, a its share where traced
Texture2D<float4> g_sun_seen : register(t13); // the sun's visibility on it (rt_sun.hlsl's second layer)
Texture2D<float4> g_material : register(t14);  // its material (r the roughness: water's the waves' filtered slope)
Texture3D<float4> g_scatter : register(t18);   // the air in front (rt_scatter.hlsl, rt_air_seen), where g_pass.z bit 1
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);

static const float kWaterIor = 1.333f, kGlassIor = 1.5f;
// A fall's foam (rt_surface.hlsl: its density as the roughness from kFallGloss to 1): white water's albedo (aerated
// water scatters back most of what reaches it, the art's tint none), and the share of the sun it takes through the
// sheet from behind (its droplets scatter forward as much as back).
static const float kFoamAlbedo = 0.8f, kFoamThrough = 0.5f;
// The most of a fall's sheet its foam covers: a veil of falling water is never a wall (its spray has gaps; at full
// density Honeyhive's fall read as a grey concrete slab, its rock and the sun's glint behind it gone).
static const float kFoamMost = 0.78f;
// The glint's roughness: water's surface carries waves below a pixel's size; polished glass and crystal a trace of
// scratches (0.02: the sun's disc mirrored crisp, not a blur).
static const float kWaterGlint = 0.15f, kGlassGlint = 0.02f;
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
    const uint klass = g_items.Load(at + 44u) & 255u;
    const bool water = klass == kClassWater;
    const bool foam = klass == kClassWaterFoam;
    const bool sun_traced = (g_more.z & 1u) != 0u;
    const float3 sun = sun_traced ? max(g_sun_light.rgb, 0.0f) : float3(0.0f, 0.0f, 0.0f);
    const float3 sky = max(g_sky_light.rgb, 0.0f);
    const float3 t = max(through.rgb, 0.0f);
    const uint view = g_more.z >> 16u & 7u;
    if (view == 6u) {
        g_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);  // a developer's view: the clear layer withheld, the bed under it seen
        return;
    }
    if (view == 1u) {
        g_out[id.xy] = rt_finite(float4(rt_display(t * 0.25f), 1.0f));  // a developer's view: T's walk (rt_transmit.hlsl transmit_why)
        return;
    }
    if (water && (g_more.z & 4096u) != 0u) {
        g_out[id.xy] = rt_finite(float4(rt_tone(t), 1.0f));
        return;
    }
    rt_shade_begin(g_pass.w);
    const RtSurface s = rt_surface(int2(id.xy), guide, g_normals.Load(here), g_motion.Load(here).w);
    const float3 look = normalize(s.at);
    const float3 n = dot(s.smooth_, look) < 0.0f ? s.smooth_ : s.normal;
    const uint ior_bits = g_items.Load(at + 60u) >> 12u & 255u;
    const float ior = ior_bits != 0u ? 1.0f + float(ior_bits) / 100.0f : (water || foam ? kWaterIor : kGlassIor);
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
    float3 r = rt_look_shaded(l, kRtShadeSunRay | kRtShadeLightRay, o, seed);
    // The sun's glint, by its visibility at the surface (all of it where no sun is traced: then no sun's light either).
    const float material_rough = g_material.Load(here).r;
    const float rough = max(material_rough, water || foam ? kWaterGlint : kGlassGlint);
    // Met nothing: its painted reflection where brighter than the sky, a channel at a time, through the clear faces passed.
    float3 painted;
    if (!l.hit && environment_seen(here, n, rough, painted)) {
        r = max(r, l.added + l.tint * painted);
    }
    const ShadeMaterial m = shade_material(float3(0.0f, 0.0f, 0.0f), rough, 0.0f, ior,
                                           float3(0.0f, 0.0f, 0.0f), 0u);
    const ShadeLobes lobes = shade_lobes(m, max(c, kShadeNvLeast));
    const float3 v = sun_traced ? saturate(g_sun_seen.Load(here).rgb) : float3(1.0f, 1.0f, 1.0f);
    const RtOptics optics = rt_optics(at);
    const bool glass = !water && !foam;
    const float3 glint = shade_highlight(m, lobes, n, -look, g_sun.xyz, g_sun.w) * sun * v * (glass ? optics.shine : 1.0f);
    // A fall's sheet: its foam white water lit by the sun (its visibility; through the sheet from behind, a share) and
    // the sky, over what its clear streaks let through (T: the rock behind, the pool).
    float3 under = t;
    if (foam) {
        const float density = saturate((material_rough - kFallGloss) / (1.0f - kFallGloss));
        const float facing = dot(n, g_sun.xyz);
        const float3 lit = (sun_traced ? rt_sun_facing(max(facing, 0.0f) + kFoamThrough * max(-facing, 0.0f)) : float3(0.0f, 0.0f, 0.0f)) * v +
                           max(g_sky_light.rgb, 0.0f);
        under = lerp(t, kFoamAlbedo * lit, density * kFoamMost);
    } else if (glass) {
        const float clear_ = saturate(optics.clear_ * (1.0f - optics.body));
        if (clear_ < 1.0f) {
            const float3 lit = (sun_traced ? rt_sun_facing(dot(n, g_sun.xyz)) : float3(0.0f, 0.0f, 0.0f)) * v + sky;
            under = lerp(rt_clear_art(at) * lit, t, clear_);
        }
    }
    float3 colour = view == 2u ? (1.0f - f) * under : view == 5u ? f * r + glint : f * r + glint + (1.0f - f) * under;
    if ((g_pass.z & 2u) != 0u && view == 0u) {
        const float4 air = rt_air_seen(g_scatter, g_wrap, float2(id.xy) + 0.5f, -s.at.z);
        colour = colour * saturate(air.a) + max(air.rgb, 0.0f);
    }
    g_out[id.xy] = rt_finite(float4(rt_tone(colour), saturate(through.a)));  // over the opaque layer by its share (a shore's edge)
}
