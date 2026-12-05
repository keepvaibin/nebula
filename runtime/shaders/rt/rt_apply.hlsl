// SPDX-License-Identifier: GPL-3.0-only
// The traced picture, as two images the renderer puts over the scene's opaque layer: it multiplies the scene's colour
// by Factor, then adds Added (out = scene x Factor + Added). Where the tracer knows a surface's own colour (S.base, a
// 1), the scene's colour goes (Factor 0) and Added is the traced shading: the colour under full light, linear, by the
// light the surface takes, the sun's (its traced visibility V, its facing), the sky's and the bounce's (I, where the
// sky and bounce light ran; else the open sky by the near field's openness O), the lamps' (D), brought to the scene's
// brightness by the stage's exposure (a surface square to the sun in full sun and open sky at its colour), lifted
// toward the one that shows the player's ground in full sun at its colour, so a ground under a low sun is darker than
// a face square to it, as it is lit, and a shadow is the sky's share alone, the colour the sky and the bounce give it.
// Then the display's range: a shoulder on the brightest channel that keeps the hue, so a lit highlight bends to white
// and never clips; in the wide scene (HDR output) the light past white goes as it is. The console's light, clamped at white, goes with the scene's colour. Where only
// the record's colour is known (S.base a 0: no triangle found, a mesh past the bound arenas) that colour is shaded the
// same way: no pixel of the opaque layer takes the scene's colour by a factor. A glowing surface, the sky and a pixel
// with no surface keep the scene's.
// Under the player, the landing cue: the game's drop shadow under him (drawn by the raster no more) as a soft disc of
// shade along his drop, so where he will land shows as it does in the game.
// The surface's specular picture (rt_reflect_out.hlsl: the reflections, or I's light over the specular albedo, the
// lamps' highlights, the sun's highlight) adds over the diffuse, which takes the diffuse share its alpha holds.
// The lamps' light D in light units goes to LampsSeen, which the next frame's gather and reflections read at the hits
// the screen shows (rt_screen_lights).
// Pass constants: g_pass.w bit 0 the near field is bound (t13), bit 1 the lamps' D (t14), bit 2 I (t16), bit 3 the
// specular picture (t17).
#include "rt_common.hlsli"

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_sun_v : register(t11);     // rgb V filtered (rt_sun_blur's last step)
Texture2D<float4> g_material : register(t12);
Texture2D<float2> g_near : register(t13);      // x V_near over time (rt_near_time.hlsl); bound where g_pass.w bit 0
Texture2D<float4> g_lamps : register(t14);     // rgb D, the lamps' light filtered (rt_lights_space.hlsl's last step); bit 1
Texture2D<float4> g_base : register(t15);      // S.base: rgb the surface's colour under full light; bit 1
Texture2D<float4> g_indirect : register(t16);  // rgb I, the sky and bounce light (rt_indirect_up.hlsl); bit 2
Texture2D<float4> g_mirror : register(t17);    // rgb the specular picture in light units, a the diffuse share; bit 3
RT_FORMAT(rgba16f) RWTexture2D<float4> g_factor : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_added : register(u1);  // rgb what is added over the scene's colour
RT_FORMAT(rgba16f) RWTexture2D<float4> g_lamps_seen : register(u2);  // rgb D in light units (the next frame's hits)

// How much of the light the landing cue takes at its middle.
static const float kLandingCue = 0.30f;
// The display key over the exposure (which shows a face square to the sun, in full sun and open sky, at its colour),
// and how much of the exposure follows the sun's height over the player's ground (0 none, 1 the ground in full sun
// always at its colour), the height held at 17.5 degrees at least: a camera exposes for the ground the player stands
// on, so a low sun (Dusty Dune's 19 degrees) does not leave the sand at half its painted brightness, and the bound
// and the shoulder keep a face square to a low sun from burning white (at most 1.8 times the key).
static const float kDisplayKey = 0.95f, kGroundExposure = 0.75f, kGroundLowest = 0.3f;
// The sun a leaf's far side takes: a crown of leaves this share of its own (the cook's 0.6: some 0.36), a card or a
// petal drawn from both sides this much (a green leaf passes a fifth to two fifths of the light).
static const float kCrownBack = 0.6f, kLeafBack = 0.3f;
// The display curve's shoulder: a colour whose brightest channel is under kShoulder shows as it is; past it the
// brightest channel bends to 1 along an exponential (slope 1 where it starts), the colour scaled with it so its hue
// and saturation stay, and it loses a little saturation toward white as the light past white grows.
static const float kShoulder = 0.6f, kShoulderWhitening = 0.15f;

