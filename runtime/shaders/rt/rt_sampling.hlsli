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
// "Sampling Visible GGX Normals with Spherical Caps" (the visible hemisphere as the half vectors of the view and a point of a
// spherical cap): the same distribution with no basis about the view, about `n`, for the view `v` (toward the eye),
// alpha = roughness squared; the direction it reflects v to. A view under the shading horizon is taken at its horizon.
// `bound`: how much of the cap under the horizon is kept, 1 the whole (rt_ggx_bound: what can still reflect over it).
// `round_`: the point's way round the normal, a unit vector in rt_basis's frame; `down`: how far down the cap it lies, 0 its top, 1 its rim.
float3 rt_ggx_from_cap(float3 n, float3 v, float alpha, float bound, float2 round_, float down) {
    float3 t, b;
    rt_basis(n, t, b);
    const float3 vl = float3(dot(v, t), dot(v, b), max(dot(v, n), 1e-4f));
    // Into the hemisphere's configuration (alpha 1), a point of the cap z in (-bound v.z, 1] there, their sum, and back.
    const float3 vs = normalize(float3(alpha * vl.x, alpha * vl.y, vl.z));
    const float low = bound * vs.z;
    const float z = (1.0f - down) * (1.0f + low) - low;
    const float sin_theta = sqrt(saturate(1.0f - z * z));
    const float3 h = float3(sin_theta * round_.x, sin_theta * round_.y, z) + vs;
    const float3 m = normalize(float3(alpha * h.x, alpha * h.y, max(h.z, 1e-6f)));
    return reflect(-v, t * m.x + b * m.y + n * m.z);
}
float3 rt_ggx_reflect_in(float3 n, float3 v, float alpha, float bound, float2 u) {
    const float phi = 2.0f * kRtPi * u.x;
    return rt_ggx_from_cap(n, v, alpha, bound, float2(cos(phi), sin(phi)), u.y);
}
// The cap's bound (Eto and Tokuyoshi 2023, "Bounded VNDF Sampling for Smith-GGX Reflections", their k): below it every normal
// reflects the view under the horizon, where the surface sends nothing.
float rt_ggx_bound(float nv, float alpha) {
    const float a2 = alpha * alpha, s = 1.0f + sqrt(saturate(1.0f - nv * nv)), s2 = s * s;
    return (1.0f - a2) * s2 / (s2 + a2 * nv * nv);
}

// The share of a drawn direction's light that gets out past the facets beside it: G2 / G1(v) of Smith's height-correlated
// shadowing (Heitz 2014), which the draw above leaves out. 0 under the surface. `nl`, `nv`: over the horizon, the way and the view; a2 = alpha squared.
float rt_ggx_kept_at(float nl, float nv, float a2) {
    const float up = saturate(nl), from_eye = sqrt(1.0f + a2 * max(1.0f - nv * nv, 0.0f) / (nv * nv));
    return (1.0f + from_eye) * up / (from_eye * up + sqrt(up * up + a2 * (1.0f - up * up)));
}
float rt_ggx_kept(float3 n, float3 v, float3 l, float alpha) {
    return rt_ggx_kept_at(dot(n, l), max(dot(n, v), 1e-4f), alpha * alpha);
}

// ---- One draw of the whole lobe: as often each way as the lobe sends light along it, for a caller that weighs nothing (the closure's shares hold how much
// that is in all). The cap's points come out by the visible normals alone; the facets that hide a way's light have to count too: with every draw over the
// horizon kept, a metal of roughness 0.7 seen at 60 degrees took 2.7 times the horizon's light. Drawn again where they hide it, up to a third of a rough
// metal's rays went by white numbers, and some by the mirror's own way; weighed by them, a rough metal under an even sky has a noise of up to 44 %.
// So the two numbers go through the inverse of the lobe's own share over the cap (inversion, Pharr, Jakob and Humphreys, "Physically Based Rendering",
// 2D distributions): first the way round, then how far down, each linear between six places. No draw is lost, none is white, and numbers that are even
// over the picture stay so. Against the lobe itself (rt_reference_tests.cpp) the light of the horizon, of what stands high
// and of a lamp in the mirror's way is within 0.6 % of the whole, at any roughness and slant.
static const uint kLobePlaces = 6u;
static const float kLobePlace[6] = {0.0f, 0.58f, 0.797f, 0.933f, 0.99f, 1.0f};  // of the half turn from the view's side, and down the cap: near where the lobe ends
static const float kLobePlaceCos[6] = {1.0f, -0.2486899f, -0.8034414f, -0.9779293f, -0.9995066f, -1.0f};

// Where the share u of a density lies that is linear between its values at the places.
float rt_lobe_inverse(float at[6], float u) {
    float all_ = 0.0f;
    uint i;
    for (i = 1u; i < kLobePlaces; ++i) {
        all_ += 0.5f * (at[i - 1u] + at[i]) * (kLobePlace[i] - kLobePlace[i - 1u]);
    }
    float left = u * all_, found = 1.0f;
    bool done = false;
    for (i = 1u; i < kLobePlaces; ++i) {
        const float wide = kLobePlace[i] - kLobePlace[i - 1u], part = 0.5f * (at[i - 1u] + at[i]) * wide;
        if (!done && left <= part) {
            const float share = left / wide;
            found = kLobePlace[i - 1u] + wide * min(2.0f * share / max(at[i - 1u] + sqrt(max(at[i - 1u] * at[i - 1u] + 2.0f * (at[i] - at[i - 1u]) * share, 0.0f)), 1e-6f), 1.0f);
            done = true;
        }
        left -= part;
    }
    return found;
}

