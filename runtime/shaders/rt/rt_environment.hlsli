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

// ---- Asked for by rt_reflect.hlsl and rt_reference.hlsl until their calls go (the integration notes' patch 01): no
// surface has a painted reflection, and no metal a floor.
static const float kRtBareMetal = 2.0f;  // over any metalness
bool environment_seen(int3 here, float3 n, float roughness, float3 vertex, out float3 seen) {
    seen = float3(0.0f, 0.0f, 0.0f);
    return false;
}
float3 environment_vertex(int3 here, float3 at) {
    return float3(1.0f, 1.0f, 1.0f);
}
float3 rt_bare_metal_floor() {
    return float3(0.0f, 0.0f, 0.0f);
}
float3 rt_bare_metal_floor_painted(uint at, float3 painted) {
    return rt_bare_metal_floor();
}
bool shade_matte(ShadeMaterial m) {
    return false;
}

#endif
