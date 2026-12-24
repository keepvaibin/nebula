// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The wide target's colour (HDR output) as light for a denoiser that takes light, and its answer back (rt_light_boundary.hlsl).
// Plain arithmetic, so the same text runs on the processor (rt/rt_light_wide_tests.cpp).
//
// The wide target holds linear Rec.709 over paper white by a power of 1 / 2.2 (rt_tone.hlsli rt_display_wide), by the
// display curve at kPbrWidePeak; the last write brings that to the display's own peak (post_process.hlsl FinalWriteHdr). What a
// glow adds past white stays here as it stays without the denoiser: this target does not end at white.
#ifndef NEBULA_RT_LIGHT_WIDE_HLSLI
#define NEBULA_RT_LIGHT_WIDE_HLSLI

inline float3 rt_wide_to_light(float3 code) {
    return max(pbr_rec709_to_rec2020(pbr_display_inverse(pow(max(code, float3(0.0f, 0.0f, 0.0f)), 2.2f), kPbrWidePeak)), float3(0.0f, 0.0f, 0.0f));
}

// Light in Rec.709. What lies outside gives up saturation at its own luminance until it fits; a channel under 0 cut off alone
// turned its hue and made it brighter.
inline float3 rt_light_to_709(float3 light) {
    const float3 held = max(light, float3(0.0f, 0.0f, 0.0f));
    const float grey = dot(held, float3(0.2627002120f, 0.6779980715f, 0.0593017165f));  // Rec.2020's luminance, Rec.709's too
    return max(pbr_fit(pbr_rec2020_to_rec709(held), grey, 3.0e38f), float3(0.0f, 0.0f, 0.0f));
}

// ---- Light in Rec.709 for a denoiser made for it, and its answer back, with nothing of a colour outside Rec.709 lost. As the Academy's reference
// gamut compression (ACES 1.3): how far a channel lies under the brightest one, over that one, is left as it is up to kRtEdge; from there to the
// farthest any light of Rec.2020 lies (kRtFarthest) it is bent into what is left to 1, where the channel is 0; and the bend has an exact inverse. It takes no
// notice of how bright the light is, so an albedo goes through the same and still divides the light.
static const float kRtEdge = 0.8f;
static const float3 kRtFarthest = float3(1.6f, 1.09f, 1.12f);  // the cyans, magentas and yellows of Rec.2020 seen from Rec.709 (rt_light_wide_tests.cpp)
inline float rt_edge_in(float under, float farthest) {
    const float past = under - kRtEdge, bend = 1.0f / (1.0f - kRtEdge) - 1.0f / (farthest - kRtEdge);
    return past > 0.0f ? kRtEdge + past / (1.0f + past * bend) : under;
}
inline float rt_edge_out(float under, float farthest) {
    const float past = min(under, 1.0f) - kRtEdge, bend = 1.0f / (1.0f - kRtEdge) - 1.0f / (farthest - kRtEdge);
    return past > 0.0f ? kRtEdge + past / (1.0f - past * bend) : under;
}
// A colour of Rec.709, a channel under 0 where it lies outside, brought in.
inline float3 rt_brought_in(float3 c) {
    const float most = max(max(c.x, c.y), c.z), one = 1.0f / max(most, 1e-12f);
    return most > 0.0f ? max(float3(1.0f - rt_edge_in((most - c.x) * one, kRtFarthest.x), 1.0f - rt_edge_in((most - c.y) * one, kRtFarthest.y),
                                    1.0f - rt_edge_in((most - c.z) * one, kRtFarthest.z)) * most, float3(0.0f, 0.0f, 0.0f))
                       : float3(0.0f, 0.0f, 0.0f);
}
inline float3 rt_light_given(float3 light) {
    return rt_brought_in(pbr_rec2020_to_rec709(max(light, float3(0.0f, 0.0f, 0.0f))));
}
inline float3 rt_light_answered(float3 answer) {
    const float3 c = max(answer, float3(0.0f, 0.0f, 0.0f));
    const float most = max(max(c.x, c.y), c.z), one = 1.0f / max(most, 1e-12f);
    const float3 out_ = float3(1.0f - rt_edge_out((most - c.x) * one, kRtFarthest.x), 1.0f - rt_edge_out((most - c.y) * one, kRtFarthest.y),
                               1.0f - rt_edge_out((most - c.z) * one, kRtFarthest.z)) * most;
    return max(pbr_rec709_to_rec2020(out_), float3(0.0f, 0.0f, 0.0f));
}

// How much of the light drawn over a pixel goes into its diffuse albedo, by `sends`, how much its surface sends back itself (rt_rr_guides.hlsl): whole over a black
// wall, which has nothing to weigh a spark by, and over a finished picture (2); none where the surface sends back kRtLaidLeast or more.
static const float kRtLaidLeast = 0.1f;
inline float rt_laid_share(float sends) {
    return sends > 1.0f ? 1.0f : 1.0f - smoothstep(0.0f, kRtLaidLeast, sends);
}

// A denoiser's answer may lie outside Rec.709: it mixes colours in Rec.2020, and rings about a bright edge.
inline float3 rt_light_to_wide(float3 light) {
    return pow(pbr_display(rt_light_to_709(light), kPbrWidePeak), 1.0f / 2.2f);
}

#endif
