// SPDX-License-Identifier: GPL-3.0-only
// The traced picture, as two images the renderer puts over the scene's opaque layer: it multiplies the scene's colour
// by Factor, then adds Added (out = scene x Factor + Added). Where the tracer knows a surface's own colour (S.base, a
// 1), the scene's colour goes (Factor 0) and Added is the traced shading: the colour under full light, linear, by the
// light the surface takes, the sun's (its traced visibility V, its facing), the sky's and the bounce's (I, where the
// sky and bounce light ran; else the open sky by the near field's openness O), the lamps' (D), brought to the scene's
// brightness by the stage's exposure: a surface square to the sun in full sun and open sky shows its colour as it
// is, so a ground under a low sun is darker, as it is lit, and a shadow is the sky's share alone, the colour the sky
// and the bounce give it. Then the display's range: AgX's roll-off (Sobotka; the polynomial fit of Wrensch 2023)
// with a little more saturation, so a lit highlight bends to white and never clips; in the wide scene (HDR output)
// the light past white goes as it is. The console's light, clamped at white, goes with the scene's colour. Where only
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
// The sky's light (g_sky_light) is the dome's own as the host measured it (rt_glue.cpp: the lighting sky), whole.
// AgX's look: a little more saturation than its base, which greys the primaries (Mario's red, a coin's gold).
static const float kAgxSaturation = 1.15f;

// sRGB's encode, unclamped above 1 (the wide scene keeps light past white).
float3 rt_display(float3 c) {
    c = max(c, 0.0f);
    return lerp(1.055f * pow(c, 1.0f / 2.4f) - 0.055f, c * 12.92f, step(c, 0.0031308f));
}

// AgX (Troy Sobotka's; the fit of Benjamin Wrensch, "Minimal AgX Implementation", 2023): linear light to the
// display's encoding, its log range -12.47 to +4.03 stops about the middle grey; the inset and outset matrices as
// rows for mul(row vector, matrix).
float3 agx_curve(float3 x) {
    const float3 x2 = x * x, x4 = x2 * x2;
    return 15.5f * x4 * x2 - 40.14f * x4 * x + 31.96f * x4 - 6.868f * x2 * x + 0.4298f * x2 + 0.1191f * x - 0.00232f;
}
float3 rt_agx(float3 c) {
    const float3x3 inset = float3x3(0.842479062253094f, 0.0423282422610123f, 0.0423756549057051f,
                                    0.0784335999999992f, 0.878468636469772f, 0.0784336f,
                                    0.0792237451477643f, 0.0791661274605434f, 0.879142973793104f);
    const float3x3 outset = float3x3(1.19687900512017f, -0.0528968517574562f, -0.0529716355144438f,
                                     -0.0980208811401368f, 1.15190312990417f, -0.0980434501171241f,
                                     -0.0990297440797205f, -0.0989611768448433f, 1.15107367264116f);
    const float low = -12.47393f, high = 4.026069f;
    float3 v = mul(max(c, 1e-10f), inset);
    v = (clamp(log2(max(v, 1e-10f)), low, high) - low) / (high - low);
    v = saturate(agx_curve(v));
    const float luma = dot(v, float3(0.2126f, 0.7152f, 0.0722f));
    v = luma + kAgxSaturation * (v - luma);
    return saturate(mul(v, outset));
}

// The traced colour as the scene's target takes it: AgX into the display's range, or in the wide scene (g_more.z
// bit 19) the light past white as it is.
float3 rt_tone(float3 c) {
    return (g_more.z & 524288u) != 0u ? rt_display(c) : rt_agx(c);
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
    // A sheet drawn from both sides takes the sun on either (rt_sun.hlsl's facing).
    const float facing = saturate((flags & kSurfaceTwoSided) != 0u ? abs(turned) : turned);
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
    // The light it takes; the exposure that shows a surface
    // square to the sun, in full sun and open sky, as its colour (never by the sun's height: a low sun would lift the
    // whole picture by 1 / its height and burn every lit face white).
    const float3 light = sun * facing * v + sky_seen;
    const float exposure = 1.0f / max(dot(sun, kLuminance) + dot(sky, kLuminance), 1e-4f);
    const float4 base = g_base.Load(pixel);
    const float3 lamps = (g_pass.w & 2u) != 0u ? max(g_lamps.Load(pixel).rgb, 0.0f) : float3(0.0f, 0.0f, 0.0f);
    float cue = 1.0f;
    if ((g_more.z & 8192u) != 0u) {
        cue = landing_cue(pixel.xy, smooth_);
        rt_count_sum(33u, cue < 1.0f ? 1u : 0u);  // pixels under the landing cue
    }
    const float3 colour = rt_lin(base.rgb);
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
    g_added[id.xy] = float4(rt_tone(shaded), 0.0f);
}
