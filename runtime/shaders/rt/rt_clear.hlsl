// SPDX-FileCopyrightText: 2026 keepvaibin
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
//     the sun (its visibility) and the sky, and its glint times its shine; crystal, films and air bubbles all clear;
// out = F R + glint + (1 - F) (c T + (1 - c) art lit), by the display's key into the display's range (rt_tone.hlsli).
// Every clear surface is its optics alone: no picture the game paints over a copy of the frame, over a mirror's view or
// as a painted reflection is laid over the traced view or the traced mirror (RT-AAA spec, Rule 0). Under
// water the surface is seen from inside: T alone (rt_transmit.hlsl's Snell window and total internal reflection).
// Where T was not traced the pixel is left to the opaque layer (a 0). In the developer's view 1 the pixel shows T; in view 2 (1 - F) T alone, in view 5 (the specular picture) F R and the glint
// alone, in view 6 nothing (the opaque layer under it seen).
// The air between the eye and the surface (a stage with air): its light added, the rest let through by its share.
// Pass constants: g_pass.x 1 (the second layer), g_pass.y the checkerboard (rt_checker.hlsli), g_pass.z bit 1 the air's
// scatter is bound (t18), bit 3 its filter over time follows and takes the colour as light (rt_clear_time.hlsl lays the tone and
// the fog), g_pass.w the shading frame's first byte in t4.
#define NEBULA_RT_SHARC 1
#define NEBULA_RT_FALLS 1  // the stage's falls at t8 (rt_waves.hlsli fall_place)
#define RT_LOOK_PAINT 1  // its sharp mirrors show the paint on a surface
#include "rt_shade.hlsli"
#include "rt_mirror_sprites.hlsli"
#include "rt_sharc.hlsli"
#include "rt_tone.hlsli"
#include "rt_air.hlsli"
#include "rt_checker.hlsli"
#include "rt_clear_tiles.hlsli"
#include "rt_sample.hlsli"
// The waterline and the falls' white water (water_optics.hlsli comes in by rt_waves.hlsli): one model with the raster's.
#include "../water/water_meniscus.hlsli"

Texture2D<float4> g_guide : register(t9);     // the clear layer's guide (r its eye distance, a 0 where none)
Texture2D<float4> g_normals : register(t10);  // its normals (rg the waves' shading normal, ba the facet's)
Texture2D<float4> g_motion : register(t11);   // its motion (w: the smooth surface's lift)
Texture2D<float4> g_through : register(t12);  // T (rt_transmit.hlsl): rgb in light units, a its share where traced
Texture2D<float4> g_material : register(t14);  // its material (r the roughness: water's the waves' filtered slope)
Texture2D<float4> g_layer_base : register(t15);  // its colour (rt_surface.hlsl g_base, display values)
Texture2D<float4> g_sun_soft : register(t16);  // the sun's visibility on it, filtered (rt_sun_soft.hlsl)
Texture3D<float4> g_scatter : register(t18);   // the air in front (rt_scatter.hlsl, rt_air_seen), where g_pass.z bit 1
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);
// How far the mirror's ray went to what it shows, in the guide's units: 0 where none was cast or it met the sky. Written wherever g_out is, and nowhere else.
RT_FORMAT(r16f) RWTexture2D<float> g_mirror_way : register(u1);

// Whose pixels this build draws: 1 water's, and those of no surface emptied (clear); 2 glass's, crystals', ice's and bubbles' (clear_glass);
// 3 falls' (clear_fall). Told as a constant, so a compiler leaves the others' paths out (rt_transmit.hlsl kBuildClass).
#ifndef RT_CLEAR_PIXELS
#define RT_CLEAR_PIXELS 1
#endif
static const uint kBuildClass = RT_CLEAR_PIXELS == 2 ? kClassGlass : RT_CLEAR_PIXELS == 3 ? kClassWaterFoam : kClassWater;
static const uint kBuildTiles = RT_CLEAR_PIXELS == 2 ? kTilesGlass : RT_CLEAR_PIXELS == 3 ? kTilesFall : kTilesAny;

static const float kShellsLeast = 0.08f;  // the Fresnel share from which water mirrors the shells on its mirror ray's way
static const float kSpritesLeast = 0.04f;  // and the particles (rt_reflect.hlsl kFineLeast)

static const float kGlassIor = 1.5f;  // water's index: water_common.hlsli kWaterIor (1.333)
// The glint's roughness: water's own film is smooth, and the waves below a pixel's size are in its material already
// (rt_surface.hlsl, Toksvig): a floor of 0.15 over them spread the sun into one milky sheet on the near sea. Polished glass and
// crystal carry a trace of scratches (0.02: the sun's disc mirrored crisp, not a blur).
// Glass in an empty sky mirrors nothing and reads as no glass at all (Space Junk's, in open space: its share of a black
// sky is black). Where a polished face's mirror ray meets nothing it sees at least the studio (rt_studio); a brighter sky stands.
// Only an empty sky takes it: a drawn sky with any light of its own is what the face mirrors (the drawn sky's mean, of the
// scene's white: Space Junk's black space 0.001, the Observatory's dark blue 0.033), or the studio lay white over it. A cut stone's
// facets take it everywhere, as the game lights its gems.
static const float kGlassSkyEmpty = 0.004f, kGlassSkyDrawn = 0.012f;
float glass_empty_sky(float3 dir) {
    float drawn = rt_dome_mean_lum();
    if (g_shade.look.z <= 0.0f && rt_sky_drawn()) {  // no mean measured (or under 0.001): the sky along the mirror
        drawn = max(drawn, rt_lum(rt_sky_picture_by(g_wrap, dir)));
    }
    return 1.0f - smoothstep(kGlassSkyEmpty, kGlassSkyDrawn, drawn);
}
// A ball or a bell of glass gathers the light of the whole place into its rim: past kRimFrom of the cosine to the eye it mirrors, by
// its Fresnel share, at least a white thing (kRimWhite) in the stage's own light. A flat pane has no rim and a cut
// stone's edge is none: by how its normal turns. That light passes the skin twice, in and out again, so the rim has the row's shine
// (rt_optics) squared where that is under 1: on a globe as big as a planet the whole of it was a white band, wide and opaque.
static const float kRimWhite = 1.0f, kRimFrom = 0.8f;
float3 glass_rim(float c, float turn, float3 light) {
    return (kRimWhite * rt_lum(light) * saturate(1.0f - c / kRimFrom) * smoothstep(0.0002f, 0.001f, turn) * (1.0f - smoothstep(0.05f, 0.1f, turn))).xxx;
}
static const float kWaterGlint = 0.03f, kGlassGlint = 0.02f, kCrystalGlint = 0.015f;
// The polished skin's roughest (crystal and clear glass: a row's roughness held to it; ice's frost is its own).
static const float kPolishedMost = 0.025f;
// A deep stone's mirror: what stands about it, kDeepMirrored times as strong as its index sends it back, kDeepMirror of it in its own colours and
// the rest in the stone's hue (a blue sky on a ruby made it violet), little of it along the rim, which is dark. On it stand the sun's spark and
// two soft ovals of the studio, high and low, that glide on its round shape in the shade too, and on the rim a short thin line where the light is.
static const float kDeepMirror = 0.5f, kDeepMirrored = 1.8f, kDeepRim = 0.2f, kDeepGlint = 0.1f, kDeepSpark = 30.0f, kDeepSparkSharp = 500.0f, kDeepLine = 1.2f;
// An oval of light about `to` (unit), as wide as `wide` along `side` and across it.
float deep_oval(float3 dir, float3 to, float3 side, float2 wide) {
    const float3 off = dir - to;
    const float2 far_ = float2(dot(off, side), dot(off, normalize(cross(to, side)))) / wide;
    return dot(dir, to) > 0.0f ? exp(-dot(far_, far_)) : 0.0f;
}
float3 deep_shine(float3 n, float3 look, float3 dir) {
    const float3 sun = rt_sun_about(n), up = dot(g_up.xyz, g_up.xyz) > 0.25f ? normalize(g_up.xyz) : sun;
    const float3 side = rt_safe_normalize(cross(look, up), float3(1.0f, 0.0f, 0.0f)), tall = cross(side, look);
    const float c = saturate(-dot(n, look));
    const float spots = kDeepSpark * pow(saturate(dot(dir, sun)), kDeepSparkSharp) +
                        15.0f * deep_oval(dir, normalize(1.7f * tall - 0.05f * side - look), side, float2(0.19f, 0.085f)) +
                        9.0f * deep_oval(dir, normalize(-0.95f * tall + 0.35f * side - look), side, float2(0.15f, 0.10f));
    const float where_ = dot(n, rt_safe_normalize(sun + up - look * dot(sun + up, look), tall));
    const float line_ = kDeepLine * smoothstep(0.10f, 0.17f, c) * (1.0f - smoothstep(0.17f, 0.28f, c)) * smoothstep(0.80f, 0.96f, where_);
    return spots * smoothstep(0.15f, 0.4f, c) + line_ * float3(1.0f, 0.35f, 0.3f);
}
static const float kPaneThick = 4.0f;  // units: a glass or ice shell thinner is a pane of two faces (rt_transmit.hlsl kThinGlass)
// A cut stone's edges: where a facet turns from the eye its mirror rises past Schlick's, the light caught by the
// bevels and the facets behind it (a sparkle, (1 - n.v)^4 of the rest of the mirror at kCrystalSparkle).
static const float kCrystalSparkle = 0.25f;
static const float kMirrorReach = 4000000.0f;
static const float kRtFilmThick = 4.0f;  // units: a film's shell, as rt_transmit.hlsl's kThinGlass
static const uint kRtSiteBubbleIndex = 33u << 12u;  // item word 15 of a bubble met from air (rt_particles.h rt_bubble_index)

