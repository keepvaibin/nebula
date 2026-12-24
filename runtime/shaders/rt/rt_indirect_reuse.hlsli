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

// Whether the pixels' rays go to their own kept samples in place of new ways (gi_again): every third `turn` of their rays, and all of them in the same one,
// where they take none of a neighbour's: so nothing that no pixel has looked at for longer is handed on. With turns of their own (every fourth ray, a
// quarter of the pixels at a time) the old light came back from the neighbours that had not looked yet: of a lamp's light seven tenths were still there four
// rays after it went out, as if none had looked; so, a twentieth, and no more noise than before (rt_reuse_tests.cpp a_light_that_changes).
static const uint kGiLooks = 3u;
bool gi_looks_again(uint turn) {
    return turn % kGiLooks == 0u;
}
// Whether a pixel takes its own kept sample for one still in sight in the frames between: always, but where it has one ray in four pictures (`every`
// 4) in every second alone: what comes to stand before a sample is found within eight pictures there too, not sixteen. The squares of eight take
// turns to ask. A whole square at once, for the card walks its pixels together: one ray among them costs near what all of theirs do.
bool gi_sure(uint x, uint y, uint turn, uint every) {
    return every != 4u || (((x >> 3u) + (y >> 3u) + turn) & 1u) != 0u;
}

// Where a sample of the sky stands: along the ray that found it, as far as a gathered ray looks. The dome is drawn around the EYE and met by a ray of its own
// from there (rt_gather); a place taken from it lies, seen from the receiver, another way than the one that was looked along: by the receiver's distance
// from the eye over the dome's. Where the sky showed through a gap the next frames asked along that other way, met the gap's edge, and took the sky for
// hidden: a reservoir of twenty samples said dark, and hard shapes with no light of the sky lay on the ground, more of them the longer the view stood.
float3 gi_sky_at(float3 from, float3 dir, float reach) {
    return from + dir * reach;
}

// A sample's place as it is kept: three whole floats, never held to a half float's range (rt_finite). A glowing body is looked for to kRtFarAway, three
// times past 65504 units: each axis held there by itself, its sample moved to another way than the one its weight was drawn for. The sky's samples
// all stood in the corners of that box while they were kept further out: half its light from before and behind was lost, and a thing on open ground
// threw a dark patch to either side.
float3 gi_place_kept(float3 at) {
    return rt_is_finite(at) ? at : float3(0.0f, 0.0f, 0.0f);
}

// How far a body that moves by itself takes a kept sample along: whole where the sample lies within kBodyNear units of the receiver, a hand's or a cap's
// breadth, none from twice that. Such a sample lies on the body itself or on what touches it. Left standing while Mario breathed, his glove came nearer
// to it frame by frame, each step weighed it higher for that (gi_jacobian), and the light of one finger on the next grew for six frames into a white dot.
static const float kBodyNear = 60.0f;
float gi_along(float3 sample_at, float3 stood) {
    return 1.0f - smoothstep(kBodyNear, 2.0f * kBodyNear, length(sample_at - stood));
}

// The target at a receiver: the sample's light by the receiver's facing to it.
float gi_target(float3 light, float3 sample_at, float3 x, float3 n) {
    const float3 to = sample_at - x;
    const float far2 = dot(to, to);
    return far2 > 1e-6f ? rt_lum(light) * max(dot(n, to) / sqrt(far2), 0.0f) : 0.0f;
}

