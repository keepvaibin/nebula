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
// of the shallows' paint alone (kWaterPaintShare) Buoy Base's sea took the night sky's mirror whole and read navy. At
// 0.6, with the paint kept under the trace thinned to kWaterPaintShare over shallows, the water kept under half its
// Fresnel mirror and read dull, hardly reflecting (the owner, 12-08: "more reflective").
static const float kWaterPaintSky = 0.15f;
// A surface over a mirror's view (Freezeflame's lake, framed_mirror): its share of the traced mirror this far toward
// grey from the game's tint of its view. By the game's own share, (0, 0.31, 0.51), the red of Mario's reflection was
// taken whole and the rest sank into the cyan frost: the ice showed no reflection under his feet where the game shows
// him upside down in it.
static const float kMirrorViewGrey = 0.6f;
// A surface over a copy of the frame (crystal cages, Space Junk's glass, framed_through): the share of its program's own
// colour kept over the traced view through. Whole, that colour (a constant the raster does not light) stamped an
// opaque neon coat over the glass and hid the view through and the mirror on it.
static const float kFramedOwn = 0.35f;
// The glint's roughness: water's surface carries waves below a pixel's size; polished glass and crystal a trace of
// scratches (0.02: the sun's disc mirrored crisp, not a blur).
static const float kWaterGlint = 0.15f, kGlassGlint = 0.02f, kCrystalGlint = 0.012f;
static const float kMirrorReach = 4000000.0f;
static const float kRtFilmThick = 4.0f;  // units: a film's shell, as rt_transmit.hlsl's kThinGlass

// The clear layer's optical modes, each one physical model, chosen by the record alone (class, index, thickness):
//   water and a fall (kOpticWater, kOpticFall): the surface's Fresnel mirror over the way under it, its paint's share;
//   an air bubble in water (kOpticAirBubble: an index under kRtAirMost): water to air, its rim a total internal
//     reflection (a silver ring of what lies about it), its middle clear;
//   a thin film (kOpticFilm: a shell of water's index thinner than kRtFilmThick, in air: a soap bubble): its two faces'
//     interference (rt_film_swing), the far face's mirror (kFilmBack), its middle clear;
//   crystal (kOpticCrystal: index 1.7 and over): cut facets (the facet's own normal, not the smooth one: each facet
//     mirrors one way, crisp), its configured cast through it, its glints at kCrystalGlint;
//   ice (kOpticIce: index 1.295 to 1.325): a clear top coat over the way through and at least kIceFrost of its frost
//     body lit softly (the light its crystals scatter inside);
//   glass (kOpticGlass): a clear pane or shell; glazed where its record gives a body (RTMT body: the share its painted
//     glaze covers, lit softly as frosted glass is, under the crisp coat's mirror: a cabin window); silvered where its
//     record gives it a metal share (a mirror floor: kSilver of the light under the glass's own Fresnel).
// A surface the game draws over a picture of the frame or a mirror's view (g_framed) keeps that picture's mix, any mode.
static const uint kOpticWater = 0u, kOpticFall = 1u, kOpticAirBubble = 2u, kOpticFilm = 3u, kOpticCrystal = 4u, kOpticIce = 5u,
                  kOpticGlass = 6u;
