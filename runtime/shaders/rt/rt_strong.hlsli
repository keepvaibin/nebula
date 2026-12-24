// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The light of many lamps by the shadow rays of the strongest two, with no chance in it (rt_shade.hlsli: a hit seen in glass or a mirror
// of the clear layer, which has no filter after it that a grain could go under).
//
// What the lamps lay without their shadows is worked out whole, each of them; what their shadows leave of it is found by rays: the ratio
// estimator of Heitz, Hill and McGuire, "Combining Analytic Direct Illumination and Stochastic Shadows" (I3D 2018,
// https://doi.org/10.1145/3190834.3190852). Theirs draws its rays at random and filters the ratio; ours asks the two strongest at the point,
// so the same point has the same answer in every picture. A lamp counts for its own ray by how far it stands over the strongest one that has
// none (rt_strong_share): where two lamps change places in that order both count for nothing by their own, and no line is drawn there.
//
// A point with one or two lamps has exactly their light. With more, the rest take the ratio of the asked: 0 to all of what they lay.
// C++ compiles this file too (rt_reuse_tests.cpp).
#ifndef NEBULA_RT_STRONG_HLSLI
#define NEBULA_RT_STRONG_HLSLI

#ifndef RT_INOUT
#define RT_INOUT(type) inout type
#endif

static const uint kStrongRays = 2u;
static const float kStrongLeast = 1.0f / 256.0f;  // a lamp's least share: some answer where all of them are as strong

struct RtStrong {
    uint first, second;                   // the strongest two, by the number they were seen under
    float first_lum, second_lum, third_lum;  // what they and the next one lay (0: there is none)
    float3 all;                           // what every one lays, no shadow taken
    float3 asked, found;                  // of it, by their shares, the light of the asked, and what their rays left of it
    float asked_lum, found_lum;
};
RtStrong rt_strong_none() {
    RtStrong s;
    s.first = 0u;
    s.second = 0u;
    s.first_lum = 0.0f;
    s.second_lum = 0.0f;
    s.third_lum = 0.0f;
    s.all = float3(0.0f, 0.0f, 0.0f);
    s.asked = s.all;
    s.found = s.all;
    s.asked_lum = 0.0f;
    s.found_lum = 0.0f;
    return s;
}
// Lamp `k` lays `light` there (`lum` its luminance).
void rt_strong_see(RT_INOUT(RtStrong) s, uint k, float3 light, float lum) {
    if (!(lum > 0.0f)) {
        return;
    }
    s.all += light;
    if (lum > s.first_lum) {
        s.third_lum = s.second_lum;
        s.second_lum = s.first_lum;
        s.second = s.first;
        s.first_lum = lum;
        s.first = k;
    } else if (lum > s.second_lum) {
        s.third_lum = s.second_lum;
        s.second_lum = lum;
        s.second = k;
    } else {
        s.third_lum = max(s.third_lum, lum);
    }
}
// Every lamp seen: the one that ray `turn` (under kStrongRays) goes to; false: there is none.
bool rt_strong_asks(RtStrong s, uint turn, RT_INOUT(uint) k) {
    k = turn == 0u ? s.first : s.second;
    return (turn == 0u ? s.first_lum : s.second_lum) > 0.0f;
}
// The answer of an asked lamp's ray: `light` as it was seen, `through` what the ray let through.
void rt_strong_took(RT_INOUT(RtStrong) s, float3 light, float lum, float3 through, float lum_through) {
    const float share = max(1.0f - s.third_lum / max(lum, 1e-30f), kStrongLeast);
    s.asked += light * share;
    s.found += light * through * share;
    s.asked_lum += lum * share;
    s.found_lum += lum_through * share;
}
// All of them, as their shadows leave them (none asked: as if none had any).
float3 rt_strong_light(RtStrong s) {
    const float ratio = s.asked_lum > 0.0f ? s.found_lum / s.asked_lum : 1.0f;
    return s.found + max(s.all - s.asked, float3(0.0f, 0.0f, 0.0f)) * ratio;
}

#endif