// The clear layer's optical modes, each one physical model, chosen by the record alone (class, index, thickness):
//   water and a fall (kOpticWater, kOpticFall): the surface's Fresnel mirror (the meniscus at the waterline) over the
//     way under it (T), a fall's over its clear share (its white water by its aeration);
//   an air bubble in water (kOpticAirBubble: an index under kRtAirMost): water to air, its rim a total internal
//     reflection (a silver ring of what lies about it), its middle clear;
//   a thin film (kOpticFilm: a shell of water's index thinner than kRtFilmThick, in air: a soap bubble): its two faces'
//     interference (rt_film_airy: what it sends back of each colour, the rest through), the far face's mirror, its middle clear;
//   crystal (kOpticCrystal: index 1.7 and over): cut facets (the facet's own normal, not the smooth one: each facet
//     mirrors one way, crisp), its configured cast through it, its glints at kCrystalGlint;
//   ice (kOpticIce: index 1.295 to 1.325): a clear skin over the way through, which holds its colour and its bubbles' light
//     (rt_transmit.hlsl by rt_ice.hlsli);
//   glass (kOpticGlass): a clear pane or shell; glazed where its record gives a body (RTMT body: the share its painted
//     glaze covers, lit softly as frosted glass is, under the crisp coat's mirror: a cabin window); silvered where its
//     record gives it a metal share (a mirror floor: kSilver of the light under the glass's own Fresnel); a tinted body
//     of no index (under kRtAirMost met from air: a planet's tinted fill) its tint alone, no mirror, no bend.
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
    // the eye's medium). Met from air, an untinted one is a bubble's skin, a film (an air pocket in air turned its rim
    // back whole past 48.6 degrees: Cube Bubble's Toad bubble a grey ball, o4 probe); a tinted one (tint keep set: the
    // fill the game warps the frame through, Snow Cap's globe) a body of no index, glass that bends and mirrors nothing
    // (clear_ior_seen). As a film it laid a rainbow mirror and a cyan veil over the green island in the globe.
    if (ior < kRtAirMost) {
        return rt_eye_under() ? kOpticAirBubble : (g_items.Load(at + 60u) & 255u) == 0u ? kOpticFilm : kOpticGlass;
    }
    // Falling water's sheet has water's index too (rt_clear_fall): a veil, not a film.
    // Seen from under water a sheet of water's index is water against water (no film of air about it).
    if (abs(ior - kShadeIorWater) < 0.015f && rt_finite(asfloat(g_items.Load(at + 68u))) < kRtFilmThick && !rt_clear_fall(at) &&
        !rt_eye_under()) {
        return kOpticFilm;
    }
    if (ior >= 1.7f) {
        return kOpticCrystal;
    }
    if (ice_by_index(ior)) {
        return kOpticIce;
    }
    return kOpticGlass;
}
// How far over a face a mirror ray turned under it is lifted (the sine of its angle to the face).
static const float kMirrorLift = 0.02f;
// The mirror ray's cone (Akenine-Moller et al. 2021, "Improved Shader and Texture Level of Detail Using Ray Cones"): the
// pixel's own spread, twice the turn of the surface's normal to its neighbours (a mirrored direction turns twice as far
// as the normal), at most kMirrorConeTurns pixels' angles, and half the surface's filtered roughness (rt_reflect.hlsl).
// With the pixel's spread alone a wave's mirror read the sky's and the shore's maps at their finest level where the
// waves turn it by many pixels' worth: the far sea's reflections sparkled and crawled as the waves moved.
static const float kMirrorConeTurns = 8.0f;
// The far sea (from kSeaFarFrom units, wholly at kSeaFarTo): its mirror's normal kSeaFarCalm of the way back to the
// still surface's, the open sky in it as a rough face holds it. Near water as it is.
static const float kSeaFarFrom = 3000.0f, kSeaFarTo = 12000.0f, kSeaFarCalm = 0.8f, kSeaFarRough = 0.7f;
// A silvered pane's metal (silver's reflectance, the metal share of the record giving how much of it).
static const float kSilver = 0.92f;
static const float kCoatHue = 6.0f, kCoatLeast = 0.14f, kCoatMost = 0.85f;
static const float3 kCoatPasses = float3(0.74f, 0.68f, 0.46f);  // a ball's gold coat: its hue over its glass's, its share straight on and at the rim
// White water where a fall strikes the pool (fall_plunge): a dense froth's albedo, near white (foam's 0.8 to 0.9).
static const float kPlungeAlbedo = 0.85f;
// Of what a wave's turn from the eye adds to the still water's mirror, how much is laid: whole, the backs of Beach Bowl's waves were
// sheets of white cloud over the bed they are meant to show. What the still water mirrors, near and far, stays whole.
static const float kWaveMirror = 0.5f;
// The sun in water: small moving lights, one on each wave that turns it to the eye. Waves too small to be drawn do not spread a light any wider than
// this roughness gives it: they take from it what they turn elsewhere. By their whole spread half of Buoy Base's sea was one white glare.
static const float kSeaGlitter = 0.2f;
// The sun's path on water: its lights stand where a gentle wave turns it to the eye (a slope of kSunPathCore) and are gone where only a steep
// one would (kSunPathWide; Cox and Munk 1954, a light wind). An end, not a tail: the glint is hundreds of times white, and by the waves as
// steep as they are drawn a low sun lit a third of a sea.
static const float kSunPathCore = 0.04f, kSunPathWide = 0.20f;
float sun_path(float3 level, float3 look) {
    const float rise = max(dot(normalize(rt_sun_about(level) - look), level), 1e-3f);
    return 1.0f - smoothstep(kSunPathCore, kSunPathWide, sqrt(max(1.0f - rise * rise, 0.0f)) / rise);
}
static const float kWaterMirrorShown = 0.85f;
// The sun through a raised crest (rt_surface.hlsl water_own): the light that enters its far side comes out toward an eye that
// looks into the sun, by the cube of how near it does, and kCrestWrap of it at a graze whichever way: in the water's own colour,
// a little greener for the short way through (red and blue are lost first).
static const float kCrestWrap = 0.25f;
static const float3 kCrestHue = float3(1.0f, 1.25f, 1.10f);
// The index a clear face shows against the medium about it: under water every glass and bubble by its index over
// water's (an air bubble's rim turned back whole past 48.6 degrees); in air its own, a body of air's none (1: it bends
// and mirrors nothing).
float clear_ior_seen(float ior) {
    return rt_eye_under() ? rt_ior_in_water(ior) : ior < kRtAirMost ? 1.0f : ior;
}

