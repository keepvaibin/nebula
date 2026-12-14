// SPDX-License-Identifier: GPL-3.0-only
// How much of its surroundings a place sees, and which way they lie: the ground-truth ambient occlusion of Jimenez et al.
// 2016 with its bent normal, one text for bent_gtao.hlsl, enhanced_shade.hlsl and C++ (galaxy/render/pbr/enhanced_pbr.h).
// It takes light from the sky, the baked light and the mirrors, never from the sun or a lamp, which have their shadows.
//
// `Field` is the picture's depths: `float3 place(float2 pixel, float level)`, the eye's place there.
//
// What is seen is the sum over the slices of the light that comes over both horizons, over the same sum with nothing in the
// way: an open floor is 1 at every tilt and no number of slices gives more.
#ifndef NEBULA_PBR_GTAO_CORE_HLSLI
#define NEBULA_PBR_GTAO_CORE_HLSLI

#include "surface_closure.hlsli"

static const float kPbrAoNearest = 1.3f;   // pixels: the first read stands off the place's own
static const float kPbrAoFades = 0.6f;     // of the reach: from here on what is in the way counts for less
static const float kPbrAoHeld = 0.9f;      // how much of the frame before is kept

struct PbrOcclusion {
    float seen;     // 0 to 1
    float3 bent;    // the mean way of what is seen, unit
};

// One half of a slice: the light over a horizon `h` beside a normal at `n`, both from the look, radians.
inline float pbr_ao_arc(float h, float n, float cos_n, float sin_n) {
    return 0.25f * (cos_n + 2.0f * h * sin_n - cos(2.0f * h - n));
}

// `pixel` the place's, `at` its place and `n` its face, `reach` in units, `widest` in pixels, `unit_` the pixels a unit
// covers at a distance of one, `turn` and `start` 0 to 1.
template <typename Field>
inline PbrOcclusion pbr_occlusion(Field field, float2 pixel, float3 at, float3 n, float reach, float widest, float unit_, float turn, float start,
                                  uint slices, uint steps) {
    PbrOcclusion o;
    o.seen = 1.0f;
    o.bent = n;
    const float3 look = normalize(at * -1.0f);
    const float radius = min(reach * unit_ / max(-at.z, 1e-3f), widest);
    if (radius > kPbrAoNearest) {
        const float half_pi = 0.5f * kPbrPi;
        float got = 0.0f;
        float free_ = 0.0f;
        float3 bent = float3(0.0f, 0.0f, 0.0f);
        for (uint s = 0u; s < slices; ++s) {
            const float phi = (float(s) + turn) * kPbrPi / float(slices);
            const float cx = cos(phi);
            const float sx = sin(phi);
            const float3 way = float3(cx, -sx, 0.0f);   // the picture runs down, the eye's space up
            const float3 side = normalize(way - look * dot(way, look));
            const float3 axis = normalize(cross(side, look));
            const float3 flat_ = n - axis * dot(n, axis);
            const float size = sqrt(dot(flat_, flat_));
            if (size > 1e-4f) {
                const float cos_n = clamp(dot(flat_, look) / size, -1.0f, 1.0f);
                const float tilt = (dot(side, flat_) >= 0.0f ? 1.0f : -1.0f) * acos(cos_n);
                const float sin_n = sin(tilt);
                // The horizons of the face itself.
                const float low0 = cos(tilt + half_pi);
                const float low1 = cos(tilt - half_pi);
                float h0 = low0;
                float h1 = low1;
                for (uint k = 0u; k < steps; ++k) {
                    const float part = (float(k) + start) / float(steps);
                    const float off = kPbrAoNearest + part * part * (radius - kPbrAoNearest);
                    const float level = clamp(log2(off) - 3.0f, 0.0f, 5.0f);
                    const float3 d0 = field.place(float2(pixel.x + cx * off, pixel.y + sx * off), level) - at;
                    const float3 d1 = field.place(float2(pixel.x - cx * off, pixel.y - sx * off), level) - at;
                    const float l0 = max(sqrt(dot(d0, d0)), 1e-6f);
                    const float l1 = max(sqrt(dot(d1, d1)), 1e-6f);
                    const float w0 = saturate((reach - l0) / (reach * (1.0f - kPbrAoFades)));
                    const float w1 = saturate((reach - l1) / (reach * (1.0f - kPbrAoFades)));
                    h0 = max(h0, lerp(low0, dot(d0, look) / l0, w0));
                    h1 = max(h1, lerp(low1, dot(d1, look) / l1, w1));
                }
                const float a1 = acos(clamp(h0, -1.0f, 1.0f));
                const float a0 = -acos(clamp(h1, -1.0f, 1.0f));
                got += size * max(pbr_ao_arc(a0, tilt, cos_n, sin_n) + pbr_ao_arc(a1, tilt, cos_n, sin_n), 0.0f);
                free_ += size * (cos_n + tilt * sin_n);
                const float along = (6.0f * sin(a0 - tilt) - sin(3.0f * a0 - tilt) + 6.0f * sin(a1 - tilt) - sin(3.0f * a1 - tilt) + 16.0f * sin_n -
                                     3.0f * (sin(a0 + tilt) + sin(a1 + tilt))) /
                                    12.0f;
                const float out_ = (8.0f * cos_n - cos(3.0f * a0 - tilt) - cos(3.0f * a1 - tilt) - 3.0f * (cos(a0 + tilt) + cos(a1 + tilt))) / 12.0f;
                bent = bent + (side * along + look * out_) * size;
            }
        }
        o.seen = free_ > 1e-5f ? saturate(got / free_) : 1.0f;
        const float3 mean = bent + n * 1e-3f;
        const float length_ = sqrt(dot(mean, mean));
        o.bent = length_ > 1e-5f ? mean / length_ : n;
    }
    return o;
}

