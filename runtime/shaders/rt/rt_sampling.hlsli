// SPDX-License-Identifier: GPL-3.0-only
// The tracer's random numbers and the directions drawn with them: about a normal by the cosine, over a light's disc, over a
// GGX lobe. C++ compiles this file too, with shade_core.hlsli and rt_reference_paths.hlsli: rt_reference_tests.cpp runs the
// reference's own paths in scenes whose light has a closed form. rt_hash is rt_bindings.hlsli's.
#ifndef NEBULA_RT_SAMPLING_HLSLI
#define NEBULA_RT_SAMPLING_HLSLI

#include "shade_core.hlsli"

#if !defined(RT_INOUT)  // C++ gives its own: a reference
#define RT_INOUT(type) inout type
#define RT_OUT(type) out type
#endif

static const float kRtPi = 3.14159265f;

// ---- Numbers: a pixel's own stream of independent ones (path tracing wants white noise: every sample its own).
uint rt_seed(uint2 pixel, uint frame, uint use) {
    return rt_hash(pixel.x * 1973u + pixel.y * 9277u + frame * 26699u + use * 7919u + 1u);
}

float rt_random(RT_INOUT(uint) seed) {
    seed = rt_hash(seed + 0x9E3779B9u);
    return float(seed >> 8u) * (1.0f / 16777216.0f);
}

float2 rt_random2(RT_INOUT(uint) seed) {
    const float a = rt_random(seed);
    return float2(a, rt_random(seed));
}

// ---- Directions.
// Two directions at right angles to n (Duff et al. 2017, "Building an Orthonormal Basis, Revisited").
void rt_basis(float3 n, RT_OUT(float3) t, RT_OUT(float3) b) {
    const float s = n.z >= 0.0f ? 1.0f : -1.0f;
    const float a = -1.0f / (s + n.z);
    const float k = n.x * n.y * a;
    t = float3(1.0f + s * n.x * n.x * a, s * k, -s * n.x);
    b = float3(k, s + n.y * n.y * a, -n.y);
}

// The way to the eye and the way to a light in a surface's own frame, as the closure takes them (z the normal).
void rt_in_frame(float3 n, float3 to_eye, float3 to_light, RT_OUT(float3) v, RT_OUT(float3) l) {
    float3 t, b;
    rt_basis(n, t, b);
    v = float3(dot(to_eye, t), dot(to_eye, b), max(dot(to_eye, n), kPbrNvLeast));
    l = float3(dot(to_light, t), dot(to_light, b), dot(to_light, n));
}

// Over the half-space n faces, by the cosine (the chance of a direction is cos / pi).
float3 rt_cosine(float3 n, float2 u) {
    float3 t, b;
    rt_basis(n, t, b);
    const float r = sqrt(u.x), phi = 2.0f * kRtPi * u.y;
    return normalize(t * (r * cos(phi)) + b * (r * sin(phi)) + n * sqrt(max(1.0f - u.x, 0.0f)));
}

// Uniformly over the disc within `spread` (a tangent) of `toward`.
float3 rt_within(float3 toward, float spread, float2 u) {
    float3 t, b;
    rt_basis(toward, t, b);
    const float r = sqrt(u.x) * spread, phi = 2.0f * kRtPi * u.y;
    return normalize(toward + (t * cos(phi) + b * sin(phi)) * r);
}

// A normal of the GGX distribution as the view sees it (the distribution of Heitz 2018, "Sampling the GGX
// Distribution of Visible Normals", D_V(m) = G1(v) max(v.m, 0) D(m) / v.n), drawn by Dupuy and Benyoub 2023,
// "Sound and Robust Visible-Normal Sampling" (the visible hemisphere as the half vectors of the view and a point of a
// spherical cap): the same distribution with no basis about the view, about `n`, for the view `v` (toward the eye),
// alpha = roughness squared; the direction it reflects v to. A view under the shading horizon is taken at its horizon.
float3 rt_ggx_reflect(float3 n, float3 v, float alpha, float2 u) {
    float3 t, b;
    rt_basis(n, t, b);
    const float3 vl = float3(dot(v, t), dot(v, b), max(dot(v, n), 1e-4f));
    // Into the hemisphere's configuration (alpha 1), a point of the cap z in (-v.z, 1] there, their sum, and back.
    const float3 vs = normalize(float3(alpha * vl.x, alpha * vl.y, vl.z));
    const float phi = 2.0f * kRtPi * u.x;
    const float z = (1.0f - u.y) * (1.0f + vs.z) - vs.z;
    const float sin_theta = sqrt(saturate(1.0f - z * z));
    const float3 h = float3(sin_theta * cos(phi), sin_theta * sin(phi), z) + vs;
    const float3 m = normalize(float3(alpha * h.x, alpha * h.y, max(h.z, 1e-6f)));
    return reflect(-v, t * m.x + b * m.y + n * m.z);
}

#endif  // NEBULA_RT_SAMPLING_HLSLI