// sRGB's encode, unclamped above 1 (the wide scene keeps light past white).
float3 rt_display(float3 c) {
    c = max(c, 0.0f);
    return lerp(1.055f * pow(c, 1.0f / 2.4f) - 0.055f, c * 12.92f, step(c, 0.0031308f));
}

// Linear light into the display's range, linear out: lit sand, white stone and snow past white keep their hue and
// their texture's steps (the shoulder's slope at twice the start is still a third) and never clip.
float3 rt_shoulder(float3 c) {
    c = max(c, 0.0f);
    const float peak = max(c.r, max(c.g, c.b));
    if (peak <= kShoulder) {
        return c;
    }
    const float span = 1.0f - kShoulder;
    const float top = kShoulder + span * (1.0f - exp(-(peak - kShoulder) / span));
    const float whiten = 1.0f - 1.0f / (kShoulderWhitening * (peak - top) + 1.0f);
    return lerp(c * (top / peak), float3(top, top, top), whiten);
}

// The traced colour as the scene's target takes it, by the display key: the shoulder into the display's range, or in
// the wide scene (g_more.z bit 19) the light past white as it is.
float3 rt_tone(float3 c, float key) {
    c *= key;
    return (g_more.z & 524288u) != 0u ? rt_display(c) : rt_display(rt_shoulder(c));
}