uint clear_mode(uint at, bool water, bool foam, float ior) {
    if (water) {
        return kOpticWater;
    }
    if (foam) {
        return kOpticFall;
    }
    // A body of air is an air bubble where it stands in water (the eye under water: the clear layer's first face is in
    // the eye's medium); met from air it is a bubble's skin, a film (clear_ior). As an air pocket in air its rim turned
    // back whole past 48.6 degrees, and Cube Bubble's Toad bubble read a grey ball (o4 probe).
    if (ior < kRtAirMost) {
        return rt_eye_under() ? kOpticAirBubble : kOpticFilm;
    }
    // Falling water's sheet has water's index too (rt_clear_fall): a veil, not a film.
    if (abs(ior - kShadeIorWater) < 0.015f && rt_finite(asfloat(g_items.Load(at + 68u))) < kRtFilmThick && !rt_clear_fall(at)) {
        return kOpticFilm;
    }
    if (ior >= 1.7f) {
        return kOpticCrystal;
    }
    if (ior >= 1.295f && ior <= 1.325f) {
        return kOpticIce;
    }
    return kOpticGlass;
}
// A film's far face mirrors too: seen through the near face, its inner reflection of what lies about the bubble at the
// same Fresnel share. kFilmBack of the view through stands for it (what the bubble's far face turns back is what lies
// about it, the view through the best known of that): its rim never darker than that share of what it stands in front
// of. By the near face's mirror alone a bubble against open space showed a black ring (e50, RTQA-040).
static const float kFilmBack = 0.6f;
// Ice: the least share of its frost body (light scattered by the ice's own crystals and bubbles) over the view
// through, where its record gives less. Clear, with none, Freezeflame's ice read a sheet of window glass.
static const float kIceFrost = 0.06f;
// A glaze or a frost lit softly: light comes through it from every side, so a face turned from the sun keeps
// kGlazeWrap of the sun's light and the sun held off keeps kGlazeShade of it. Lit as an opaque face, a Starshroom's
// window on its shaded side was a black void under its mirror (RTAAA-005).
static const float kGlazeWrap = 0.5f, kGlazeShade = 0.5f;
// A silvered pane's metal (silver's reflectance, the metal share of the record giving how much of it).
static const float kSilver = 0.92f;
// The art a clear thing's body shows (linear, held under 0.9 as an albedo): the record's where it carries a configured
// tint and no live program paints the pixel (rt_transmit.hlsl transmit_filter: the configured cast is the material's
// whole colour), else the pixel's own where the layer knows it, else the record's.
float3 clear_body_art(uint at, float4 layer) {
    const bool configured = (g_items.Load(at + 60u) & 255u) != 0u;
    const bool live_paint = layer.a > 0.5f * (kRtLayerOwn + kRtLayerPaint);
    const bool own = layer.a > 0.5f * kRtLayerOwn && (live_paint || !configured);
    return own ? min(rt_lin(layer.rgb), 0.9f) : rt_clear_art(at);
}
// A body lit softly (a glaze, a frost): the sky, and the sun wrapped about the face (kGlazeWrap) and through its shadow
// (kGlazeShade), where its program sums the lights (item word 1 kItemLit); whole where it takes none.
float3 clear_soft_lit(uint at, float3 n, float3 v, bool sun_traced, float3 sky) {
    if ((g_items.Load(at + 4u) & kItemLit) == 0u) {
        return float3(1.0f, 1.0f, 1.0f);
    }
    const float wrapped = (dot(n, g_sun.xyz) + kGlazeWrap) / (1.0f + kGlazeWrap);
    return (sun_traced ? rt_sun_facing(saturate(wrapped)) * lerp(kGlazeShade.xxx, 1.0f.xxx, v) : float3(0.0f, 0.0f, 0.0f)) + sky;
}

