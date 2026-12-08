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
Texture2D<float4> g_layer_base : register(t15);  // its colour (rt_surface.hlsl g_base, display values)
Texture2D<float4> g_framed : register(t16);      // glass over the frame's copy: its colour with the copy black, a 1
Texture3D<float4> g_scatter : register(t18);   // the air in front (rt_scatter.hlsl, rt_air_seen), where g_pass.z bit 1
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);

static const float kWaterIor = 1.333f, kGlassIor = 1.5f;
// A fall's sheet lit as its program lights it where it takes no light (item word 1 kItemLit unset: the game shows its
// art whole), darkened only where the traced sun is held off it, to kFallShade (the sky's share of a day's light): the
// cliff's shadow across Beach Bowl's fall. Where its program takes the lights: the sun by its visibility, from behind a
// kFoamThrough share (its droplets scatter forward: a backlit fall glows), and the sky.
static const float kFallShade = 0.75f, kFoamThrough = 0.5f;
// The share of a water sheet's paint cover that is the game's own picture of its sky (its painted environment, its
// highlight band): the traced mirror is laid over the rest. Over deep water the paint covers nearly whole; at the share
// of the shallows' paint alone (kWaterPaintShare) Buoy Base's sea took the night sky's mirror whole and read navy.
static const float kWaterPaintSky = 0.6f;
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
    // The census of items (rt_apply.hlsl): the clear layer's item counts its pixels too, so the census names a glass, a
    // crystal or water over the opaque surface it shows.
    if ((g_more.z & kRtCountItems) != 0u && item < kRtItemCensusRows) {
        const uint census_at = kOccluderFirst + item * 3u;
        InterlockedAdd(g_counters[census_at], 1u);
        InterlockedAdd(g_counters[census_at + 1u], id.x >> 3u);
        InterlockedAdd(g_counters[census_at + 2u], id.y >> 3u);
    }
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
    rt_shade_begin(g_pass.w);
    const RtSurface s = rt_surface(int2(id.xy), guide, g_normals.Load(here), g_motion.Load(here).w);
    if (water && (g_more.z & 4096u) != 0u) {
        // The surface seen from inside (rt_transmit.hlsl: what reaches its underside), through the water between it
        // and the eye (rt_eye_medium).
        const bool air_traced = (g_pass.z & 2u) != 0u;
        const float4 air = air_traced ? rt_air_seen(g_scatter, g_wrap, float2(id.xy) + 0.5f, -s.at.z) : float4(0.0f, 0.0f, 0.0f, 1.0f);
        g_out[id.xy] = rt_finite(float4(rt_tone(rt_eye_medium(t, air, air_traced, length(s.at))), 1.0f));
        return;
    }
    const float3 look = normalize(s.at);
    const float3 n = dot(s.smooth_, look) < 0.0f ? s.smooth_ : s.normal;
    const uint ior_bits = g_items.Load(at + 60u) >> 12u & 255u;
    const float ior = ior_bits != 0u ? 1.0f + float(ior_bits) / 100.0f : (water || foam ? kWaterIor : kGlassIor);
    const float c = saturate(-dot(n, look));
    // Glass by its index against the medium about it (rt_ior_seen: air in water turns its rim to a mirror); water and
    // foam against air.
    const float f = rt_fresnel_seen(water || foam ? ior : rt_ior_seen(ior), c);
    // R: the mirror ray's light, the radiance cache's at its hit where it holds that place, else the open sky's mean.
    // A wave's normal far off the plane at a grazing look sends the mirror under the water's own surface: turned up
    // over it, as the reflections' rays are (rt_reflect.hlsl). Left under it, the ray started below the sheet and met
    // the dark under the sea: Tear Drop's far water showed dark stripes along every crest where the game shows the sky.
    float3 dir = reflect(look, n);
    if (dot(dir, s.normal) <= 0.0f) {
        dir = reflect(dir, s.normal);
    }
    uint seed = rt_seed(id.xy, g_more.y, 59u);
    const RtLook l = rt_look(rt_ray_origin(s, dir), dir, kMirrorReach, abs(g_ray.x), kClearFaces, true);
    const float3 o = l.hit ? rt_sharc_find_smooth(l.h.at, l.h.ns, rt_sky_mean()) : rt_sky_mean();
    float3 r = rt_look_shaded(l, kRtShadeSunRay | kRtShadeLightRay, o, seed);
    // The sun's glint, by its visibility at the surface (all of it where no sun is traced: then no sun's light either).
    const float material_rough = g_material.Load(here).r;
    const float rough = max(material_rough, water || foam ? kWaterGlint : kGlassGlint);
    // Met nothing: its painted reflection where brighter than the sky, a channel at a time, through the clear faces passed.
    float3 painted;
    const bool has_painted = environment_seen(here, n, rough, rt_lin(g_layer_base.Load(here).rgb), painted);
    if (!l.hit && has_painted) {
        r = max(r, l.added + l.tint * painted);
    }
    // The game's painted sheen at its own share of the look (item word 12, bits 24-31: how far the look moves between
    // a white and a black reflection map), never under it: the traced mirror where it is brighter. By the Fresnel
    // share alone (a few percent face on) Space Junk's glass bubbles read as black holes over open space, where the
    // game draws them bright.
    const float sheen_share = float(g_items.Load(at + 48u) >> 24u) / 255.0f;
    const float3 sheen = has_painted ? sheen_share * painted : float3(0.0f, 0.0f, 0.0f);
    const ShadeMaterial m = shade_material(float3(0.0f, 0.0f, 0.0f), rough, 0.0f, ior,
                                           float3(0.0f, 0.0f, 0.0f), 0u);
    const ShadeLobes lobes = shade_lobes(m, max(c, kShadeNvLeast));
    const float3 v = sun_traced ? saturate(g_sun_seen.Load(here).rgb) : float3(1.0f, 1.0f, 1.0f);
    const RtOptics optics = rt_optics(at);
    const bool glass = !water && !foam;
    const float3 glint = shade_highlight(m, lobes, n, -look, g_sun.xyz, g_sun.w) * sun * v * (glass ? optics.shine : 1.0f);
    float3 under = t;
    const float4 framed = g_framed.Load(here);
    // A surface the game draws over a picture of the frame: what its program lays over that picture, as it shows it (a
    // constant the raster does not light: lit by the tracer the cages went dim and the ice green under the aurora),
    // and the picture's share of it (its colour with the picture white less with it black) of what that picture is:
    // over a copy of the frame (crystal cages) the traced view through; over a mirror's view (Freezeflame's ice) the
    // traced mirror, of the things it meets (the mirror's view draws no sky), in place of the Fresnel mirror, as the
    // game's own mix holds its reflection. By the optics alone the ice showed the pool floor clear and the cages
    // vanished; by the view through the ice showed the dark path under it where the game mirrors the rocks above.
    // Mixed as the program mixes, in the display's encoding (the picture encoded, the sum decoded): summed in linear
    // light the crystal over Freezeflame's coin showed 0.6 of the game's teal (0.3 + 0.6 x a copy of 0.8 is 0.78
    // encoded, 0.57 linear; summed linear 0.43).
    const bool framed_through = framed.a > 0.75f && !foam;
    const bool framed_mirror = framed.a > 0.25f && framed.a <= 0.75f && !foam;
    // A glass shell whose colour is its painted reflection (rt_surface.hlsl): its program's colour over the view
    // through by its alpha, as the game blends it, the Fresnel mirror of what is there over both.
    const bool framed_shell = framed.a > 0.0f && framed.a <= kRtShellMost + 0.5f / 255.0f && !water && !foam;
    const float3 framed_share = saturate(g_layer_base.Load(here).rgb - framed.rgb);
    float frame_share = 0.0f;  // a fall: the share of the opaque layer's picture under it (below)
    if (framed_through) {
        under = rt_lin(framed.rgb + framed_share * rt_enc(t));
    } else if (framed_mirror) {
        under = rt_lin(framed.rgb + framed_share * rt_enc(l.hit ? r : float3(0.0f, 0.0f, 0.0f)));
    } else if (framed_shell) {
        const float shell_a = saturate((framed.a - kRtShellLeast) / (kRtShellMost - kRtShellLeast));
        under = rt_blend_shown(t, (1.0f - shell_a).xxx, rt_lin(framed.rgb), shell_a);
    } else if (foam) {
        // A fall's sheet as the game paints it: its art's colour (rt_surface.hlsl g_base: its program's at the pixel,
        // the cyan bands and the white streaks) over what lies behind by the game's alpha (its fading edges, the gaps
        // its art leaves), whole where the colour is the mesh's own with no alpha the game blends it by or where the
        // game draws it opaque. Behind: T, its other sheets (rt_transmit.hlsl), over the frame as the opaque layer
        // shows it, by the share they let through (T's a: 1 - half of it), laid under this layer's picture by its
        // alpha (below). With white water's albedo in its place the art's cyan was gone, and with at most 0.78 of
        // the sheet covered falls read a grey veil over their rock.
        const float4 layer = g_layer_base.Load(here);
        const float cover = layer.a > 0.5f * (kRtLayerOwn + kRtLayerPaint) ? rt_paint_cover(at, (layer.a - kRtLayerPaint) / (1.0f - kRtLayerPaint))
                                                                            : 1.0f;
        const float3 art = layer.a > 0.5f * kRtLayerOwn ? rt_lin(layer.rgb) : rt_clear_art(at);
        const bool body_lit = (g_items.Load(at + 4u) & kItemLit) != 0u;
        const float facing = dot(n, g_sun.xyz);
        const float3 lit = body_lit ? (sun_traced ? rt_sun_facing(max(facing, 0.0f) + kFoamThrough * max(-facing, 0.0f)) : float3(0.0f, 0.0f, 0.0f)) * v + sky
                                    : lerp(kFallShade, 1.0f, dot(v, float3(0.2126f, 0.7152f, 0.0722f))).xxx;
        under = rt_blend_shown(t, (1.0f - cover).xxx, art * lit, cover);
        frame_share = (1.0f - cover) * saturate(2.0f * (1.0f - through.a));
    } else if (glass) {
        const float clear_ = saturate(optics.clear_ * (1.0f - optics.body));
        if (clear_ < 1.0f) {
            // Its body lit as its program lights it: by the sun and the sky where its colour sums the lights (item word
            // 1, kItemLit), as the game draws it where it takes none (a crystal's tint the program gives whole): lit by
            // the tracer, Space Junk's crystals went black on every face turned from the sun in open space, where the
            // game shows them teal.
            const bool body_lit = (g_items.Load(at + 4u) & kItemLit) != 0u;
            const float3 lit = body_lit ? (sun_traced ? rt_sun_facing(dot(n, g_sun.xyz)) : float3(0.0f, 0.0f, 0.0f)) * v + sky
                                        : float3(1.0f, 1.0f, 1.0f);
            // Its painted body in the colour its own program gives at the pixel (its maps and vertex colour, a = 1 where
            // the mesh's own is known), as the game paints it; the record's colour where only that is known. By the
            // record's alone Space Junk's crystal ring, teal by its vertex colour, showed a white body.
            const float4 layer = g_layer_base.Load(here);
            const float3 body = layer.a > 0.5f * kRtLayerOwn ? min(rt_lin(layer.rgb), 0.9f) : rt_clear_art(at);
            under = lerp(body * lit, t, clear_);
        }
    }
    // Water's traced mirror over the share its paint leaves (kWaterPaintSky of the game's cover), a fall's over the share
    // its art leaves: the paint carries the game's own picture of the surface, its sky with it. Over the paint as well,
    // Buoy Base's sea read navy and Beach Bowl's lagoon a royal blue where the game shows them teal, and Beach Bowl's
    // fall a grey sheet with a navy band along its lip (the cliff and the sky mirrored at a grazing look) where the
    // game shows its cyan art. The sun's glint stays.
    const float4 water_layer = g_layer_base.Load(here);
    const bool water_painted = water_layer.a > 0.5f * (kRtLayerOwn + kRtLayerPaint);
    const float water_cover = water_painted ? rt_paint_cover(at, (water_layer.a - kRtLayerPaint) / (1.0f - kRtLayerPaint)) : 0.0f;
    const float paint_share = water ? kWaterPaintSky * water_cover : foam ? (water_painted ? water_cover : 1.0f) : 0.0f;
    const float3 mirrored = framed_mirror ? sheen : framed_shell ? f * r : max(f * r * (1.0f - paint_share), sheen);
    // The mirror's view holds its reflection: no Fresnel share off it. A painted share carries its own surface's picture:
    // what the mirror takes from it there is not taken (by 1 - F whole Beach Bowl's fall went grey at its grazing edges).
    const float keep = framed_mirror ? 1.0f : 1.0f - f * (1.0f - paint_share);
    float3 colour = view == 2u ? keep * under : view == 5u ? mirrored + glint : mirrored + glint + keep * under;
    if (view == 0u) {
        const bool air_traced = (g_pass.z & 2u) != 0u;
        const float4 air = air_traced ? rt_air_seen(g_scatter, g_wrap, float2(id.xy) + 0.5f, -s.at.z) : float4(0.0f, 0.0f, 0.0f, 1.0f);
        colour = rt_eye_medium(colour, air, air_traced, length(s.at));
    }
    // A fall over the opaque layer's picture by its alpha, 1 less the frame's share under it (what its sheets and the
    // mirror's share leave of it), as the game blends the fall's draw over the frame: its colour over that alpha, the
    // game's fog over that (the fall's draw fogs its own colour, the frame under it holds its own fog).
    const float sheet_a = 1.0f - keep * frame_share;
    const float3 toned = foam ? rt_tone(colour) / max(sheet_a, 1.0f / 255.0f) : rt_tone(colour);
    // The game's fog over its draw's colour, as its program lays it (rt_common.hlsli rt_fogged).
    const float3 shown = view == 0u ? rt_fogged(at, toned, -s.at.z) : toned;
    // Over the opaque layer by its share (a shore's edge; a fall's alpha).
    g_out[id.xy] = rt_finite(float4(shown, foam ? sheet_a : saturate(through.a)));
}