// The nearest a shared sample may lie to either receiver, over how far that stands from the eye: some fifteen pixels. From nearer a step of a
// fraction of a pixel changes what the sample weighs by half, frame after frame (ReSTIR PT's distance condition, Lin et al. 2022).
static const float kReuseNear = 0.01f;
// But never further than kReuseSteps times the way between the two: a pixel's own memory of a still surface under a still eye was drawn from the very
// place that reads it, nothing is weighed anew, and a crease, a step's foot or a pipe's rim keeps its samples as open ground does. By a step as small
// against the sample's distance as that a frame changes its weight by a five hundredth at most, where the count kept (gi_most) lets a twentieth go.
// Kept past that, Cannon Fleet's rim went white and stayed so, and its tiles' edges were full of yellow specks.
static const float kReuseSteps = 1000.0f;
// The sample seen from receiver `x` rather than from `q`: the Jacobian of the solid angle it covers, (|cos at the sample
// toward x| / |toward q|) * (distance to q / distance to x)^2 (the reconnection shift's; ReSTIR course notes 2023 eq.
// 6.15). Below 0 where it cannot be moved: degenerate, or outside 1 / kMostJacobian to kMostJacobian. The one rule for a sample either of them drew, so
// what the neighbour may not bring the pixel's own ray answers for whole.
float gi_jacobian(float3 sample_at, float3 sample_n, float3 x, float3 q) {
    const float3 to_r = x - sample_at, to_q = q - sample_at;
    const float far_r = dot(to_r, to_r), far_q = dot(to_q, to_q);
    const float3 between = x - q;
    const float near2 = min(kReuseNear * kReuseNear * max(dot(x, x), dot(q, q)), kReuseSteps * kReuseSteps * dot(between, between));
    if (!(min(far_r, far_q) > max(near2, 1e-6f))) {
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

// ---- The pixel's own kept sample looked at again: the ray of this frame went the way to it in place of a new one, and the light found there takes the
// kept one's place (Ouyang et al. 2021, sample validation; the interleaved form of Embark's kajiya, assets/shaders/rtdgi/diffuse_validate.rgen.hlsl and
// restir_temporal.hlsl). A lamp put out, a door shut or a lava flow gone by lit the walls about it for as long as the samples of its light were kept, most
// of a second where a pixel has one ray in four pictures. A kept sample is a way drawn as often as its weight says, whatever light comes along it, so the
// new light by the same weight is the estimate of the new light; but how often it was drawn went by the old light, so the more that has changed the fewer
// samples it stands for, down to one, and the new rays find the new light's own places.
static const float kGiSame = 0.1f, kGiOther = 0.5f;  // how far the two lights are apart, of their sum: the same yet, and another altogether
static const float kGiMoved = 0.1f;  // of the way: from further off than that what the ray meets is another thing, and the sample stands hidden or is gone
static const float kGiRise = 10.0f;  // a way drawn seldom for its little light is not let shine more than so many times as bright at once: a white dot
bool gi_may_look(GiOther o, float3 x, float3 n) {
    return o.r.m > 0.0f && o.r.w > 0.0f && gi_target(o.r.light, o.r.at, x, n) > 0.0f && gi_jacobian(o.r.at, o.r.n, x, o.at) > 0.0f;
}
float gi_apart(float was, float now_) {
    const float apart = (was - now_) / max(was + now_, 1e-6f);
    return apart * apart;
}
float gi_changed(float3 was, float3 now_) {
    return smoothstep(kGiSame, kGiOther, sqrt((gi_apart(was.x, now_.x) + gi_apart(was.y, now_.y) + gi_apart(was.z, now_.z)) / 3.0f));
}
// `met`: what the ray to the sample of `o` met (gi_may_look). `steady`: no part of its light is one of many drawn by chance, which differs from ray to
// ray where nothing has changed; without that only the place is compared. `given`: what it lays here, over pi.
GiReservoir gi_again(GiOther o, GiReservoir met, bool steady, float3 x, float3 n, float most, RT_OUT(float3) given) {
    GiReservoir r = o.r;
    r.w = o.r.w * gi_jacobian(o.r.at, o.r.n, x, o.at);
    const float way = length(o.r.at - x);
    const bool there = abs(length(met.at - x) - way) < kGiMoved * way;
    const float changed = !there ? 1.0f : steady ? gi_changed(o.r.light, met.light) : 0.0f;
    if (changed > 0.0f) {
        r.at = met.at;
        r.n = met.n;
        r.light = met.light;
        r.w *= min(kGiRise * rt_lum(o.r.light) / max(rt_lum(met.light), 1e-20f), 1.0f);
        r.m = min(r.m, pow(max(most, 1.0f), 1.0f - sqrt(changed)));
    }
    given = r.light * (gi_target(float3(1.0f, 1.0f, 1.0f), r.at, x, n) * r.w / kRtPi);
    return r;
}

// The pixel's new sample and the others, one at a time: no list of them is held, which cost the card more than their rays do.
// `fresh`: a cosine ray's sample (its count 1), or the pixel's own looked at again (gi_again: its count what it stands for). `shown` is the light of every one of them by its share (over pi: the estimate), not the one kept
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
    const float fresh_target = gi_target(fresh.light, fresh.at, x, n);
    const float moved = gi_jacobian(fresh.at, fresh.n, x, o.at);
    const float drawn = moved > 0.0f ? o.r.m * gi_target(fresh.light, fresh.at, o.at, o.n) / moved : 0.0f;  // had it looked for the new sample
    const float jacobian = gi_jacobian(o.r.at, o.r.n, x, o.at);
    const float here = gi_target(o.r.light, o.r.at, x, n);
    const bool brings = jacobian > 0.0f && here > 0.0f && o.r.w > 0.0f;
    // Two rays at most: whether the other sees the new sample, and whether the pixel sees the other's. The pixel's own reservoir is asked the second
    // as well: what drew it stood up to a pixel and a half away, and a wall's edge may lie between (but where `sure`).
    bool theirs_sees = drawn > 0.0f, here_sees = brings;
    RT_LOOP for (uint way = 0u; way < 2u; ++way) {
        const bool first = way == 0u;
        if (first ? theirs_sees && !o.own : here_sees && !o.sure) {
            const bool sees = gi_sees(first ? o.at : x, first ? o.n : n, first ? fresh.at : o.r.at);
            theirs_sees = first ? sees : theirs_sees;
            here_sees = first ? here_sees : sees;
        }
    }
    // What it stands for is kept with what it says of this pixel, though that be darkness. One whose sample cannot be weighed here, or stands hidden,
    // says nothing: its count, left with the one new ray, made that ray's light weigh twenty in the next frames, and it stood as a blotch.
    s.m += jacobian > 0.0f && here_sees == brings ? o.r.m : 0.0f;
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
// The pixel's reservoir of them all, 1/count a pair. `given`: what `fresh` lays here by itself, over pi: a cosine ray's light as it is (its cosine
// and its chance cancelled), or gi_again's.
GiReservoir gi_end(GiSum s, GiReservoir fresh, float3 given, float3 x, float3 n, float most, RT_OUT(float3) shown, RT_INOUT(uint) seed) {
    GiReservoir r = fresh;
    const float pair = 1.0f / max(s.count, 1.0f), share = s.count > 0.0f ? s.shares * pair : 1.0f;
    const float own = share * kRtPi * rt_lum(given);
    const float others = s.weights * pair, sum = own + others;
    shown = given * share + s.shown * pair;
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
