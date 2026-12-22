// SPDX-FileCopyrightText: 2026 keepvaibin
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
// `bound`: how much of the cap under the horizon is kept, 1 the whole (rt_ggx_bound: what can still reflect over it).
float3 rt_ggx_reflect_in(float3 n, float3 v, float alpha, float bound, float2 u) {
    float3 t, b;
    rt_basis(n, t, b);
    const float3 vl = float3(dot(v, t), dot(v, b), max(dot(v, n), 1e-4f));
    // Into the hemisphere's configuration (alpha 1), a point of the cap z in (-bound v.z, 1] there, their sum, and back.
    const float3 vs = normalize(float3(alpha * vl.x, alpha * vl.y, vl.z));
    const float phi = 2.0f * kRtPi * u.x, low = bound * vs.z;
    const float z = (1.0f - u.y) * (1.0f + low) - low;
    const float sin_theta = sqrt(saturate(1.0f - z * z));
    const float3 h = float3(sin_theta * cos(phi), sin_theta * sin(phi), z) + vs;
    const float3 m = normalize(float3(alpha * h.x, alpha * h.y, max(h.z, 1e-6f)));
    return reflect(-v, t * m.x + b * m.y + n * m.z);
}
float3 rt_ggx_reflect(float3 n, float3 v, float alpha, float2 u) {
    return rt_ggx_reflect_in(n, v, alpha, 1.0f, u);
}

// The cap's bound (Eto and Tokuyoshi 2023, "Bounded VNDF Sampling for Smith-GGX Reflections", their k): below it every normal
// reflects the view under the horizon, where the surface sends nothing.
float rt_ggx_bound(float nv, float alpha) {
    const float a2 = alpha * alpha, s = 1.0f + sqrt(saturate(1.0f - nv * nv)), s2 = s * s;
    return (1.0f - a2) * s2 / (s2 + a2 * nv * nv);
}

// The share of a drawn direction's light that gets out past the facets beside it: G2 / G1(v) of Smith's height-correlated
// shadowing (Heitz 2014), which the draw above leaves out. 0 under the surface.
float rt_ggx_kept(float3 n, float3 v, float3 l, float alpha) {
    const float nl = dot(n, l), nv = max(dot(n, v), 1e-4f);
    if (nl <= 0.0f) {
        return 0.0f;
    }
    const float a2 = alpha * alpha;
    const float from_eye = sqrt(1.0f + a2 * max(1.0f - nv * nv, 0.0f) / (nv * nv));
    const float from_light = sqrt(1.0f + a2 * max(1.0f - nl * nl, 0.0f) / (nl * nl));
    return (1.0f + from_eye) / (from_eye + from_light);
}

// A way of the lobe by one draw, `u` whole in it, and what the light along it is times (`weight`): the lobe's own D G2 over the
// bounded draw's chance, 0 under the surface, at most 1. Its mean is the lobe's whole, E (pbr_dfg's a + b): over that it is a
// mean of the light by the lobe, which the closure's shares are times (rt_mirror.hlsli mirror_way).
float3 rt_ggx_way_weighed(float3 n, float3 v, float alpha, float2 u, RT_OUT(float) weight) {
    const float nv = clamp(dot(n, v), 1e-4f, 1.0f), a2 = alpha * alpha, bound = rt_ggx_bound(nv, alpha);
    const float3 l = rt_ggx_reflect_in(n, v, alpha, bound, u);
    const float nl = dot(n, l);
    const float from_eye = sqrt(a2 + (1.0f - a2) * nv * nv), from_light = sqrt(a2 + (1.0f - a2) * nl * nl);
    weight = nl > 0.0f ? (bound * nv + from_eye) * nl / (nl * from_eye + nv * from_light) : 0.0f;
    return l;
}

// A way of the lobe, as often as the lobe sends light along it, for a caller that weighs nothing; the closure's shares hold how
// much that is in all. The bounded draw above, kept by its share (rt_ggx_kept), else drawn again, `most` times over, and then the
// mirror's own way. `ng` the geometric normal: a way under that face meets the face itself. `u` is the first draw's. The share
// has to be taken, here or as rt_ggx_way_weighed's weight: with every draw over the horizon kept, a metal of
// roughness 0.7 seen at 60 degrees took 2.7 times the horizon's light; with those under it folded back up, 4.0 times.
float3 rt_ggx_way(float3 n, float3 v, float3 ng, float alpha, uint most, float2 u, RT_INOUT(uint) seed) {
    const float bound = rt_ggx_bound(clamp(dot(n, v), 1e-4f, 1.0f), alpha);
    for (uint draw = 0u; draw < most; ++draw) {
        const float3 l = rt_ggx_reflect_in(n, v, alpha, bound, u);
        if (dot(l, ng) > 0.0f && rt_random(seed) < rt_ggx_kept(n, v, l, alpha)) {
            return l;
        }
        u = rt_random2(seed);
    }
    return reflect(-v, n);
}
// The same with every draw from the seed (its own step: which argument of a call is read first is not ours to choose).
float3 rt_ggx_way_random(float3 n, float3 v, float3 ng, float alpha, uint most, RT_INOUT(uint) seed) {
    const float2 u = rt_random2(seed);
    return rt_ggx_way(n, v, ng, alpha, most, u, seed);
}

#endif  // NEBULA_RT_SAMPLING_HLSLI
