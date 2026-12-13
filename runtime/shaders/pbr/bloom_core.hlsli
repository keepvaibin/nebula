// SPDX-License-Identifier: GPL-3.0-only
// The bloom's arithmetic (karis_bloom.hlsl runs it, and galaxy/render/pbr/bloom.h gives the same text to the tests): a
// halving of thirteen taps, a tent of nine, and the mix. Nothing in it asks whether a pixel is bright enough.
//
// The first halving weighs each block of four by 1 / (1 + its luminance) (Karis 2013), so that one hot pixel does not
// flash from frame to frame. That drops light, and the halo is the poorer by it; so the halving also says what share it
// kept, and the mix takes no more from the scene than the halo gives back. The frame's light stays what it was.
#ifndef NEBULA_PBR_BLOOM_CORE_HLSLI
#define NEBULA_PBR_BLOOM_CORE_HLSLI

#include "surface_closure.hlsli"

static const uint kBloomLevels = 7u;

// What one dispatch of karis_bloom.hlsl is given.
struct BloomStep {
    float2 from_texel;   // one over the size read
    uint2 to_size;       // the size written
    uint first;          // down: 1 for the first halving
    float share;         // up: how much of the wider level; mix: how much bloom (0.04, times the game's own volume)
    float radius;        // up and mix: the tent's reach in texels of the level read
    float spare;
};

// Thirteen taps about a pixel of the level written, two texels of the level read apart:
//   a . b . c
//   . j . k .
//   d . e . f
//   . l . m .
//   g . h . i
struct BloomTaps {
    float3 a, b, c, d, e, f, g, h, i, j, k, l, m;
};
struct BloomHalf {
    float3 light;
    float kept;  // of the light read, the share the weights left
};

inline float bloom_weight(float3 c) {
    return 1.0f / (1.0f + pbr_luminance(c));
}

// Five blocks of four that overlap: the middle one half of the sum, each corner an eighth.
inline BloomHalf bloom_halve(BloomTaps t, bool first) {
    const float3 middle = (t.j + t.k + t.l + t.m) * 0.25f;
    const float3 nw = (t.a + t.b + t.d + t.e) * 0.25f;
    const float3 ne = (t.b + t.c + t.e + t.f) * 0.25f;
    const float3 sw = (t.d + t.e + t.g + t.h) * 0.25f;
    const float3 se = (t.e + t.f + t.h + t.i) * 0.25f;
    const float3 plain = middle * 0.5f + (nw + ne + sw + se) * 0.125f;
    BloomHalf o;
    o.light = plain;
    o.kept = 1.0f;
    if (first) {
        const float wm = 0.5f * bloom_weight(middle);
        const float w0 = 0.125f * bloom_weight(nw);
        const float w1 = 0.125f * bloom_weight(ne);
        const float w2 = 0.125f * bloom_weight(sw);
        const float w3 = 0.125f * bloom_weight(se);
        o.light = (middle * wm + nw * w0 + ne * w1 + sw * w2 + se * w3) / (wm + w0 + w1 + w2 + w3);
        const float whole = pbr_luminance(plain);
        o.kept = whole > 0.0f ? saturate(pbr_luminance(o.light) / whole) : 1.0f;
    }
    return o;
}

// The wider level about a pixel, 3 x 3: its middle, the sum of its four sides and the sum of its four corners.
inline float3 bloom_tent(float3 middle, float3 sides, float3 corners) {
    return (middle * 4.0f + sides * 2.0f + corners) / 16.0f;
}

// A level with the wider ones in it.
inline float3 bloom_join(float3 own, float3 wider, float share) {
    return lerp(own, wider, share);
}

// The picture with its halo: `share` of what the halo kept moves from where it was to round about it.
inline float3 bloom_mix(float3 scene, float3 halo, float kept, float share) {
    return scene * (1.0f - share * kept) + halo * share;
}

#endif