// A soap film (a thin shell of water's index in air: a bubble): its two faces' reflections interfere by the film's
// optical path, 2 n d cos(theta_t), one of them turned half a wave (Born and Wolf, thin films), so each colour is
// reflected by 4 R sin^2(delta / 2), about the faces' mean 2 R: the film's own colours, shifting toward the rim as the
// way through it slants. Its thickness kFilmNm about kFilmSwingNm, thinner over the top (a film drains downward), so
// the colours run in bands across the bubble. Each colour's reflection against one face's (mean 2: both faces).
static const float kFilmNm = 420.0f, kFilmSwingNm = 180.0f;
float3 rt_film_swing(float c, float3 n) {
    const float s2 = saturate(1.0f - c * c) / (kShadeIorWater * kShadeIorWater);
    const float ct = sqrt(1.0f - s2);
    const float up = dot(g_up.xyz, g_up.xyz) > 0.25f ? dot(n, normalize(g_up.xyz)) : 0.0f;
    const float d = kFilmNm - kFilmSwingNm * up;
    const float3 delta = (2.0f * 3.14159265f * 2.0f * kShadeIorWater * d * ct) / float3(650.0f, 550.0f, 450.0f);
    const float3 s = sin(0.5f * delta);
    return 4.0f * s * s;
}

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
    const uint ior_bits = g_items.Load(at + 60u) >> 12u & 255u;
    const float ior_read = ior_bits != 0u ? 1.0f + float(ior_bits) / 100.0f : (water || foam ? kWaterIor : kGlassIor);
    const uint mode = clear_mode(at, water, foam, ior_read);
    // A film of an air body (a bubble's skin met from air) faces at water's index (a soap film's).
    const float ior = mode == kOpticFilm && ior_read < kRtAirMost ? kShadeIorWater : ior_read;
    const bool crystal = mode == kOpticCrystal;
    // Crystal by its facet's own normal (cut: each facet one flat mirror, as rt_transmit.hlsl bends the view through it);
    // the rest by the smooth surface where it faces the eye.
    const float3 facet = dot(s.normal, look) < 0.0f ? s.normal : -s.normal;
    const float3 n = crystal ? facet : dot(s.smooth_, look) < 0.0f ? s.smooth_ : s.normal;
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
    // The eye under water: the mirror ray leaves a glass or a bubble in the water (rt_shade.hlsli g_look_under), so what
    // it meets is seen through the water's way, the sea's surface from inside (Snell's window, total internal
    // reflection past it), never the open sky.
    const bool under_look = rt_eye_under() && !water && !foam;
    g_look_under = under_look;
    const RtLook l = rt_look(rt_ray_origin(s, dir), dir, kMirrorReach, abs(g_ray.x), kClearFaces, true);
    g_look_under = false;
    const float3 o = l.hit ? rt_sharc_find_smooth(l.h.at, l.h.ns, rt_sky_mean()) : rt_sky_mean();
    float3 r = rt_look_shaded(l, kRtShadeSunRay | kRtShadeLightRay | kRtShadeLightWhole, o, seed);
    // The sun's glint, by its visibility at the surface (all of it where no sun is traced: then no sun's light either).
    const float material_rough = g_material.Load(here).r;
    const float rough = max(material_rough, water || foam ? kWaterGlint : crystal ? kCrystalGlint : kGlassGlint);
    // Met nothing: its painted reflection where brighter than the sky, a channel at a time, through the clear faces passed.
    float3 painted;
    const bool has_painted = environment_seen(here, n, rough, rt_lin(g_layer_base.Load(here).rgb), painted);
    if (!l.hit && has_painted && !under_look) {
        r = max(r, l.added + l.tint * painted);
    }
    // The game's painted sheen at its own share of the look (item word 12, bits 24-31: how far the look moves between
    // a white and a black reflection map), never under it: the traced mirror where it is brighter. By the Fresnel
    // share alone (a few percent face on) Space Junk's glass bubbles read as black holes over open space, where the
    // game draws them bright.
    const float sheen_share = float(g_items.Load(at + 48u) >> 24u) / 255.0f;
    const float3 sheen = has_painted ? sheen_share * painted : float3(0.0f, 0.0f, 0.0f);
    // The highlight's index is the face's relative one, as the mirror's (water against air; glass against the medium
    // about it, rt_ior_seen), its reciprocal where under 1 (the same reflectance head-on): by the record's own 1.01 an
    // air bubble's head-on reflectance was 0.000025 where water against air gives 0.02.
    const float seen_ior = water || foam ? ior : rt_ior_seen(ior);
    const ShadeMaterial m = shade_material(float3(0.0f, 0.0f, 0.0f), rough, 0.0f, seen_ior < 1.0f ? 1.0f / seen_ior : seen_ior,
                                           float3(0.0f, 0.0f, 0.0f), 0u);
    const ShadeLobes lobes = shade_lobes(m, max(c, kShadeNvLeast));
    const float3 v = sun_traced ? saturate(rt_sun_soft(g_sun_seen, g_guide, int2(id.xy))) : float3(1.0f, 1.0f, 1.0f);
    const RtOptics optics = rt_optics(at);
    const bool glass = !water && !foam;
    // An air bubble (an index under kRtAirMost, only ever met in water): a body of air, all of it optics, as a real one
    // is: clear through its middle (rt_transmit.hlsl, the view out through the water), its rim the Fresnel mirror (whole
    // past the critical angle: a silver ring of what lies about it), its glints full. Under the game's painted shell (its
    // reflection map over the view through, at its alpha) the bubble read a flat pale disc in a dark ring.
    const bool air_body = mode == kOpticAirBubble;
    // A soap film: a thin shell (thinner than kRtFilmThick units) of water's index, in air.
    const bool film = mode == kOpticFilm;
    const float3 film_swing = film ? rt_film_swing(c, n) : float3(1.0f, 1.0f, 1.0f);
    // A crystal's glints never under the class's own (a cut stone's facets flash the sun whole).
    const float shine = !glass || air_body ? 1.0f : crystal ? max(optics.shine, 1.0f) : optics.shine;
    // A silvered pane (kOpticGlass with a metal share: a mirror floor): the pane's own Fresnel F, and under it the
    // silver's kSilver, seen through the glass twice (in and back out: (1 - F)^2) with the light it sends back between the
    // two faces (1 / (1 - F R)). The view through passes what the silver does not take.
    const float silver = mode == kOpticGlass ? kSilver * float(g_items.Load(at + 44u) >> 24u) / 255.0f : 0.0f;
    const float silvered_f = silver > 0.0f ? f + (1.0f - f) * (1.0f - f) * silver / max(1.0f - f * silver, 1e-3f) : f;
    const float3 glint = (shade_highlight(m, lobes, n, -look, g_sun.xyz, g_sun.w) * sun * v + rt_grid_glints(s.at, n, -look, m, lobes)) * (shine * film_swing);
    float3 under = t;
    const float4 framed = g_framed.Load(here);
    // A surface the game draws over a picture of the frame: what its program lays over that picture, as it shows it (a
    // constant the raster does not light: lit by the tracer the cages went dim and the ice green under the aurora),
    // and the picture's share of it (its colour with the picture white less with it black) of what that picture is:
    // over a copy of the frame (crystal cages) the traced view through; over a mirror's view (Freezeflame's ice) the
    // traced mirror, what it meets and the sky past it (kMirrorViewGrey), in place of the Fresnel mirror, as the
    // game's own mix holds its reflection. By the optics alone the ice showed the pool floor clear and the cages
    // vanished; by the view through the ice showed the dark path under it where the game mirrors the rocks above.
    // Mixed as the program mixes, in the display's encoding (the picture encoded, the sum decoded): summed in linear
    // light the crystal over Freezeflame's coin showed 0.6 of the game's teal (0.3 + 0.6 x a copy of 0.8 is 0.78
    // encoded, 0.57 linear; summed linear 0.43).
    // A bubble (an air body, a film) is its optics whole: none of the game's painted layers over a copy of the frame.
    const bool bubble = air_body || film;
    const bool framed_through = framed.a > 0.75f && !foam && !bubble;
    const bool framed_mirror = framed.a > 0.25f && framed.a <= 0.75f && !foam && !bubble;
    // A glass shell whose colour is its painted reflection (rt_surface.hlsl): its program's colour over the view
    // through by its alpha, as the game blends it, the Fresnel mirror of what is there over both.
    // A bubble's film (as an air bubble) is its optics whole: its painted reflection map laid over the view read Cube
    // Bubble's Toad bubble a grey veil with no rim (o5 probe).
    const bool framed_shell = framed.a > 0.0f && framed.a <= kRtShellMost + 0.5f / 255.0f && !water && !foam && !air_body && !film;
    const float3 framed_share = saturate(g_layer_base.Load(here).rgb - framed.rgb);
    float frame_share = 0.0f;  // a fall: the share of the opaque layer's picture under it (below)
    float fall_matte = 0.0f;   // a fall: the share its white water covers (no mirror there)
    if (framed_through) {
        under = rt_lin(kFramedOwn * framed.rgb + framed_share * rt_enc(t));
        if (mode == kOpticGlass && optics.body > 0.0f) {
            // A glazed pane (glass with a body: the Starshroom's and the Toxic Box pods' windows, drawn over a copy of
            // the frame): its glaze, the program's paint over a white picture (its pale silvery-blue), lit softly, over
            // the body's share of the view through. By the view alone the pods' windows read the dark cabin behind
            // them, 0.25 of RT off (RTAAA-005).
            const float3 glaze = rt_lin(saturate(kFramedOwn * framed.rgb + framed_share)) * clear_soft_lit(at, n, v, sun_traced, sky);
            under = lerp(under, glaze, optics.body);
        }
    } else if (framed_mirror) {
        // The traced mirror, whole: what it meets (Mario upside down under his feet, the crystals) and the sky where it
        // meets nothing (the aurora), by the game's share of its view, that share most of the way to grey.
        const float3 view_share = lerp(framed_share, dot(framed_share, float3(0.2126f, 0.7152f, 0.0722f)).xxx, kMirrorViewGrey);
        under = rt_lin(framed.rgb + view_share * rt_enc(r));
    } else if (framed_shell) {
        // A glazed pane (a glass with a body: the Starshroom's and the Toxic Box pods' windows) shows its painted glaze
        // at no less than its body's share: by the shell's alpha alone the pods' windows read the dark cabin behind
        // them (0.25 of RT off, RTAAA-005) where the game shows a pale silvery-blue pane.
        const float glaze = mode == kOpticGlass ? optics.body : 0.0f;
        const float shell_a = max(saturate((framed.a - kRtShellLeast) / (kRtShellMost - kRtShellLeast)), glaze);
        under = rt_blend_shown(t, (1.0f - shell_a).xxx, rt_lin(framed.rgb), shell_a);
    } else if (foam) {
        // A fall's sheet as the game paints it: its paint (rt_surface.hlsl g_base: its program's at the pixel, the
        // bands and the white streaks) over what lies behind by the game's alpha (its fading edges, the gaps its art
        // leaves), whole where the colour is the mesh's own with no alpha the game blends it by or where the game
        // draws it opaque. Behind: T, the view through it bent by its face and its other sheets (rt_transmit.hlsl),
        // the whole of what shows through (T's a 1: no share of the frame under it). With white water's albedo in its
        // place the art's cyan was gone, and with at most 0.78 of the sheet covered falls read a grey veil over their
        // rock.
        // Its clear stretches in deep water's colour, its white water its art (rt_fall_cover, rt_fall_paint); the
        // mirror over all but the white water (below): with the art whole and no mirror the falls read flat paint,
        // Beach Bowl's a saturated cyan.
        const float4 layer = g_layer_base.Load(here);
        const float3 art_whole = layer.a > 0.5f * kRtLayerOwn ? rt_lin(layer.rgb) : rt_clear_art(at);
        const float white = rt_fall_white(rt_enc(art_whole));
        const float cover = rt_fall_cover(layer.a > 0.5f * (kRtLayerOwn + kRtLayerPaint)
                                              ? rt_paint_cover(at, (layer.a - kRtLayerPaint) / (1.0f - kRtLayerPaint))
                                              : 1.0f,
                                          white);
        fall_matte = cover * white;
        const bool body_lit = (g_items.Load(at + 4u) & kItemLit) != 0u;
        const float facing = dot(n, g_sun.xyz);
        const float3 lit = body_lit ? (sun_traced ? rt_sun_facing(max(facing, 0.0f) + kFoamThrough * max(-facing, 0.0f)) : float3(0.0f, 0.0f, 0.0f)) * v + sky
                                    : lerp(kFallShade, 1.0f, dot(v, float3(0.2126f, 0.7152f, 0.0722f))).xxx;
        under = rt_blend_shown(t, (1.0f - cover).xxx, rt_fall_paint(art_whole, white, lit, v), cover);
        frame_share = (1.0f - cover) * saturate(2.0f * (1.0f - through.a));
    } else if (glass && !air_body) {
        // Its body's share: what its record keeps of the face from clear (transmission) and its painted body over that;
        // ice at least kIceFrost of frost; a film all clear but what its record says.
        const float body_share = mode == kOpticIce ? max(optics.body, kIceFrost) : optics.body;
        const float clear_ = saturate(optics.clear_ * (1.0f - body_share));
        if (clear_ < 1.0f) {
            // Its painted body in the colour its own program gives at the pixel (its maps and vertex colour), as the game
            // paints it; the record's colour where only that is known or where it carries a configured tint
            // (clear_body_art). By the record's alone Space Junk's crystal ring, teal by its vertex colour, showed a
            // white body.
            const float3 body = clear_body_art(at, g_layer_base.Load(here));
            // A glaze or a frost (ice, glass with a body) scatters the light it takes: lit softly (clear_soft_lit), no
            // face of it a void. Else lit as its program lights it: by the sun and the sky where its colour sums the
            // lights (item word 1, kItemLit), as the game draws it where it takes none (a crystal's tint the program
            // gives whole): lit by the tracer, Space Junk's crystals went black on every face turned from the sun in
            // open space, where the game shows them teal.
            const bool soft = mode == kOpticIce || (mode == kOpticGlass && optics.body > 0.0f);
            const bool body_lit = (g_items.Load(at + 4u) & kItemLit) != 0u;
            const float3 lit = soft ? clear_soft_lit(at, n, v, sun_traced, sky)
                               : body_lit ? (sun_traced ? rt_sun_facing(dot(n, g_sun.xyz)) : float3(0.0f, 0.0f, 0.0f)) * v + sky
                                          : float3(1.0f, 1.0f, 1.0f);
            under = lerp(body * lit, t, clear_);
        }
        // A silvered pane passes what its silver does not send back, through the glass's two crossings.
        under *= 1.0f - silver;
    }
    // Water's traced mirror over the share its paint leaves (kWaterPaintSky of the game's cover), a fall's over all but
    // its white water (fall_matte): the paint carries the game's own picture of the surface, its sky with it. Over the
    // paint as well, Buoy Base's sea read navy and Beach Bowl's lagoon a royal blue where the game shows them teal. The
    // sun's glint stays.
    const float4 water_layer = g_layer_base.Load(here);
    const bool water_painted = water_layer.a > 0.5f * (kRtLayerOwn + kRtLayerPaint);
    const float water_cover = water_painted ? rt_paint_cover(at, (water_layer.a - kRtLayerPaint) / (1.0f - kRtLayerPaint)) : 0.0f;
    // Where the mirror ray met nothing, the paint is the game's own picture of that sky: its cover takes the traced sky
    // out whole (by the share of a thing met, Buoy Base's sea took the deep blue sky at every grazing wave and read
    // blue where the game shows it teal, RTAAA-003). What the ray met (the island, the stilts, Mario) stays mirrored.
    const float sky_paint = l.hit ? kWaterPaintSky : 1.0f;
    const float paint_share = water ? sky_paint * water_cover : foam ? fall_matte : 0.0f;
    r *= film_swing;
    // A glass shell (Space Junk's bubbles) keeps its painted sheen where the traced mirror is darker: by the mirror alone
    // its rim, nearly all mirror, took the black of space and the bubbles showed black rings (RTQA-004). The sheen holds
    // the mirror's brightness, the traced image its colour: where the traced mirror holds kSheenHue of the sheen's
    // luminance or more, its own colour raised to the sheen's (what it shows stays what it is), the sheen whole where
    // it meets nothing (open space). By the larger of the two a channel at a time, Rosalina's teal dress mirrored in the
    // Observatory's glass floor took the floor's pale painted red and read grey-white (RTQA-024).
    // A film's far face (kFilmBack, in its own colours: the light crosses the film twice more); a silvered pane's
    // reflectance its silver's under its glass (silvered_f) and its traced mirror whole: a painted sheen raised over it
    // smeared a white glare across the Observatory's mirror plates.
    const float3 film_back = film ? f * kFilmBack * film_swing * t : float3(0.0f, 0.0f, 0.0f);
    const float3 traced_mirror = silvered_f * r * (1.0f - paint_share) + film_back;
    const float3 sheen_held = silver > 0.0f ? traced_mirror : rt_sheen_held(traced_mirror, sheen);
    const float3 mirrored = framed_mirror ? sheen : air_body ? f * r : sheen_held;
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
    const float3 shown = view == 0u && !rt_eye_under() ? rt_fogged(at, toned, -s.at.z) : toned;  // under water: the medium alone
    // Over the opaque layer by its share (a shore's edge; a fall's alpha).
    g_out[id.xy] = rt_finite(float4(shown, foam ? sheet_a : saturate(through.a)));
}
