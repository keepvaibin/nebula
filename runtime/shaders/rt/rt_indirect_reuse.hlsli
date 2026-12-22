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
#ifdef __cplusplus
#define RT_LOOP
#else
#define RT_LOOP [loop]
#endif

// A sample is moved between two receivers only where the solid angle it covers changes by no more than three times either way. Past that it is
// not shared at all, by the one rule for either of them (gi_jacobian): a change cut to the bound would bring light that is not there.
static const float kMostJacobian = 3.0f;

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
    bool sure;  // its sample was found in sight from here lately: no ray asks again this frame
};

// Whether a pixel takes its own kept sample for one still in sight this frame: three of its rays in four (below Ultra). A quarter of the squares of
// eight ask in each, every one once in four: what comes to stand before a sample is found within as many. A whole square at once, for the
// card walks its pixels together: one ray among them costs near what all of theirs do. `halved`: the checkerboard, where a pixel has its ray every other
// frame; the squares' turn goes by pairs of frames there. By the frame alone a square's turn fell on the same half of its pixels every time, and the
// other half never asked: light from behind what had come between stood on them for as long as the sample was kept.
bool gi_sure(uint x, uint y, uint frame, bool halved) {
    return (((x >> 3u) + (y >> 3u) * 2u + (halved ? frame >> 1u : frame)) & 3u) != 0u;
}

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

// A kept sample's light is the light of the frame that found it, up to `most` rays ago (forty pictures at High): a lamp that had swung away still lit the
// stones a second later, and the shadows it now laid there came as slowly. So in one of a pixel's four rays (gi_sure) no new way is drawn: the ray goes
// the kept sample's way, and whatever it `met` is the sample from now on. (Sample validation: Ouyang et al. 2021, 4.3.) As unbiased as before: the weight
// is the way's, seen from the receiver, and stands for how it was drawn, whatever comes from there today. (Emptied where another thing was met, the light
// of what is left stood 4 % too high.) One grown past four times is held to that, or it would stand out; and where another thing stands there now the
// reservoir counts for few, so that what else has changed is soon found. `kept` has its weight moved to this receiver already. The light it shows.
static const float kLookAgainFrom = 4.0f;  // samples a reservoir stands for: a younger one draws anew
float3 gi_look_again(RT_INOUT(GiReservoir) kept, GiReservoir met, float3 x, float3 n) {
    const float3 to = met.at - x;
    kept.w *= min(1.0f, 4.0f * rt_lum(kept.light) / max(rt_lum(met.light), 1e-6f));
    kept.m = length(met.at - kept.at) < 0.03f * length(to) + 3.0f ? kept.m : min(kept.m, kLookAgainFrom);
    kept.at = met.at;
    kept.n = met.n;
    kept.light = met.light;
    return met.light * (max(dot(n, to) / max(length(to), 1e-3f), 0.0f) * kept.w / kRtPi);
}

// The pixel's new sample and the others, one at a time: no list of them is held, which cost the card more than their rays do.
// `fresh`: a cosine ray's sample (its count 1). `shown` is the light of every one of them by its share (over pi: the estimate), not the one kept
// sample's: the draw goes by the luma, and where a yellow sand and a blue sky are as bright as each other each pixel stood in the colour of
// one for as long as it kept it.
struct GiSum {
    float3 at, n, light;  // the one kept of the others
    float3 shown;         // their light, of `count` pairs
    float weights;        // their weights' sum
    float shares;         // the new sample's share beside each, summed
    float count, m;
};
GiSum gi_none() {
    GiSum s;
    s.at = s.n = s.light = s.shown = float3(0.0f, 0.0f, 0.0f);
    s.weights = s.shares = s.count = s.m = 0.0f;
    return s;
}
void gi_add(RT_INOUT(GiSum) s, GiReservoir fresh, GiOther o, float3 x, float3 n, RT_INOUT(uint) seed) {
    s.count += 1.0f;
    s.m += o.r.m;
    const float fresh_target = gi_target(fresh.light, fresh.at, x, n);
    const float moved = gi_jacobian(fresh.at, fresh.n, x, o.at);
    const float drawn = moved > 0.0f ? o.r.m * gi_target(fresh.light, fresh.at, o.at, o.n) / moved : 0.0f;  // had it looked for the new sample
    const float jacobian = gi_jacobian(o.r.at, o.r.n, x, o.at);
    const float here = gi_target(o.r.light, o.r.at, x, n);
    const bool brings = jacobian > 0.0f && here > 0.0f && o.r.w > 0.0f;
    // Two rays at most: whether the other sees the new sample, and whether the pixel sees the other's. The pixel's own reservoir is asked the second
    // as well: what drew it stood up to a pixel and a half away, and a wall's edge may lie between (every fourth frame below Ultra: `sure`).
    bool theirs_sees = drawn > 0.0f, here_sees = brings;
    RT_LOOP for (uint way = 0u; way < 2u; ++way) {
        const bool first = way == 0u;
        if (first ? theirs_sees && !o.own : here_sees && !o.sure) {
            const bool sees = gi_sees(first ? o.at : x, first ? o.n : n, first ? fresh.at : o.r.at);
            theirs_sees = first ? sees : theirs_sees;
            here_sees = first ? here_sees : sees;
        }
    }
    s.shares += theirs_sees ? fresh.m * fresh_target / max(fresh.m * fresh_target + drawn, 1e-20f) : 1.0f;
    if (here_sees) {
        const float theirs = o.r.m * gi_target(o.r.light, o.r.at, o.at, o.n) / jacobian;
        const float w = theirs / max(theirs + fresh.m * here, 1e-20f) * here * o.r.w * jacobian;
        if (w > 0.0f) {
            s.weights += w;
            s.shown += o.r.light * (w / (rt_lum(o.r.light) * kRtPi));
            if (rt_random(seed) * s.weights < w) {
                s.at = o.r.at;
                s.n = o.r.n;
                s.light = o.r.light;
            }
        }
    }
}
// The pixel's reservoir of them all, 1/count a pair.
GiReservoir gi_end(GiSum s, GiReservoir fresh, float3 x, float3 n, float most, RT_OUT(float3) shown, RT_INOUT(uint) seed) {
    GiReservoir r = fresh;
    const float pair = 1.0f / max(s.count, 1.0f), share = s.count > 0.0f ? s.shares * pair : 1.0f;
    const float own = share * kRtPi * rt_lum(fresh.light);  // its target over its chance: the cosine cancelled
    const float others = s.weights * pair, sum = own + others;
    shown = fresh.light * share + s.shown * pair;
    if (rt_random(seed) * sum < others) {
        r.at = s.at;
        r.n = s.n;
        r.light = s.light;
    }
    const float target = gi_target(r.light, r.at, x, n);
    r.w = target > 0.0f ? sum / target : 0.0f;
    r.m = min(fresh.m + s.m, most);
    return r;
}

#endif  // NEBULA_RT_INDIRECT_REUSE_HLSLI