// A soap film (a thin shell of water's index in air: a bubble): its two faces' reflections interfere by the film's
// optical path, 2 n d cos(theta_t), one of them turned half a wave (Born and Wolf, thin films), so each colour is
// reflected by 4 R sin^2(delta / 2), about the faces' mean 2 R: the film's own colours, shifting toward the rim as the
// way through it slants. Its thickness between kFilmLeastNm and kFilmMostNm: kFilmNm about which it swirls by
// kFilmSwirlNm (a slow flow in the film: two octaves of smooth noise over the surface, drifting on the game's time,
// kFilmCell units across), thinner over the top by kFilmDrainNm (a film drains downward under gravity): the colours
// run in moving bands across the bubble, strongest toward the rim. Each colour's reflection against one face's
// (mean 2: both faces). `at` the point (eye space), `n` its normal toward the eye, `c` the cosine to the eye.
static const float kFilmNm = 470.0f, kFilmSwirlNm = 120.0f, kFilmDrainNm = 90.0f, kFilmLeastNm = 320.0f, kFilmMostNm = 620.0f;
static const float kFilmCell = 70.0f;
float3 rt_film_swing(float c, float3 n, float3 at) {
    const float s2 = saturate(1.0f - c * c) / (kShadeIorWater * kShadeIorWater);
    const float ct = sqrt(1.0f - s2);
    const float up = dot(g_up.xyz, g_up.xyz) > 0.25f ? dot(n, normalize(g_up.xyz)) : 0.0f;
    const float3 w = rt_wave_world(at) / kFilmCell;
    const float time = g_stage.z;
    const float swirl = (sea_noise(w.xz + float2(0.11f, 0.07f) * time) + sea_noise(w.yx * 1.31f + float2(-0.09f, 0.13f) * time + 17.3f) - 1.0f) +
                        0.5f * (sea_noise(w.zy * 2.17f + float2(0.21f, -0.17f) * time + 41.9f) - 0.5f);
    const float d = clamp(kFilmNm + kFilmSwirlNm * 1.6f * swirl - kFilmDrainNm * up, kFilmLeastNm, kFilmMostNm);
    const float3 delta = (2.0f * 3.14159265f * 2.0f * kShadeIorWater * d * ct) / float3(650.0f, 550.0f, 450.0f);
    const float3 s = sin(0.5f * delta);
    return 4.0f * s * s;
}
// A film's reflectance from one face's (`face`, R) and its swing (4 sin^2(delta / 2), rt_film_swing): Airy's sum of
// every reflection between its two faces, 4 R sin^2 / ((1 - R)^2 + 4 R sin^2), in [0, 1]; what it does not send back
// it lets through (a film absorbs nothing). Its mean over the swing is the slab's 2R / (1 + R) (rt_transmit.hlsl's pane).
float3 rt_film_airy(float face, float3 swing) {
    const float3 k = face * swing;
    return k / max((1.0f - face) * (1.0f - face) + k, 1e-6f);
}

// The screen distance from a pixel of water to its waterline (where the water's depth over the drawn bed runs out):
// the depth along the eye's z between the surface (the guide's eye distance) and the opaque layer under it, over its
// change to the next pixel across and down. Far (1e4) where no bed is drawn under it or the depth does not fall.
float waterline_seen(int2 pixel, float surface_z) {
    uint w_, h_;
    g_out.GetDimensions(w_, h_);
    const float3 bed = place_at(pixel);
    if (bed.z == 0.0f) {
        return 1.0e4f;
    }
    const float depth = max(-bed.z - surface_z, 0.0f);
    float fall = 0.0f;
    [unroll] for (int k = 0; k < 2; ++k) {
        const int2 q = clamp(pixel + (k == 0 ? int2(1, 0) : int2(0, 1)), int2(0, 0), int2(w_ - 1u, h_ - 1u));
        const float3 b = place_at(q);
        const float4 gq = g_guide.Load(int3(q, 0));
        if (b.z != 0.0f && gq.a != 0.0f) {
            fall = max(fall, abs(max(-b.z - gq.r, 0.0f) - depth));
        }
    }
    return fall > 1e-4f ? depth / fall : 1.0e4f;
}

// The turn of the waves' shading normal from the pixel to its neighbours of the same item: the larger of the two axes'
// smaller turns (rt_transmit.hlsl normals_turn), the cone's curvature term.
float mirror_normals_turn(int2 px, uint item, float3 smooth_) {
    uint w_, h_;
    g_out.GetDimensions(w_, h_);
    const int2 last = int2(w_ - 1u, h_ - 1u);
    float turn = 0.0f;
    [unroll] for (uint axis = 0u; axis < 2u; ++axis) {
        const int2 step_ = axis == 0u ? int2(1, 0) : int2(0, 1);
        float least = 2.0f;
        [unroll] for (int side = -1; side <= 1; side += 2) {
            const int2 q = clamp(px + step_ * side, int2(0, 0), last);
            if (any(q != px) && g_item_map.Load(int3(q, 0)).x == item) {
                least = min(least, length(rt_unoct(g_normals.Load(int3(q, 0)).rg) - smooth_));
            }
        }
        turn = max(turn, least < 2.0f ? least : 0.0f);
    }
    return turn;
}

// The lean of the first shard a look meets under a slab's skin (rt_ice.hlsli: its cracks, items of their own), of its own face against the
// skin; none where the ice is whole there.
float3 ice_shard_lean(uint self, float3 from, float3 look, float3 skin) {
    RayDesc ray;
    ray.Origin = from;
    ray.Direction = ice_way(-look, skin).dir;
    ray.TMin = 0.01f;
    ray.TMax = kIceShardReach;
    NEBULA_RAY_QUERY(RAY_FLAG_FORCE_NON_OPAQUE) query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, kMaskBlended, ray);
    while (query.Proceed()) {
        const uint met = g_at.x + rt_hit_item(query.CandidateInstanceID()) * kItemBytes;
        if (met != self && (g_items.Load(met + 44u) & 255u) == kClassGlass && ice_by_index(rt_clear_ior(met))) {
            query.CommitNonOpaqueTriangleHit();
        }
    }
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const uint at = g_at.x + rt_hit_item(query.CommittedInstanceID()) * kItemBytes;
    float3 place[3];
    if (!triangle_corners_eye(RT_WIDE(g_items, at), RT_WIDE(g_items, at + 16u), g_items.Load(at + 40u),
                              rt_hit_triangle(query.CommittedInstanceIndex(), query.CommittedPrimitiveIndex()), place)) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    float3 face = rt_safe_normalize(cross(place[1] - place[0], place[2] - place[0]), skin);
    face = dot(face, skin) < 0.0f ? -face : face;
    const float3 lean = (face - skin * dot(face, skin)) * kIceShardLean;
    return lean * min(1.0f, kIceShardMost / max(length(lean), 1e-5f));
}

