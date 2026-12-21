// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What a mirror shows where its ray meets nothing: the sky along it, spread over the lobe's width. A surface mirrors the
// scene and the sky and nothing else: no map of the game's stands for its surroundings, and a metal in front of a black
// sky is black.
#ifndef NEBULA_RT_ENVIRONMENT_HLSLI
#define NEBULA_RT_ENVIRONMENT_HLSLI

// The sky over a lobe about `dir` (the eye's space): along it for a polished face, going over to the sky's mean as the
// lobe widens to the half-sphere. `linear_`: the pass's sampler.
float3 rt_environment_sky(SamplerState linear_, float3 dir, float roughness) {
    const float3 mean = rt_sky_mean();
    const float wide = saturate(roughness * roughness * 1.25f);
    return rt_sky_drawn() ? lerp(rt_sky_picture_by(linear_, dir), mean, wide) : mean;
}

#endif
