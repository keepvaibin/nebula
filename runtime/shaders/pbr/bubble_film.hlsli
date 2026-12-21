// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A soap film's colours for the drawn bubble of the enhanced look (W4b; BigBubbleDrawer,
// runtime/src/render/materials/big_bubble.hlsl): the same film the traced picture shades (rt_clear.hlsl rt_film_swing and
// rt_film_airy), so a bubble's bands are one thing in both looks. Written once for the shader and for C++
// (galaxy/render/pbr/shader_words.h): the tests run this text.
//
// The film: water's index (kBubbleIor) between two faces of air, kBubbleFilmNm thick on the mean, swirled by
// kBubbleSwirlNm across cells of kBubbleCell units and thinner over the top by kBubbleDrainNm (it drains downward), held
// to kBubbleLeastNm..kBubbleMostNm. What it sends back of each colour is Airy's sum of every reflection between its two
// faces; it absorbs nothing, so what it does not send back it lets through. A face reflects by Fresnel's equations
// for a dielectric (unpolarised: the mean of s and p).
#ifndef BUBBLE_FILM_HLSLI
#define BUBBLE_FILM_HLSLI

static const float kBubbleIor = 1.333f;
static const float kBubbleFilmNm = 470.0f;
static const float kBubbleSwirlNm = 120.0f;
static const float kBubbleDrainNm = 90.0f;
static const float kBubbleLeastNm = 320.0f;
static const float kBubbleMostNm = 620.0f;
static const float kBubbleCell = 70.0f;

// One face's reflectance at the cosine `c` between the eye and the normal, from air into the film.
inline float bubble_face(float c) {
    const float ci = saturate(c);
    const float s2 = (1.0f - ci * ci) / (kBubbleIor * kBubbleIor);
    const float ct = sqrt(max(1.0f - s2, 0.0f));
    const float rs = (ci - kBubbleIor * ct) / max(ci + kBubbleIor * ct, 1e-6f);
    const float rp = (kBubbleIor * ci - ct) / max(kBubbleIor * ci + ct, 1e-6f);
    return 0.5f * (rs * rs + rp * rp);
}

// The film's swirl at a place of the bubble (its own units, over kBubbleCell) and time (seconds): three slow waves in
// three directions, -1 to 1.
inline float bubble_swirl(float3 p, float time) {
    const float a = p.x * 0.83f + p.y * 0.31f - p.z * 0.47f;
    const float b = -p.x * 0.29f + p.y * 0.91f + p.z * 0.38f;
    const float c = p.x * 0.52f - p.y * 0.44f + p.z * 0.73f;
    return 0.5f * sin(a * 2.1f + 0.7f * time) + 0.3f * sin(b * 3.3f - 0.9f * time + 1.7f) + 0.2f * sin(c * 5.2f + 1.3f * time + 4.1f);
}

// Its thickness (nm) from the swirl and the normal's share of up (1 the top, -1 the bottom).
inline float bubble_thickness(float swirl, float up) {
    return clamp(kBubbleFilmNm + kBubbleSwirlNm * 1.6f * swirl - kBubbleDrainNm * up, kBubbleLeastNm, kBubbleMostNm);
}

// The two faces' interference, each colour (red 650, green 550, blue 450 nm): 4 sin^2(delta / 2), delta the phase the
// way through and back (2 n d cos(theta_t)) puts between them, at the cosine `c` in air.
inline float3 bubble_swing(float c, float thickness) {
    const float s2 = saturate(1.0f - c * c) / (kBubbleIor * kBubbleIor);
    const float ct = sqrt(1.0f - s2);
    const float phase = 2.0f * 3.14159265f * 2.0f * kBubbleIor * thickness * ct;
    const float sr = sin(0.5f * phase / 650.0f);
    const float sg = sin(0.5f * phase / 550.0f);
    const float sb = sin(0.5f * phase / 450.0f);
    return float3(4.0f * sr * sr, 4.0f * sg * sg, 4.0f * sb * sb);
}

// Airy's sum: 4 R sin^2 / ((1 - R)^2 + 4 R sin^2) from one face's R and the swing, each colour, 0 to 1.
inline float3 bubble_airy(float face, float3 swing) {
    const float3 k = face * swing;
    const float d = (1.0f - face) * (1.0f - face);
    return float3(k.x / max(d + k.x, 1e-6f), k.y / max(d + k.y, 1e-6f), k.z / max(d + k.z, 1e-6f));
}

// The film's reflectance, each colour, at a place `p` (the bubble's own units), the cosine `c` to the eye, the normal's
// share of up and the time.
inline float3 bubble_film(float3 p, float c, float up, float time) {
    const float3 cell = p / kBubbleCell;
    return bubble_airy(bubble_face(c), bubble_swing(c, bubble_thickness(bubble_swirl(cell, time), up)));
}

// What the drawn bubble lays over the scene, in linear light: rgb the light it sends back (the film's reflectance of
// `light`, the surroundings it mirrors), w its blend share. A blend takes one share for all colours: the film's largest
// reflectance, so no colour lets through more than the film does (it never brightens what lies behind), and the rgb is the
// reflected light over that share.
inline float4 bubble_over(float3 film, float3 light) {
    const float share = max(film.x, max(film.y, film.z));
    const float3 sent = film * light;
    return share > 1e-5f ? float4(sent.x / share, sent.y / share, sent.z / share, share) : float4(0.0f, 0.0f, 0.0f, 0.0f);
}

#endif