// The landing cue (g_more.z bit 13; its line in g_pass_value, core::RtFrameInput::cue): on a face looking up against the
// drop, from above the feet to the drop's end, a disc as wide as the body, its edge widening with the fall as the drop
// light's (g_stage.w) and its shade fading toward the end. 1: no cue there.
float landing_cue(int2 pixel, float3 normal) {
    const float3 place = place_at(pixel);
    const float4 feet = g_pass_value[0], way = g_pass_value[1];
    const float start = g_pass_value[2].x;
    const float3 off = place - feet.xyz;
    const float along = dot(off, way.xyz);
    if (place.z == 0.0f || along <= start || along > way.w || dot(normal, way.xyz) >= 0.0f) {
        return 1.0f;
    }
    const float height = along - start;
    const float aside = length(off - along * way.xyz);
    const float wide = max(height * g_stage.w, 1.0f);
    const float under = 1.0f - smoothstep(feet.w - wide, feet.w + wide, aside);
    const float fade = 1.0f - saturate(height / max(way.w - start, 1.0f));
    return lerp(1.0f, 1.0f - under * fade, kLandingCue);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_factor.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int3 pixel = int3(id.xy, 0);
    const float4 guide = g_guide.Load(pixel);
    // A developer's view (core::RtFrameInput::view): 1 what each pixel is shaded from, 2 its colour, 3 its light, 4 the
    // sun's, 5 the specular picture, 6 I as traced (before its limits), 7 I with no neighbour's reservoir
    // (rt_indirect.hlsl), each by the exposure.
    const uint view = g_more.z >> 16u & 7u;
    if (guide.a == 0.0f) {
        g_factor[id.xy] = view == 1u ? float4(1.0f, 0.25f, 0.25f, 1.0f) : float4(1.0f, 1.0f, 1.0f, 1.0f);
        g_added[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        g_lamps_seen[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    const float3 smooth_ = rt_unoct(g_normals.Load(pixel).rg);
    const uint flags = uint(g_material.Load(pixel).b * 255.0f + 0.5f);
    if ((flags & kSurfaceEmissive) != 0u) {
        g_factor[id.xy] = float4(1.0f, 1.0f, 1.0f, 1.0f);  // shows itself
        g_added[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        g_lamps_seen[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    const float turned = dot(smooth_, g_sun.xyz);
    // A face turned from the sun takes none of it, but for a leaf: a sheet drawn from both sides (a leaf card, a petal)
    // or a crown of leaves (its item's far-side share, word 14 bits 26-31) passes part of the sun through to the side
    // the eye sees (rt_sun.hlsl traces V from that side), tinted by the leaf it passes: a backlit bush is a darker,
    // deeper green than its sunlit face, never brighter.
    const uint own_item = g_item_map.Load(pixel).x;
    const float crown = own_item != 0u ? float(g_items.Load(g_at.x + (own_item - 1u) * kItemBytes + 56u) >> 26u) / 63.0f : 0.0f;
    const float back_share = crown > 0.0f ? crown * kCrownBack : ((flags & kSurfaceTwoSided) != 0u ? kLeafBack : 0.0f);
    const float facing = turned >= 0.0f ? saturate(turned) : saturate(-turned) * back_share;
    const bool sun_traced = (g_more.z & 1u) != 0u;
    const float3 v = sun_traced ? saturate(g_sun_v.Load(pixel).rgb) : float3(0.0f, 0.0f, 0.0f);
    // The sky's light by how open the surface is to it near by (O: a foot's contact, a corner; 1 in the reference).
    const float open_ = (g_pass.w & 1u) != 0u ? saturate(g_near.Load(pixel).x) : 1.0f;
    const float3 sky = max(g_sky_light.rgb, 0.0f);
    const float3 sun = sun_traced ? max(g_sun_light.rgb, 0.0f) : float3(0.0f, 0.0f, 0.0f);
    // The sky's and the bounce's light as the surface takes it: I where the sky and bounce light ran (it holds the near
    // field's openness where that ran with it), held to its limits against the open sky; else the open sky by O.
    float3 sky_seen = sky * open_;
    if ((g_pass.w & 4u) != 0u) {
        sky_seen = rt_indirect_held(g_indirect.Load(pixel).rgb);
    }
    // The light it takes; the exposure that shows a surface square to the sun, in full sun and open sky, as its colour
    // (the light units the lamps and the specular picture are kept in).
    const float exposure = 1.0f / max(dot(sun, kLuminance) + dot(sky, kLuminance), 1e-4f);
    // The display's key: the exposure lifted toward the one that shows the player's ground in full sun at its colour.
    const float up_length = length(g_up.xyz);
    const float rise = up_length > 0.5f ? max(dot(g_sun.xyz, g_up.xyz) / up_length, kGroundLowest) : 1.0f;
    const float sun_luma = dot(sun, kLuminance), sky_luma = dot(sky, kLuminance);
    const float key = kDisplayKey * (sun_luma + sky_luma) /
                      max(sun_luma * (1.0f - kGroundExposure + kGroundExposure * min(rise, 1.0f)) + sky_luma, 1e-4f);
    const float4 base = g_base.Load(pixel);
    const float3 lamps = (g_pass.w & 2u) != 0u ? max(g_lamps.Load(pixel).rgb, 0.0f) : float3(0.0f, 0.0f, 0.0f);
    float cue = 1.0f;
    if ((g_more.z & 8192u) != 0u) {
        cue = landing_cue(pixel.xy, smooth_);
        rt_count_sum(33u, cue < 1.0f ? 1u : 0u);  // pixels under the landing cue
    }
    const float3 colour = rt_lin(base.rgb);
    // The sun through a leaf takes the leaf's hue on the way (half of it, the brightness kept).
    float3 sun_tint = float3(1.0f, 1.0f, 1.0f);
    if (turned < 0.0f && back_share > 0.0f) {
        const float leaf = dot(colour, kLuminance);
        sun_tint = leaf > 1e-4f ? lerp(sun_tint, min(colour / leaf, 3.0f), 0.5f) : sun_tint;
    }
    const float3 light = sun * sun_tint * facing * v + sky_seen;
    // The lamps' light in light units, for the next frame's hits the screen shows.
    g_lamps_seen[id.xy] = float4(lamps / exposure, 0.0f);
    const float4 mirror = (g_pass.w & 8u) != 0u ? g_mirror.Load(pixel) : float4(0.0f, 0.0f, 0.0f, 1.0f);
    if (view != 0u) {
        const float3 shown = view == 1u ? (base.a > 0.5f ? float3(0.2f, 0.9f, 0.2f) : float3(0.2f, 0.3f, 1.0f)) * (0.4f + 0.6f * facing)
                           : view == 2u ? colour
                           : view == 3u ? light * exposure * 0.5f
                           : view == 5u ? max(mirror.rgb, 0.0f) * exposure
                           : view >= 6u ? ((g_pass.w & 4u) != 0u ? max(g_indirect.Load(pixel).rgb, 0.0f) : sky) * exposure * 0.5f
                           : sun * facing * v * exposure * 0.5f;
        g_factor[id.xy] = float4(0.0f, 0.0f, 0.0f, 1.0f);
        g_added[id.xy] = float4(rt_display(shown), 0.0f);
        return;
    }
    // The traced shading in place of the scene's: the diffuse by its share, the specular picture over it.
    const float3 shaded = colour * saturate(mirror.a) * (light * exposure * cue + lamps) + max(mirror.rgb, 0.0f) * exposure * cue;
    rt_count_sum(32u, dot(light * exposure, kLuminance) < 0.98f ? 1u : 0u);  // pixels the traced light darkens
    rt_count_sum(34u, base.a > 0.5f ? 0u : 1u);                             // pixels shaded on the record's colour
    g_factor[id.xy] = float4(0.0f, 0.0f, 0.0f, 1.0f);
    g_added[id.xy] = float4(rt_tone(shaded, key), 0.0f);
}
