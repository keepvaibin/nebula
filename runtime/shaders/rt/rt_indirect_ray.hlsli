// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The bounce ray of a pixel: which pixels have one this frame, where it starts and which way it goes, a new way or the way to the pixel's own kept
// sample. The pass that casts it (rt_indirect_trace.hlsl) and the one that shades what it met (rt_indirect.hlsl) both make it here, from the same
// numbers, so it is one ray; Low's (rt_indirect_sky.hlsl) is the new way alone.
// Pass constants, these passes': g_pass.z bit 0 the frame before's reservoirs count, bit 3 half the pixels (the checkerboard: a thread a pair of pixels
// side by side), bit 5 a quarter (a thread four in a row); g_pass_value[0..2] this frame's eye space from the frame before's (3x4 rows).
// Included after rt_shade.hlsli.
#ifndef NEBULA_RT_INDIRECT_RAY_HLSLI
#define NEBULA_RT_INDIRECT_RAY_HLSLI

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_motion : register(t11);
Texture2D<float4> g_material : register(t12);
Texture2D<uint4> g_reservoirs_before : register(t13);
Texture2D<float4> g_weights_before : register(t14);
Texture2D<float4> g_guide_before : register(t16);

static const float kMostM = 20.0f, kMostQuarterM = 14.0f;  // what the frame before's reservoir counts as at most, at 60 pictures a second

bool gi_sees(float3 at, float3 n, float3 sample_at);
#include "rt_indirect_reuse.hlsli"
#include "rt_history.hlsli"  // rt_shuffled, rt_lasts
#include "rt_rr_motion.hlsli"  // rr_jitter_step
#include "rt_same_surface.hlsli"
#include "rt_hit_record.hlsli"

// One pixel in so many of a row has a ray in a frame (gi_pixel).
uint gi_every() {
    return (g_pass.z & 32u) != 0u ? 4u : (g_pass.z & 8u) != 0u ? 2u : 1u;
}
// The checkerboard: a thread a pair (at a quarter: four) of pixels side by side, one of them traced, on a grid half the width (the walk's dispatch), so every wave
// traces whole; a thread a pixel left half of each wave's lanes waiting on the others' rays. Else a thread a pixel. `k` 0: the pixel that has its ray; 1 and
// on, below gi_every(): the ones left out this frame.
int2 gi_pixel(uint2 thread, uint k) {
    const uint every = gi_every();
    if (every == 4u) {
        static const uint kTurns[4] = {0u, 2u, 1u, 3u};
        return int2(thread.x * 4u + ((kTurns[g_more.y & 3u] + 2u * thread.y + k) & 3u), thread.y);
    }
    // Of a pair the one whose (x ^ y ^ frame) & 1 is 0.
    return every == 2u ? int2(thread.x * 2u + ((thread.y ^ g_more.y ^ k) & 1u), thread.y) : int2(thread);
}

float gi_most() {
    return rt_lasts((g_pass.z & 32u) != 0u ? kMostQuarterM : kMostM, rt_history_scale());
}

GiReservoir gi_load(int2 at, float3x4 now_from_before) {
    const uint4 bits = g_reservoirs_before.Load(int3(at, 0));
    const float4 weights = g_weights_before.Load(int3(at, 0));
    GiReservoir r;
    r.at = mul(now_from_before, float4(asfloat(bits.xyz), 1.0f));
    r.n = normalize(mul((float3x3)now_from_before, rt_unoct(float2(bits.w & 4095u, bits.w >> 12u & 4095u) / 4095.0f * 2.0f - 1.0f)));
    r.m = min(float(bits.w >> 24u), gi_most());
    r.light = weights.rgb;
    r.w = weights.a;
    if (!rt_is_finite(r.at) || !rt_is_finite(r.light) || !rt_is_finite(r.w)) {
        r.m = 0.0f;
    }
    return r;
}

// Where a pixel's receiver stands, as the reservoirs count it: by the guide's distance (a half float), in the frame that draws a sample and in the
// one that reads it alike. Weighed from the depth's own place and read from the guide's, a quarter of a unit off, a sample a unit away was
// given a little too much in every frame; that fed itself, and a beach's creases filled with a light sixty thousand times too strong.
float3 gi_stands(int2 pixel, float away) {
    return rt_eye_ray(g_ray, float2(pixel) + 0.5f) * away;
}
// Where the receiver that drew the frame before's reservoir at `at` stood, moved into this frame.
float3 gi_drawn_from(int2 at, float away, float3x4 now_from_before) {
    return mul(now_from_before, float4(rt_eye_ray(g_ray_before, float2(at) + 0.5f) * away, 1.0f));
}

// How far a body that moves by itself went this frame at a pixel (gi_along's); nothing where only the eye moves.
float3 gi_goes(int2 pixel, float away, float4 motion, float3x4 now_from_before) {
    return rt_surface_moves(pixel, away, motion)
               ? gi_stands(pixel, away) - mul(now_from_before, float4(rt_eye_ray(g_ray_before, float2(pixel) + 0.5f + motion.xy) * motion.z, 1.0f))
               : float3(0.0f, 0.0f, 0.0f);
}

