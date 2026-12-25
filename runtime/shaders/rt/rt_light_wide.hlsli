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
