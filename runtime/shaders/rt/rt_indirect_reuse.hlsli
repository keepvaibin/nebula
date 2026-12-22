// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// How the bounce light's reservoirs are shared (rt_indirect.hlsl, ReSTIR GI: Ouyang et al. 2021). A pixel's new ray is the
// canonical sample; the frame before's reservoir of its own surface and some neighbours' are each paired with it, and a sample
// is shared between the two by what each could have drawn of it: its count of samples times its target there, in the same
// measure (generalised balance heuristic, Lin et al. 2022; pairwise, Bitterli 2022), 1/k a pair. A target holds whether the
// sample is SEEN from that place: rays ask. Weighed by the counts alone (1/M) a neighbour round a corner brought the lit
// side's light and the pixel's own share of that light was cut as if the neighbour had looked for it and found none: the shaded
// side of a corner stood 2 to 11 times too bright, the lit side at 0.6 to 0.9 of its light.
// C++ compiles this file too (rt_reuse_tests.cpp): the shared estimate in a room with a wall against the mean of plain rays.
// Asks its includer for gi_sees(at, normal, sample): whether a sample is in sight of a surface.
#ifndef NEBULA_RT_INDIRECT_REUSE_HLSLI
#define NEBULA_RT_INDIRECT_REUSE_HLSLI

#include "rt_sampling.hlsli"

// A sample is moved between two receivers only where the solid angle it covers changes by no more than three times either way. Past that it is
// not shared at all, by the one rule for either of them (gi_jacobian): a change cut to the bound would bring light that is not there.
static const float kMostJacobian = 3.0f;
static const uint kGiOthers = 3u;  // the pixel's own reservoir of the frame before and two neighbours

struct GiReservoir {
    float3 at;     // the sample's place (eye space of this frame)
    float3 n;      // its normal, toward where it was seen from
    float3 light;  // the radiance it sends toward the receiver
    float m;       // how many samples it stands for
    float w;       // its unbiased contribution weight
};
// One that joins: its sample, and the surface that drew it.
struct GiOther {
    GiReservoir r;
    float3 at, n;
    bool own;  // the pixel's own surface a frame ago: what one sees of a sample the other sees
};

// The target at a receiver: the sample's light by the receiver's facing to it.
float gi_target(float3 light, float3 sample_at, float3 x, float3 n) {
    const float3 to = sample_at - x;
    const float far2 = dot(to, to);
    return far2 > 1e-6f ? rt_lum(light) * max(dot(n, to) / sqrt(far2), 0.0f) : 0.0f;
}

// The sample seen from receiver `x` rather than from `q`: the Jacobian of the solid angle it covers, (|cos at the sample
// toward x| / |toward q|) * (distance to q / distance to x)^2 (the reconnection shift's; ReSTIR course notes 2023 eq.
// 6.15). Below 0 where it cannot be moved: degenerate, or outside 1 / kMostJacobian to kMostJacobian. The one rule for a sample either of them drew, so
// what the neighbour may not bring the pixel's own ray answers for whole.
float gi_jacobian(float3 sample_at, float3 sample_n, float3 x, float3 q) {
    const float3 to_r = x - sample_at, to_q = q - sample_at;
    const float far_r = dot(to_r, to_r), far_q = dot(to_q, to_q);
    if (!(far_r > 1e-6f) || !(far_q > 1e-6f)) {
        return -1.0f;
    }
    const float cos_r = abs(dot(sample_n, to_r)) / sqrt(far_r);
    const float cos_q = abs(dot(sample_n, to_q)) / sqrt(far_q);
    if (!(cos_q > 1e-4f) || !(cos_r > 1e-4f)) {
        return -1.0f;
    }
    const float jacobian = cos_r / cos_q * far_q / far_r;
    return jacobian <= kMostJacobian && jacobian * kMostJacobian >= 1.0f ? jacobian : -1.0f;
}

// The pixel's reservoir of its new sample and `count` others. `fresh`: a cosine ray's sample (its count 1). `sum` the kept
// one's share of light: the estimate is light / lum(light) * sum / pi.
GiReservoir gi_share(GiReservoir fresh, GiOther others[kGiOthers], uint count, float3 x, float3 n, float most, RT_OUT(float) sum, RT_INOUT(uint) seed) {
    GiReservoir r = fresh;
    const float first = kRtPi * rt_lum(fresh.light);  // its target over its chance: the cosine cancelled
    const float fresh_target = gi_target(fresh.light, fresh.at, x, n);
    const float pair = count != 0u ? 1.0f / float(count) : 1.0f;
    float own = count != 0u ? 0.0f : 1.0f;
    for (uint j = 0u; j < count; ++j) {
        const GiOther o = others[j];
        r.m += o.r.m;
        float theirs = 0.0f;
        const float moved = gi_jacobian(fresh.at, fresh.n, x, o.at);
        if (first > 0.0f && moved > 0.0f) {
            theirs = o.r.m * gi_target(fresh.light, fresh.at, o.at, o.n) / moved;
            if (theirs > 0.0f && !o.own && !gi_sees(o.at, o.n, fresh.at)) {
                theirs = 0.0f;
            }
        }
        own += pair * (theirs > 0.0f ? fresh.m * fresh_target / max(fresh.m * fresh_target + theirs, 1e-20f) : 1.0f);
    }
    sum = own * first;
    for (uint i = 0u; i < count; ++i) {
        const GiOther o = others[i];
        const float jacobian = gi_jacobian(o.r.at, o.r.n, x, o.at);
        const float here = gi_target(o.r.light, o.r.at, x, n);
        // The pixel's own reservoir is asked as well: what drew it stood up to a pixel and a half away, and a wall's edge may lie between.
        if (!(jacobian > 0.0f) || !(here > 0.0f) || !(o.r.w > 0.0f) || !gi_sees(x, n, o.r.at)) {
            continue;
        }
        const float theirs = o.r.m * gi_target(o.r.light, o.r.at, o.at, o.n) / jacobian;
        const float w = pair * theirs / max(theirs + fresh.m * here, 1e-20f) * here * o.r.w * jacobian;
        if (!(w > 0.0f)) {
            continue;
        }
        sum += w;
        if (rt_random(seed) * sum < w) {
            r.at = o.r.at;
            r.n = o.r.n;
            r.light = o.r.light;
        }
    }
    const float target = gi_target(r.light, r.at, x, n);
    r.w = target > 0.0f ? sum / target : 0.0f;
    r.m = min(r.m, most);
    return r;
}

#endif  // NEBULA_RT_INDIRECT_REUSE_HLSLI