// What is seen when the light thrown on between near faces of one colour is counted too (Jimenez et al. 2016): a bright
// corner is lighter than a dark one, and nothing is lighter than the open.
inline float3 pbr_many_bounces(float seen, float3 albedo) {
    const float3 one = float3(1.0f, 1.0f, 1.0f);
    const float3 a = albedo * 2.0404f - one * 0.3324f;
    const float3 b = albedo * -4.7951f + one * 0.6417f;
    const float3 c = albedo * 2.7552f + one * 0.6903f;
    const float3 many = ((a * seen + b) * seen + c) * seen;
    return min(max(many, one * seen), one);
}

// How much of a mirror's lobe about `r` goes through the opening a place has, a cone about its bent normal as wide as what
// is seen, over how much goes through the open half-sphere about `n`: 1 in the open at every look and roughness.
inline float pbr_lobe_open(float seen, float3 bent, float3 n, float3 r, float rough) {
    const float open_ = acos(sqrt(saturate(1.0f - seen)));
    const float lobe = max(rough, 0.1f) * 0.25f * kPbrPi;
    const float off = acos(clamp(dot(bent, r), -1.0f, 1.0f));
    const float whole = acos(clamp(dot(n, r), -1.0f, 1.0f));
    const float x = saturate((open_ + lobe - off) / (2.0f * lobe));
    const float y = saturate((0.5f * kPbrPi + lobe - whole) / (2.0f * lobe));
    const float through = x * x * (3.0f - 2.0f * x);
    const float most = y * y * (3.0f - 2.0f * y);
    return saturate(through / max(most, 1e-3f));
}

// A frame's occlusion with the one before's: that one held between the least and the most about the place now, so that
// what moved leaves no trail. `held` 0 to 1: how far the two are of one place; 0 after a cut.
inline float pbr_occlusion_kept(float now, float least, float most, float before, float held) {
    return saturate(lerp(now, clamp(before, least, most), kPbrAoHeld * saturate(held)));
}

#endif