static const float kMirrorWayMost = 65000.0f;  // (a half float holds 65,504: what a mirror shows of a thing that far stands as still in it as the sky)
void clear_told(uint2 id, float4 colour, float mirror_way) {
    g_out[id] = colour;
    g_mirror_way[id] = mirror_way;
}

// One pixel of the clear layer: this frame's of the checkerboard, or (`lone`) one it left out that no traced pixel of
// its surface stands beside (rt_checker_lone), which the census does not count again (its traced partner stands for it).
void clear_pixel(uint3 id, bool lone) {
    uint width, height;
    g_out.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int3 here = int3(id.xy, 0);
    const float4 guide = g_guide.Load(here);
    const uint item = g_item_map.Load(here).x;
    const float4 through = g_through.Load(here);
    const uint at = g_at.x + (max(item, 1u) - 1u) * kItemBytes;
    const uint klass = guide.a != 0.0f && item != 0u ? g_items.Load(at + 44u) & 255u : 0u;
    const bool refracts = klass == kClassWater || klass == kClassWaterFoam || klass == kClassGlass;  // (no other class has a T)
    if ((RT_CLEAR_PIXELS == 1 && !refracts) || (klass == kBuildClass && through.a == 0.0f)) {
        clear_told(id.xy, float4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f);
        return;
    }
    if (klass != kBuildClass) {
        return;
    }
    rt_eye_side_clear(int2(id.xy));
    // The census of items (rt_apply.hlsl): the clear layer's item counts its pixels too, so the census names a glass, a
    // crystal or water over the opaque surface it shows.
    if ((g_more.z & kRtCountItems) != 0u && item < kRtItemCensusRows && !lone) {
        const uint census_at = kOccluderFirst + item * 3u;
        const uint stands_for = rt_checker_weight();
        InterlockedAdd(g_counters[census_at], stands_for);
        InterlockedAdd(g_counters[census_at + 1u], (id.x >> 3u) * stands_for);
        InterlockedAdd(g_counters[census_at + 2u], (id.y >> 3u) * stands_for);
    }
    const bool water = kBuildClass == kClassWater;
    const bool foam = kBuildClass == kClassWaterFoam;
    const bool glass = !water && !foam;
    const bool sun_traced = (g_more.z & 1u) != 0u;
    const float3 sun = sun_traced ? max(g_sun_light.rgb, 0.0f) : float3(0.0f, 0.0f, 0.0f);
    const float3 sky = max(g_sky_light.rgb, 0.0f);
    const float3 t = max(through.rgb, 0.0f);
    const uint view = g_more.z >> 16u & 7u;
    if (view == 6u) {
        clear_told(id.xy, float4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f);  // a developer's view: the clear layer withheld, the bed under it seen
        return;
    }
    if (view == 1u) {
        clear_told(id.xy, rt_finite(float4(rt_display(t * 0.25f), 1.0f)), 0.0f);  // a developer's view: T alone
        return;
    }
    rt_shade_begin(g_pass.w);
    const RtSurface s = rt_surface(int2(id.xy), guide, g_normals.Load(here), g_motion.Load(here).w);
    if (water && rt_eye_under()) {
        // The surface seen from inside (rt_transmit.hlsl: what reaches its underside), through the water between it
        // and the eye (rt_eye_medium).
        const bool air_traced = (g_pass.z & 2u) != 0u;
        const float4 air = air_traced ? rt_air_seen(g_scatter, g_wrap, float2(id.xy) + 0.5f, -s.at.z) : float4(0.0f, 0.0f, 0.0f, 1.0f);
        const float3 light_under = rt_eye_medium(t, air, air_traced, s.at);
        const float3 seen_under = (g_pass.z & 8u) != 0u ? light_under : rt_tone(light_under);
        rt_count_sum(52u, rt_is_finite(seen_under) ? 0u : 1u);  // a colour not finite, counted before rt_finite hides it
        clear_told(id.xy, rt_finite(float4(seen_under, 1.0f)), 0.0f);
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
    // the rest, and a deep stone, by the smooth surface where it faces the eye.
    const float3 facet = dot(s.normal, look) < 0.0f ? s.normal : -s.normal;
    const bool deep = crystal && rt_deep_stone(at);  // the ruby: polished round, its mirror in its own hue
    // A fall's sheet by its smooth shape, not its coarse facets (rt_transmit.hlsl shape_eye): the mirror lifted over it
    // and its strands laid by it.
    const float3 shape = rt_unpack_normal(guide.a);
    const float3 shape_eye = dot(shape, look) < 0.0f ? shape : -shape;
    const float3 n = crystal && !deep ? facet : dot(s.smooth_, look) < 0.0f ? s.smooth_ : foam ? shape_eye : deep ? facet : s.normal;
    const float3 over = foam ? shape_eye : facet;
    const float c = saturate(-dot(n, look));
    // Glass by its index against the medium about it (clear_ior_seen: air in water turns its rim to a mirror, a body
    // of no index in air mirrors nothing); water and foam against air.
    const float seen_ior = water || foam ? ior : clear_ior_seen(ior);
    const float f = rt_fresnel_seen(seen_ior, c);
    // R: the mirror ray's light, the radiance cache's at its hit where it holds that place, else the open sky's mean.
    // A wave's normal far off the plane at a grazing look sends the mirror under the water's own surface: turned up
    // over it, as the reflections' rays are (rt_reflect.hlsl). Left under it, the ray started below the sheet and met
    // the dark under the sea: Tear Drop's far water showed dark stripes along every crest where the game shows the sky.
    // Lifted along the face to just over it (kMirrorLift), a turn that goes to nothing as the ray comes up to the face:
    // mirrored again in the flat face, each triangle of a low curved dome (the Observatory's window, the blue star
    // capsules) turned the horizon its own way, a hard crease in the reflection along every edge.
    // Over the face on the eye's side (`facet`): the surface's own normal faces away from an eye that sees its back (a
    // skylight's pane from inside, its normals outward), and by it every mirror ray there was "under" the face and lifted
    // to graze its far side, where the sky picture's bright horizon laid a grey veil over the Observatory's skylight and
    // hid its stars (RTAAA-055, m17: the window 2.9 times m15's and the path tracer's).
    // Far water: waves under a pixel turn each mirror ray to another bit of the sky, white specks all over the far sea
    // under clouds. With distance their slopes leave the mirror's normal and go into the sky's blur below (the owner).
    const float far_sea = water && !rt_eye_under() ? smoothstep(kSeaFarFrom, kSeaFarTo, length(s.at)) : 0.0f;
    const bool slab = mode == kOpticIce && g_material.Load(here).a > 0.4f * kIceFaceted;  // ice with facets (rt_surface.hlsl)
    float3 dir = reflect(look, normalize(lerp(n, shape_eye, slab ? 1.0f - kIceMirrorLean : kSeaFarCalm * far_sea)));
    [branch] if (slab) {
        dir = reflect(look, normalize(lerp(n, shape_eye, 1.0f - kIceMirrorLean) + ice_shard_lean(at, s.at, look, shape_eye)));
    }
    if (dot(dir, over) <= 0.0f) {
        dir = normalize(dir - over * (dot(dir, over) - kMirrorLift));
    }
    // One the sea's own level still lies over meets the next wave and comes up off it: turned back over the still surface. Left
    // to go on (a ray does not meet the water it leaves), the far sides of the waves mirrored the bed.
    const uint ring = water ? rt_item_ring(at) : 0u;
    const float3 still = ring != 0u ? ring_still(ring, s.at) : shape_eye;
    float c_still = c;
    if (water) {
        c_still = abs(dot(still, look));
        const float down = dot(dir, dot(still, look) < 0.0f ? still : -still);
        dir = down < 0.0f ? normalize(dir - (2.0f * down) * (dot(still, look) < 0.0f ? still : -still)) : dir;
    }
    uint seed = rt_seed(id.xy, g_more.y, 59u);
    // The eye under water: the mirror ray leaves a glass or a bubble in the water (rt_shade.hlsli g_look_under), so what
    // it meets is seen through the water's way, the sea's surface from inside (Snell's window, total internal
    // reflection past it), never the open sky.
    const bool under_look = rt_eye_under() && !water && !foam;
    g_look_under = under_look;
    // The shells on its way (rt_look_shells: a bubble, a barrier, a dome drawn blended, never its own) and the
    // particles (mirror_sprites), as the opaque layer's mirrors see them: by the solid walk alone the Observatory's
    // glass floor mirrored Rosalina and no bubble about her, the Kamek barriers none.
    g_look_shells_own = item - 1u;
    const float3 mirror_from = rt_ray_origin(s, dir);
    // R1 (audit 03 §5.6, water_optics.hlsli decide_paths): water's and a fall's mirror is traced where it carries
    // kPathCut (5%) of the pixel's expected light at least (its Fresnel share of the sky's light along it against what
    // shows through, T, by the rest); under that the sky's light along it, prefiltered, never nothing. Glass's always.
    InterfacePaths paths;
    // The water's face from below: what it mirrors and lets in is T's already (rt_transmit.hlsl from_under). Mirrored here too, as from the air,
    // its waves sent back the open sky in hard white specks over everything a swimmer saw.
    paths.fresnel = water && rt_eye_under() ? 0.0f : water || foam ? meniscus_fresnel(c, seen_ior, water ? waterline_seen(int2(id.xy), guide.r) : 1.0e4f) : f;
    // Of every water: a bay's waves with no such rule showed the sky whole on each face turned from the eye, white flecks over its bed.
    if (water && !rt_eye_under()) {
        const float level = meniscus_fresnel(c_still, seen_ior, 1.0e4f);
        paths.fresnel = min(paths.fresnel, lerp(level, paths.fresnel, kWaveMirror));
    }
    // Waves too small to be drawn turn the sea's faces every way: from low over it they mirror far less than a flat sheet does, by their
    // slopes' spread (Bruneton, Neyret and Holzschuch 2010, the mean Fresnel share of a rough sea). By the flat sheet's whole mirror Buoy
    // Base's far sea was the navy of its sky, none of its own colour left.
    if (water && !rt_eye_under()) {
        const float spread = 0.70710678f * g_material.Load(here).r * g_material.Load(here).r;
        paths.fresnel = saturate(paths.fresnel * pow(max(1.0f - c, 1e-3f), 5.0f * (exp(-2.69f * spread) - 1.0f)) / (1.0f + 22.7f * pow(spread, 1.5f)));
    }
    // The owner (12-22): what near water mirrors, a little less than it does, easier on the eyes; the light goes through instead.
    // The far sea's mirror is whole: there it is the sea's own colour.
    if (water && !rt_eye_under()) {
        paths.fresnel *= lerp(kWaterMirrorShown, 1.0f, far_sea);
    }
    // Water that mirrors little (kShellsLeast: seen steeply) shows no shells: what is left of one is under a twelfth.
    g_look_shells = !under_look && (!water || paths.fresnel >= kShellsLeast);
    paths.transmittance = 1.0f;
    paths.reflect_prefiltered = luminance(rt_sky_light(dir));
    paths.refract_estimate = luminance(t);
    const PathDecision cut = decide_paths(paths);
    // A fall's mirror always traced: its Fresnel share swings with each rib, and cut by R1 a pixel's mirror went from
    // traced to the sky's mean and back as the ribs ran down (popping slats under the lip).
    const bool mirror_traced = !water || cut.trace_reflection || !cut.trace_refraction;
    const float turn = mirror_normals_turn(int2(id.xy), item, s.smooth_);
    const float mirror_cone = abs(g_ray.x) + min(2.0f * turn, kMirrorConeTurns * abs(g_ray.x)) +
                              0.5f * g_material.Load(here).r;
    RtLook l = (RtLook)0;
    if (mirror_traced) {
        g_look_eye = crystal || mode == kOpticGlass || mode == kOpticIce || mode == kOpticFilm;  // the sky as drawn: the lighting sky's fill lay as milk over every clear skin
        l = rt_look(mirror_from, dir, kMirrorReach, mirror_cone, kClearFaces, true);
        g_look_eye = false;
    }
    g_look_under = false;
    g_look_shells = false;
    g_look_shells_own = 0xFFFFFFFFu;
    const float mirror_way = l.hit ? clamp(l.far_, 1.0f, kMirrorWayMost) : 0.0f;
    float3 o = rt_sky_mean();
    if (l.hit) {
        o = rt_sharc_find_drawn(l.h.at, l.h.ns, o, rt_sample3(id.xy, g_more.y, kSampleMirrorCell), seed);
    }
    // Shaded whether the mirror was traced or not (a look not traced is empty: nothing pending, no hit, nothing shown),
    // the sky's light chosen after: a branch around the inlined hit shading with its sun and light rays made Apple's GPU
    // compiler stop in its instruction emission (MTLCompilerService, XPC_ERROR_CONNECTION_INTERRUPTED; Apple M6, macOS
    // 27), and Metal made no pipeline of this pass. The same light on every API.
    const float3 shaded = rt_look_shaded(l, kRtShadeSunRay | (rt_clear_lamp_rays(glass) ? kRtShadeLightRay : 0u) | (water ? kRtShadeLightOne : kRtShadeLightWhole), o, seed,
                                         rt_clear_from_cell(glass));  // (in glass one lamp's grain shows)
    float3 r = mirror_traced ? shaded : rt_sky_light(dir);
    if (mirror_traced && !under_look && (!water || paths.fresnel >= kSpritesLeast)) {
        // To the first thing the mirror ray meets on its line (l.far_): by its last leg's length (l.h.far, from the last
        // clear face passed) a sprite behind glass was cut short, and one past the dome or the water laid over them.
        r = mirror_sprites(mirror_from, dir, l.met ? l.far_ : kMirrorReach, mirror_cone, r);
    }
    if ((crystal || mode == kOpticGlass || mode == kOpticFilm) && !under_look && !l.hit) {
        // First the sky the player sees there; the studio light only where that is darker, and none on a soap film.
        r = max(r, rt_sky_picture_by(g_wrap, dir));
        if (mode != kOpticFilm && !crystal) {
            // A ball of coated glass (a metal share) shows its soft lights under any sky: they are what one knows its coat by.
            const float coated = (g_items.Load(at + 44u) >> 24u) != 0u ? smoothstep(0.0002f, 0.001f, turn) : 0.0f;
            float above;
            const float3 coat_light = rt_coat_studio(dir, n, above);
            // A flat pane takes the soft box and the strip alone: the fill lay as a milky haze along a box's far edge.
            const float3 coat_seen = r * lerp(0.35f, 1.0f, above) + coat_light;
            const float3 flat_seen = max(r, rt_studio(dir, n, 0.0f) * glass_empty_sky(dir));
            r = max(r, rt_studio(dir, n) * glass_empty_sky(dir));
            r = lerp(lerp(flat_seen, r, smoothstep(0.0002f, 0.001f, turn)), coat_seen, coated);
        }
    }
    if (deep && !under_look) {
        const float3 whole = rt_clear_art(at);
        r = lerp(rt_lum(r) * (whole * whole) / max(rt_lum(whole * whole), 1e-4f), r, kDeepMirror) * (kDeepMirrored * lerp(kDeepRim, 1.0f, smoothstep(0.1f, 0.5f, c)));
        r += max(g_sun_light.rgb, 0.0f) * deep_shine(n, look, dir);
    } else if (crystal && !under_look && rt_optics(at).body > 0.0f) {  // (none: a hollow shell, rt_records.h kRtGemHollow)
        const float3 art = sqrt(rt_clear_art(at));  // in the stone's pale hue, by as much as the stone shows it
        r = max(r, (rt_studio(dir, n) + glass_rim(c, turn, sun + sky)) * art);
    } else if (mode == kOpticGlass && !under_look) {
        const float skin = saturate(rt_optics(at).shine);
        r = max(r, glass_rim(c, turn, sun + sky) * (skin * skin));
    }
    if (water && !rt_eye_under() && ring_on_rail(ring)) {
        r = channel_water(r, rt_sky_mean());
    }
    if (far_sea > 0.0f && !l.hit) {
        r = lerp(r, rt_environment_sky(g_wrap, dir, kSeaFarRough), far_sea);
    }
    // The sun's glint, by its visibility at the surface (all of it where no sun is traced: then no sun's light either).
    const float material_rough = g_material.Load(here).r;
    // Crystal and glass (not ice) are polished dielectric skins: kCrystalGlint or kGlassGlint to kPolishedMost whatever
    // the row's roughness, so the Fresnel mirror of Mario, the coins and the sky and the glints stay crisp on them.
    const bool polished = crystal || mode == kOpticGlass;
    // A fall's water, white water and tearing (rt_waves.hlsli fall_water_at): its face polished water while whole and
    // its strands rougher (fall_sheet_roughness), its white water no rough mirror but light scattered (rt_transmit.hlsl).
    FallWater fall_w = (FallWater)0;
    // Water a fall strikes (rt_waves.hlsli fall_plunge): its white water's share, a dense froth over the water's T that
    // scatters the light reaching it from every side, kPlungeAlbedo of it (the fall's own white water, rt_transmit.hlsl
    // fall_light: the sun whole, as it reaches the surface, and the sky), no mirror. Laid here, not in T: a second walk
    // of the falls in the transmit pass put it over a start pass's DXIL bound (rt_caps_tests).
    // The waves' own white water (rt_surface.hlsl water_foam: the crests' lace, the shore's swash) lies on the rest of the pixel, lit
    // and mirrorless alike: `plunge` is the share of both.
    const float struck = water ? fall_plunge(rt_wave_world(s.at)) : 0.0f;
    const float2 waves_own = water ? g_material.Load(here).ga : float2(0.0f, 0.0f);
    // From below it is no white: its bubbles lie on the far side of the face, and shone there as hard white specks over a swimmer.
    const float crest_sss = waves_own.x, wave_foam = rt_eye_under() ? 0.0f : waves_own.y;
    // A sheet of white the game blends over still water lies on the pixel as froth too, in its own drawn colour.
    const float4 froth_layer = water && rt_optics(at).body > 0.0f ? g_layer_base.Load(here) : float4(0.0f, 0.0f, 0.0f, 0.0f);
    const float froth_sheet = rt_froth_cover(froth_layer.a);
    const float plunge_waves = saturate(struck + wave_foam * (1.0f - struck));
    const bool ice = mode == kOpticIce;
    const float plunge = saturate(plunge_waves + froth_sheet * (1.0f - plunge_waves));
    if (foam) {
        [branch] if ((g_items.Load(at + 4u) & kItemAlphaTested) != 0u) {
            fall_w = fall_flecks();
        } else {
            fall_w = fall_water_at(rt_wave_world(s.at), rt_world_dir(shape_eye), -s.at.z * abs(g_ray.x), saturate(-dot(shape_eye, look)));
        }
        r = lerp(r, rt_sky_mean(), kFallMirrorBroken * fall_w.air);  // a broken face holds no sharp picture
    }
    const float rough = deep ? kDeepGlint : polished ? clamp(material_rough, crystal ? kCrystalGlint : kGlassGlint, kPolishedMost)
                                 : foam ? fall_sheet_roughness(fall_w)  // the water's own: the row's is its paint's (0.40, 1.00 on Beach Bowl's: a matte fall)
                                 : water ? clamp(material_rough, kWaterGlint, kSeaGlitter) : max(material_rough, kGlassGlint);
    // The highlight's index is the face's relative one, as the mirror's, its reciprocal where under 1 (the same
    // reflectance head-on): by the record's own 1.01 an air bubble's head-on reflectance was 0.000025 where water against
    // air gives 0.02. A body of no index (1) has none.
    const ShadeMaterial m = shade_material(float3(0.0f, 0.0f, 0.0f), rough, 0.0f, seen_ior < 1.0f ? 1.0f / seen_ior : seen_ior,
                                           float3(0.0f, 0.0f, 0.0f), 0u);
    const ShadeLobes lobes = shade_lobes(m, max(c, kShadeNvLeast));
    float3 v = float3(1.0f, 1.0f, 1.0f);
    if (sun_traced) {
        v = saturate(g_sun_soft.Load(here).rgb);
    }
    // How open a slab of ice is about what stands on it (ice_taken): rays over the half space of its still face, their spread turned by
    // the pixel and the frame, as every light here is, for the filter over time. By the stage's constant sky alone a stump, a boulder
    // and Mario left no dark on Freezeflame's lake and stood on it like cut-outs (the owner, 12-22).
    float open_ = 1.0f;
    if (slab) {
        const float2 turned = rt_sample(id.xy, g_more.y, kSampleNear);
        const float3 side = normalize(abs(shape_eye.y) < 0.9f ? cross(shape_eye, float3(0.0f, 1.0f, 0.0f)) : cross(shape_eye, float3(1.0f, 0.0f, 0.0f)));
        const float3 across = cross(shape_eye, side);
        float taken = 0.0f;
        [loop] for (uint k = 0u; k < kIceOpenRays; ++k) {
            const float up2 = (float(k) + turned.x) / float(kIceOpenRays);  // by the cosine: the disc's rings in equal parts
            const float ring_ = sqrt(up2), about = 2.39996f * float(k) + 6.2831853f * turned.y;
            const float3 way = normalize((side * cos(about) + across * sin(about)) * ring_ + shape_eye * sqrt(max(1.0f - up2, 0.0025f)));
            uint met;
            const float far_ = occluder_at(rt_ray_origin(s, way), way, kIceOpenReach, kMaskSolid | kMaskCutout | kMaskGlow, false, met);
            taken += far_ >= 0.0f ? ice_taken(far_) : 0.0f;
        }
        open_ = 1.0f - taken / float(kIceOpenRays);
    }
    // The waterline's meniscus: the mirror rises toward a grazing one over kMeniscusPixels (1.5 px) at the line.
    const float water_f = paths.fresnel;
    const RtOptics optics = rt_optics(at);
    // An air bubble (an index under kRtAirMost, met in water): a body of air, all of it optics, as a real one is: its
    // middle the diverging lens of air in water (rt_transmit.hlsl walks it as a body), its rim the Fresnel mirror, whole
    // past the critical angle (48.6 degrees: a liquid-silver ring of what lies about it, the lit surface and Snell's
    // window over it), its glints full.
    const bool air_body = mode == kOpticAirBubble;
    // A soap film: a thin shell (thinner than kRtFilmThick units) of water's index, in air.
    const bool film = mode == kOpticFilm;
    // A film's reflectance, each colour (rt_film_airy over its two faces' interference, rt_film_swing), tinted by the hue
    // its record carries (a code-drawn bubble's warning pulse, the item's colour word; white for a bubble of no colour);
    // what it lets through the rest. `film_gain` its glints against one face's.
    float3 film_r = f.xxx, film_gain = float3(1.0f, 1.0f, 1.0f), film_dye = float3(1.0f, 1.0f, 1.0f);
    if (film) {
        const uint colour_word = g_items.Load(at + 48u);
        const float3 hue = rt_lin(float3(float(colour_word & 255u), float(colour_word >> 8u & 255u), float(colour_word >> 16u & 255u)) / 255.0f);
        film_r = rt_film_airy(f, rt_film_swing(c, n, s.at)) * hue / max(max(hue.r, max(hue.g, hue.b)), 0.002f);
        film_gain = film_r / max(f, 1e-4f);
        // A code-drawn bubble's warning (its colour word, white until it is about to burst) dyes what is seen through
        // it too: in its few parts of mirror alone the game's warning could not be seen.
        if (g_items.Load(at + 60u) == kRtSiteBubbleIndex) {
            film_dye = hue / max(max(hue.r, max(hue.g, hue.b)), 0.002f);
        }
    }
    // A crystal's glints never under the class's own (a cut stone's facets flash the sun whole); a bubble's whole.
    const float shine = !glass || air_body || film ? 1.0f : crystal ? max(optics.shine, 1.0f) : optics.shine;
    // A silvered pane (glass with a metal share: a mirror floor): the pane's own Fresnel F, and under it the
    // silver's kSilver, seen through the glass twice (in and back out: (1 - F)^2) with the light it sends back between the
    // two faces (1 / (1 - F R)). The view through passes what the silver does not take.
    const float silver = mode == kOpticGlass ? kSilver * float(g_items.Load(at + 44u) >> 24u) / 255.0f : 0.0f;
    // A pane (glass or ice thinner than kPaneThick: a dome's, a ball's, a window's shell) is a slab of two faces: what
    // passes the first and comes back off the second, again and again between them (Stokes), sends back 2F / (1 + F) in
    // all and passes (1 - F) / (1 + F) (rt_transmit.hlsl the far wall's the same). By the one face's F a glass dome in
    // space mirrored half the starfield, the lava and the sun a real one does: dull and dark over what it holds.
    const bool pane = (mode == kOpticGlass || mode == kOpticIce) && rt_finite(asfloat(g_items.Load(at + 68u))) < kPaneThick;
    if (silver > 0.0f) {  // a ball's coat has its glass's hue, deeper than the nearly clear glass, the soft lights in it too (gold over a blue sky stood as a pink veil)
        const float3 gold = lerp(pow(max(rt_clear_through(at), 1e-3f), kCoatHue), float3(1.0f, 1.0f, 1.0f), 0.7f * smoothstep(1.0f, 6.0f, rt_lum(r)));  // white at the heart of a light
        r *= lerp(float3(1.0f, 1.0f, 1.0f), gold, smoothstep(0.0002f, 0.001f, turn));
    }
    const float face_f = pane ? 2.0f * f / (1.0f + f) : f;
    const float coat = silver > 0.0f ? smoothstep(0.0002f, 0.001f, turn) : 0.0f;
    const float silvered_f = coat > 0.0f ? lerp(silver, lerp(kCoatLeast, kCoatMost, pow(1.0f - c, 1.4f)), coat) : silver > 0.0f ? f + (1.0f - f) * (1.0f - f) * silver / max(1.0f - f * silver, 1e-3f) : face_f;
    // A cut stone's edges sparkle (kCrystalSparkle): its mirror raised toward whole as the facet turns from the eye.
    // Ice's facets (rt_ice.hlsli): the light in them, and what one with air behind it turns back whole.
    const float ice_turned = slab ? kIceMirrorShown + max(g_material.Load(here).a - kIceFaceted, 0.0f) : 0.0f;
    const float mirror_f = crystal ? silvered_f + (1.0f - silvered_f) * kCrystalSparkle * pow(1.0f - c, 4.0f)
                           : ice   ? silvered_f + (1.0f - silvered_f) * ice_turned
                           : water || foam ? water_f : silvered_f;
    const float3 glint = (shade_highlight(m, lobes, n, -look, rt_sun_about(n), g_sun.w) * sun * v + (mirror_traced ? float3(0.0f, 0.0f, 0.0f) : rt_grid_glints(s.at, n, -look, m, lobes))) *
                         (shine * film_gain * (pane ? 2.0f / (1.0f + f) : 1.0f)) * (water ? sun_path(still, look) / (1.0f + pow(material_rough / kSeaGlitter, 4.0f)) : 1.0f) * (foam ? fall_mirror_share(fall_w) : 1.0f - plunge);
    float3 under = t;
    float frame_share = 0.0f;  // a fall: the share of the opaque layer's picture under it (below)
    float fall_matte = 0.0f;   // a fall: the share its white water covers (no mirror there)
    if (foam) {
        // A fall's sheet: T is the whole of it (rt_transmit.hlsl): what lies behind as its flowing face bends it,
        // through its water, its white water lit as foam, and the air between its strands. The mirror and the sun's
        // glint lie over its clear water alone (fall_matte: white water scatters and an air gap is no face; neither
        // mirrors anything). No picture of the game's: its paint stands for the white water and the colour the tracer
        // gives it (RT-AAA spec, Rule 0).
        // The frame's share under it is its foot's fade alone (rt_transmit.hlsl fall_foot), mirror and all.
        fall_matte = 1.0f - fall_mirror_share(fall_w);
        frame_share = saturate(2.0f * (1.0f - through.a));
    } else if (ice) {
        // The light in its facets (rt_surface.hlsl: rt_ice.hlsli ice_glow) added over the look through, as the game adds it, and lit
        // from all about: the sun that comes into ice wanders, so a shadow on it is soft and never black.
        if (slab) {
            const float3 glow = rt_lin(g_layer_base.Load(here).rgb);
            under = t * ice_through_open(open_) +
                    glow * ice_lit(through.a) * ice_light(v, sun, sky * open_, dot(n, rt_sun_about(n)));
        }
    } else if (glass && !air_body && !film && !crystal) {
        // Crystal, glass and ice are polished skins over a volume: their body is the light scattered inside them along the
        // way through (rt_transmit.hlsl, the Beer-Lambert walk and its in-scatter), never a flat paint laid on the
        // face: laid there it read as matte clay over every crystal with a body in its row (Space Junk's, Gusty
        // Garden's, the breakable ones), the mirror and the stone inside under it, and over ice as fog.
        // What a silvered pane's silver sends back is out of it already: the view through is taken by 1 - silvered_f, which
        // is (1 - F)(1 - s) / (1 - F s), the one share the glass and its silver leave. Taken by 1 - s here again, a
        // mirror floor showed what is under it at (1 - s)^2, a fifth of what it lets through.
        under *= lerp(float3(1.0f, 1.0f, 1.0f), kCoatPasses, coat);  // a coat of gold takes a part too: a deep clear middle
    } else if (water) {
        // Under the mirror and beside the white water, as all the water's own light is (keep_rgb): by the sun that reaches it.
        const float toward = saturate(dot(look, rt_sun_about(n)));
        under += rt_water_body() * kCrestHue * sun * v * (crest_sss * (toward * toward * toward + kCrestWrap * saturate(1.0f - c)));
    }
    // White water over a share of a pool's pixel: that share of it whole, beside the liquid, whose mirror takes from the
    // liquid's own light alone (below). Mixed into what shows under the mirror, the froth was dimmed by it too.
    const float3 froth = (kPlungeAlbedo * plunge_waves * (1.0f - froth_sheet) + min(rt_lin(froth_layer.rgb), 0.9f) * froth_sheet) * (sun * v + sky);
    // Water's traced mirror whole, by its Fresnel share (the owner, 12-08: "more reflective"; RT-AAA spec, Subsystem
    // 4.1: the sky, the clouds, the islands, the piers and Mario mirrored over shallow and deep water alike); a fall's
    // over all but its white water (fall_matte: aerated water scatters, it mirrors nothing crisp).
    const float matte_share = foam ? fall_matte : plunge;
    // A bubble: two films (a sphere's chord meets both at one angle), each sending back film_r and passing the rest
    // (Airy: a film absorbs nothing). Between them they send back 2 R / (1 + R), the near one's mirror standing for the
    // far one's, and pass (1 - R) / (1 + R), a colour at a time, the two shares together 1: T holds nothing of the far
    // film (rt_transmit.hlsl). With the far film's share added over a view through that had lost none of it, a bubble
    // sent back up to 4/27 more light than it met, at the brightest bands of its colours.
    const float3 mirror_rgb = film ? 2.0f * film_r / (1.0f + film_r) : (mirror_f * (1.0f - matte_share)).xxx;
    // A silvered pane of coloured glass mirrors in its colour: what the silver sends back passed the glass twice. By the
    // colour of its art at the pixel, the brightest channel whole (as bright as silver, in the glass's hue); the face's own
    // Fresnel share stays white. Uncoloured, the Beacon's ring mirrored the pale sky and read grey where the game's is
    // green or gold (row 296), and the Observatory's mirror floor lost its teal.
    float3 silver_hue = float3(1.0f, 1.0f, 1.0f);
    if (silver > 0.0f && mode == kOpticGlass) {
        // (A white row says no colour: the pink walkway's pink is a register colour its record reads as white.)
        const float4 paint = g_layer_base.Load(here);
        const float3 art = clear_blank_row(g_items.Load(at + 48u)) && paint.a > 0.5f * kRtLayerOwn ? min(rt_lin(paint.rgb), 0.9f) : rt_clear_body_art(at, paint);
        const float top = max(art.r, max(art.g, art.b));
        if (top > 0.02f) {
            silver_hue = (f + (silvered_f - f) * (art / top)) / max(silvered_f, 1e-3f);
        }
    }
    const float3 mirrored = mirror_rgb * silver_hue * r;
    // What the mirror takes from the face: its Fresnel share (a film's, each colour). A fall's T has its clear water's
    // share taken already (rt_transmit.hlsl fall_water_light: (1 - F) of the light into the sheet), its air gaps and white
    // water none: by taking the share of the whole of T here too, the gaps and the froth were dimmed by a mirror they do
    // not have and the clear water twice (TO-PEER Batch A).
    // A pool's white water leaves the liquid 1 - plunge of the pixel: that share of its mirror (mirror_rgb) and of the rest.
    const float3 keep_rgb = foam ? float3(1.0f, 1.0f, 1.0f) : 1.0f - plunge - mirror_rgb;
    const float3 below = keep_rgb * under * film_dye + froth;
    float3 colour = view == 2u ? below : view == 5u ? mirrored + glint : mirrored + glint + below;
    // Over the opaque layer by its share (a shore's edge, thin water over ground); white water lies whole over it.
    float cover = mode == kOpticIce ? 1.0f : saturate(through.a);  // ice: ice_lit_kept, not a share
    if (water && view == 0u) {
        const float share = cover;
        cover = plunge + (1.0f - plunge) * share;
        colour = (froth + share * (colour - froth)) / max(cover, 1e-3f);
    }
    if (view == 0u) {
        // A pane that is switched off (the Observatory's glass decks) is dark slate as every other part is (rt_material.hlsli kItemOffShade):
        // nothing seen through it, no hue of its own, its mirror dimmer. It was one black, with no shadow and no sky on it.
        const float lit = rt_item_lit(g_items.Load(at + 4u));
        if (lit < 1.0f) {
            const float3 slate = kItemOffPane * kItemOffHue * (sun * v + sky) + (mirror_rgb * r + glint) * kItemOffShine;
            colour = lerp(slate, colour, lit);
        }
        const bool air_traced = (g_pass.z & 2u) != 0u;
        const float4 air = air_traced ? rt_air_seen(g_scatter, g_wrap, float2(id.xy) + 0.5f, -s.at.z) : float4(0.0f, 0.0f, 0.0f, 1.0f);
        colour = rt_eye_medium(colour, air, air_traced, s.at);
    }
    // A fall over the opaque layer's picture by its alpha, 1 less the frame's share under it (what its sheets and the
    // mirror's share leave of it), as the game blends the fall's draw over the frame: its colour over that alpha.
    // A fall's sheet whole over its foot's share: the frame under it where it fades into what it falls on.
    const float sheet_a = 1.0f - frame_share;
    const bool as_light = (g_pass.z & 8u) != 0u;
    const float3 shown = as_light ? max(colour, 0.0f) : rt_tone(colour);
    // Over the opaque layer by its share (a shore's edge; a fall's alpha); a colour not finite counted before rt_finite
    // shows it black (rt_transmit.hlsl's count, RTAAA-042).
    rt_count_sum(52u, rt_is_finite(shown) && rt_is_finite(sheet_a) ? 0u : 1u);
    clear_told(id.xy, rt_finite(float4(shown, foam ? sheet_a : cover)), mirror_way);
}

[numthreads(8, 8, 1)]
void main(uint3 group : SV_GroupID, uint3 within : SV_GroupThreadID) {
    // Every pixel of its tile, or this frame's half of the checkerboard (rt_checker.hlsli).
    const uint3 id = rt_checker_pixel(clear_tile_thread(kBuildTiles, group.xy, within.xy, g_pass.y != 0u));
    uint width, height;
    g_out.GetDimensions(width, height);
    // Its row partner, left out with no traced pixel of its surface beside it, traced here too. One call in a loop: the
    // body inlined once (twice, the SPIR-V of rt_transmit.hlsl overflows its ids).
    const uint3 partner = rt_checker_partner(id);
    const bool also = g_pass.y != 0u && partner.x < width && partner.y < height &&
                      rt_checker_lone(int2(partner.xy), g_guide, width, height);
    [loop] for (uint n = 0u; n < (also ? 2u : 1u); ++n) {
        clear_pixel(n == 0u ? id : partner, n != 0u);
    }
}
