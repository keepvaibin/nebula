// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The stage's sky and sun as the tracer reads them, every number from the stage's one celestial record
// (galaxy/render/pbr/celestial.h): its first body's `toward`, turned into the eye's space by the host once a frame, is
// g_sun.xyz, and the shadow rays, the diffuse light, the highlights, the flare and the disc on the screen all take it
// from here. Nothing in this file knows a camera, a player or an area, and nothing can give a stage a second sun: a stage
// between two wide ones across from each other lights each surface by the one it faces (rt_frame.hlsli rt_sun_about).
//
// The picture is the sky about the eye on six faces side by side: the stage's HDR cube, its moons and planets, and its
// stars (pbr/celestial_sky.hlsl and pbr/sky_stars.hlsl draw it), linear light, 1 = 100 cd/m2. Its own sun is not in it:
// a ray that reaches the sun's place takes its light from the highlight (rt_shade.hlsli), once at every roughness.
// What a ray that leaves the scene meets is the lighting sky: that picture, plus the stage's soft glow (rt_sky_glow)
// where the picture alone is too dim to light by. Only the eye sees the picture as it is.
#ifndef NEBULA_RT_SKY_HLSLI
#define NEBULA_RT_SKY_HLSLI

#include "rt_frame.hlsli"
#include "rt_sky_glow.hlsli"
#include "../pbr/sky_core.hlsli"

Texture2D<float4> g_sky_picture : register(t7);

// ---- The stage's sun.
// Toward it (the eye's space, unit); the radius of its disc over its distance; its light on a face square to it.
float3 rt_sun_toward() {
    return g_sun.xyz;
}
float rt_sun_spread() {
    return g_sun.w;
}
float3 rt_sun_light() {
    return max(g_sun_light.rgb, 0.0f);
}
// A stage with a sun whose shadows are traced this frame.
bool rt_sun_traced() {
    return (g_more.z & 1u) != 0u;
}

// ---- The sky's light.
// The lighting sky's glow along `dir`, and the lighting sky where the drawn one shows `drawn` there.
float3 rt_sky_glow(float3 dir) {
    return max(g_sky_glow.rgb, 0.0f) * rt_sky_glow_shape(dot(dir, g_sky_up.xyz), dot(dir, g_sky_bright.xyz));
}
float3 rt_sky_lit(float3 drawn, float3 dir) {
    const float3 luma = float3(0.2126f, 0.7152f, 0.0722f);
    const float even = dot(max(g_sky_glow.rgb, 0.0f), luma), own = dot(max(g_sky_light.rgb, 0.0f), luma) - even;
    const float3 sky = drawn * g_sky_glow.w + rt_sky_glow(dir) * rt_sky_glow_drawn(dot(drawn, luma) * g_sky_glow.w, own, even);
    const float toward = dot(dir, g_sky_body_way.xyz);
    return float3(rt_sky_body(sky.r, toward, g_sky_body_way.w, g_sky_body.r), rt_sky_body(sky.g, toward, g_sky_body_way.w, g_sky_body.g),
                  rt_sky_body(sky.b, toward, g_sky_body_way.w, g_sky_body.b));
}
// The drawn sky alone, out of the lighting sky `lit` along `dir`.
float3 rt_sky_unglowed(float3 lit, float3 dir) {
    const float3 luma = float3(0.2126f, 0.7152f, 0.0722f), glow = rt_sky_glow(dir);
    const float even = dot(max(g_sky_glow.rgb, 0.0f), luma), own = dot(max(g_sky_light.rgb, 0.0f), luma) - even;
    return max(lit - glow * rt_sky_glow_lit(dot(lit, luma), dot(glow, luma), own, even), 0.0f);
}
// What a white surface open to the whole sky shows: the lighting sky's mean (the host's, rt_records.h rt_stage_light).
float3 rt_sky_mean() {
    return max(g_sky_light.rgb, 0.0f);
}
// The open sky's light about a face turned to `n`, where nothing better is known of it: the sky's mean over the share of
// its half of the world that lies above the horizon, (1 + n.up) / 2.
float3 rt_sky_about(float3 n) {
    const float l2 = dot(g_up.xyz, g_up.xyz);
    const float share = l2 > 0.25f ? saturate(0.5f + 0.5f * dot(n, g_up.xyz * rsqrt(max(l2, 1e-6f)))) : 1.0f;
    return rt_sky_mean() * share;
}

// What of the sky a lobe of `roughness` shows that mirrors `share` of what it meets (0 to 1), `sky` the lighting sky along its ray. A
// smooth strong mirror shows the picture; the wider the lobe, or the weaker the mirror (paint under a clear coat, seen square), the more it
// is light laid over the thing's own colour, in the hue the same sky's light has on every body (rt_sky_mean). The painted sky's own
// blue is up to four times as blue as that light: with it brown wood in the shade is navy, and red-brown paint violet.
float3 rt_sky_mirrored(float3 sky, float roughness, float share) {
    const float3 mean = rt_sky_mean();
    const float light = dot(mean, float3(0.2126f, 0.7152f, 0.0722f));
    const float veil = light > 1e-5f ? max(smoothstep(0.2f, 0.5f, roughness), 1.0f - smoothstep(0.1f, 0.3f, share)) : 0.0f;
    return lerp(sky, mean * (dot(sky, float3(0.2126f, 0.7152f, 0.0722f)) / max(light, 1e-5f)), veil);
}

// ---- The sky's picture.
bool rt_sky_drawn() {
    return g_sky_faces.x > 0.0f;
}
// Where a direction lies in the picture (sky_core.hlsli sky_picture_place, as celestial_sky.hlsl draws it), held half a
// texel inside its face so that no neighbour bleeds in.
float2 rt_sky_place(float3 dir, float2 size) {
    const SkyPlace p = sky_picture_place(dir);
    const float side = size.y * 0.5f;
    const float2 inside = clamp(float2(p.u, p.v) * side, 0.5f, side - 0.5f);
    return (float2(float(p.face % 3u), float(p.face / 3u)) * side + inside) / size;
}
// The sky's light along `dir` (the eye's space). A picture still drawn by the game's own programs holds the display's
// values (g_sky_faces.y 0) and is decoded here; the celestial picture holds light.
float3 rt_sky_picture_by(SamplerState linear_, float3 dir) {
    uint width, height;
    g_sky_picture.GetDimensions(width, height);
    const float3 held = max(g_sky_picture.SampleLevel(linear_, rt_sky_place(dir, float2(width, height)), 0.0f).rgb, 0.0f);
    return g_sky_faces.y > 0.0f ? held : rt_lin(held);
}

#endif