// The pixel of the frame before whose reservoir is the pixel's own, `at` where its point stood, and that one's guide.
int2 gi_own_from(int2 at, int2 size, float4 motion, out float4 was) {
    was = g_guide_before.Load(int3(at, 0));
    // Raw signals: rt_shuffled. Not where the point is still (it has moved by less than a quarter of a pixel in the picture, the upscaler's jitter aside):
    // there the exchange is all that changes, and the other denoiser shows it as a shimmer.
    const bool still = all(abs(motion.xy - rr_jitter_step(g_ray, g_ray_before)) < 0.25f);
    [branch] if ((g_more.z & 2048u) != 0u && !still) {
        const int2 beside = clamp(rt_shuffled(at, rt_hash(g_more.y)), int2(0, 0), size - 1);
        const float4 other = g_guide_before.Load(int3(beside, 0));
        if (other.a != 0.0f && other.g == was.g && other.b == was.b &&
            rt_same_piece(dot(rt_unpack_normal(other.a), rt_unpack_normal(was.a)), was.r, other.r)) {
            at = beside;
            was = other;
        }
    }
    return at;
}
// The frame before's reservoir at `at`, whose guide is `was`, and the receiver that drew it, moved into this frame, facing as this one does: the pixel's own
// surface where the point stood (`own`), else in the receiver's plane. (Its own was drawn from a pixel's middle up to half a pixel off: it is moved
// as a neighbour's is.) False: another surface's.
bool gi_other(int2 at, float4 was, bool own, float4 guide, float4 motion, float3 x, float3 n, float away, float3 goes, float3x4 now_from_before, out GiOther o) {
    o.own = own;
    o.sure = false;
    o.at = gi_drawn_from(at, was.r, now_from_before);
    o.n = normalize(mul((float3x3)now_from_before, rt_unpack_normal(was.a)));
    o.r = gi_load(at, now_from_before);
    const bool same = own ? was.g == guide.g && was.b == guide.b && abs(was.r - motion.z) < 0.05f * motion.z + 2.0f
                          : abs(dot(n, o.at - x)) <= 0.05f * away + 2.0f;
    // (A neighbour goes along only as a part of the same moving thing: the floor beside a walking body stands.)
    const float3 along = own || (was.g == guide.g && was.b == guide.b) ? goes * gi_along(o.r.at, o.at) : float3(0.0f, 0.0f, 0.0f);
    o.r.at += along;
    o.at += along;
    return was.a != 0.0f && same && dot(n, o.n) >= 0.906f && o.r.m > 0.0f;
}

struct GiRay {
    bool lit;            // the pixel's surface takes light: else it has no ray
    float4 guide, motion;
    RtSurface s;
    float3 n, x;         // the receiver, as its reservoirs count it (gi_stands)
    float3x4 now_from_before;
    float2 stood;        // where its point stood in the frame before's picture
    bool stands;         // that is in the picture, and its reservoir there may be read
    bool again;          // the ray goes to the pixel's own kept sample in place of a new way
    float3 from, dir;
};
// The frames that gave a pixel a ray, counted: the blue noise's slice. On the checkerboard (g_pass.z bit 3) a pixel is traced on frames of one parity:
// by the frame's own number it read every second slice alone.
uint gi_slice() {
    return g_more.y >> (gi_every() >> 1u);
}
// `reuses`: the frame before's reservoirs are there, and this frame's rays may go to the samples they keep.
GiRay gi_ray(int2 pixel, int2 size, bool reuses) {
    const int3 here = int3(pixel, 0);
    GiRay r = (GiRay)0;
    r.guide = g_guide.Load(here);
    // The sky, or a surface that shows itself, takes no light.
    r.lit = r.guide.a != 0.0f && (uint(g_material.Load(here).b * 255.0f + 0.5f) & kSurfaceEmissive) == 0u;
    if (!r.lit) {
        return r;
    }
    r.motion = g_motion.Load(here);
    r.s = rt_surface(pixel, r.guide, g_normals.Load(here), r.motion.w);
    r.n = r.s.smooth_;
    r.x = gi_stands(pixel, r.guide.r);
    // The ray's direction from the frame's blue noise (rt_sample.hlsli: even over the pixels one frame's rays leave from, at a half and a quarter of them
    // too), as the neighbour's place is; the reservoirs' picks from the hash.
    r.dir = rt_cosine(r.n, rt_sample(uint2(pixel), gi_slice(), kSampleIndirect));
    // The frame before's reservoirs: the pixel's own where its point stood in that picture (`stands`), and near it. In its turn the ray goes to its own
    // kept sample in place of a new way (`again`), and no neighbour is asked.
    r.now_from_before = float3x4(g_pass_value[0], g_pass_value[1], g_pass_value[2]);
    r.stood = float2(pixel) + 0.5f + r.motion.xy;
    r.stands = reuses && r.motion.z > 0.0f && all(r.stood >= 0.0f) && all(r.stood < float2(size));
    r.again = false;
    [branch] if (r.stands && gi_looks_again(gi_slice())) {
        float4 was;
        const int2 at = gi_own_from(int2(floor(r.stood)), size, r.motion, was);
        GiOther o;
        r.again = gi_other(at, was, true, r.guide, r.motion, r.x, r.n, r.s.away, gi_goes(pixel, r.guide.r, r.motion, r.now_from_before), r.now_from_before, o) && gi_may_look(o, r.x, r.n);
        r.dir = r.again ? normalize(o.r.at - r.x) : r.dir;
    }
    r.from = rt_ray_origin(r.s, r.dir);
    return r;
}
#endif