// rt_ggx_kept of the cap's points for one view: how far down, and the cosine of the way round from the view's side.
struct RtLobeCap {
    float a2, nv;
    float across, up, size;  // the view in the hemisphere's configuration, and its length before
    float low;
};
float rt_lobe_kept(RtLobeCap c, float down, float round_) {
    const float z = (1.0f - down) * (1.0f + c.low) - c.low;
    const float both = 2.0f * (1.0f + sqrt(saturate(1.0f - z * z)) * round_ * c.across + z * c.up), h = z + c.up;  // the half vector's square, and its height
    return rt_ggx_kept_at(c.size * both * h / max(c.a2 * both + (1.0f - c.a2) * h * h, 1e-12f) - c.nv, c.nv, c.a2);
}

// The way itself, before it is held over the surface: under two in a thousand end below it.
float3 rt_ggx_drawn(float3 n, float3 v, float alpha, float2 u) {
    RtLobeCap c;
    c.a2 = alpha * alpha;
    c.nv = clamp(dot(n, v), 1e-4f, 1.0f);
    c.across = alpha * sqrt(1.0f - c.nv * c.nv);
    c.size = sqrt(c.across * c.across + c.nv * c.nv);
    c.across /= c.size;
    c.up = c.nv / c.size;
    const float bound = rt_ggx_bound(c.nv, alpha);
    c.low = bound * c.up;
    // At the cap's top the way round is nothing, and at its rim no way lies over the horizon.
    float at[6], down[6];
    down[0] = rt_lobe_kept(c, 0.0f, 1.0f);
    down[5] = 0.0f;
    for (uint side = 0u; side < kLobePlaces; ++side) {
        at[side] = 0.5f * down[0] * kLobePlace[1];
        for (uint i = 1u; i + 1u < kLobePlaces; ++i) {
            at[side] += 0.5f * rt_lobe_kept(c, kLobePlace[i], kLobePlaceCos[side]) * (kLobePlace[i + 1u] - kLobePlace[i - 1u]);
        }
    }
    const float turn = kRtPi * rt_lobe_inverse(at, abs(1.0f - 2.0f * u.x)), turn_cos = cos(turn), turn_sin = u.x < 0.5f ? sin(turn) : -sin(turn);
    for (uint k = 1u; k + 1u < kLobePlaces; ++k) {
        down[k] = rt_lobe_kept(c, kLobePlace[k], turn_cos);
    }
    float3 t, b;
    rt_basis(n, t, b);
    float2 view = float2(dot(v, t), dot(v, b));
    const float flat_ = dot(view, view);
    view = flat_ > 1e-10f ? view * (1.0f / sqrt(flat_)) : float2(1.0f, 0.0f);
    return rt_ggx_from_cap(n, v, alpha, bound, float2(view.x * turn_cos - view.y * turn_sin, view.y * turn_cos + view.x * turn_sin), rt_lobe_inverse(down, u.y));
}

// Over a face: what lies under it goes as far over it, the nearest there is.
float3 rt_held_over(float3 l, float3 n) {
    return l - n * (2.0f * min(dot(l, n), 0.0f));
}

// A way of the lobe by two numbers. `ng`: the geometric normal; a way under that face would meet the face itself.
float3 rt_ggx_way(float3 n, float3 v, float3 ng, float alpha, float2 u) {
    return rt_held_over(rt_held_over(rt_ggx_drawn(n, v, alpha, u), n), ng);
}
// (The count of draws and the seed are no longer asked for: the form a caller has until it leaves them out.)
float3 rt_ggx_way(float3 n, float3 v, float3 ng, float alpha, uint, float2 u, RT_INOUT(uint)) {
    return rt_ggx_way(n, v, ng, alpha, u);
}
// The same lobe exactly, for the reference, whose numbers are white in any case: the cap's draw, kept by its share, else drawn again, `most` times
// over, and then the way above. Every draw from the seed.
float3 rt_ggx_way_random(float3 n, float3 v, float3 ng, float alpha, uint most, RT_INOUT(uint) seed) {
    const float bound = rt_ggx_bound(clamp(dot(n, v), 1e-4f, 1.0f), alpha);
    for (uint draw = 0u; draw < most; ++draw) {
        const float3 l = rt_ggx_reflect_in(n, v, alpha, bound, rt_random2(seed));
        if (dot(l, ng) > 0.0f && rt_random(seed) < rt_ggx_kept(n, v, l, alpha)) {
            return l;
        }
    }
    return rt_ggx_way(n, v, ng, alpha, rt_random2(seed));
}

#endif  // NEBULA_RT_SAMPLING_HLSLI
