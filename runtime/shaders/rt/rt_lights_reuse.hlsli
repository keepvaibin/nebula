// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// How the lamps' reservoirs are shared (rt_lights.hlsl, ReSTIR DI). A sample is a light AND a point of its disc, so "it
// reaches the surface" has one answer for it everywhere, in a penumbra too. This frame's candidates leave one, the canonical
// sample; the frame before's reservoirs at the pixel's point and near it are each paired with it (pairwise MIS: Bitterli 2022;
// Wyman et al. 2023), a light shared between the two by what each could have kept of it: its count of candidates times what
// the light shows there. A reservoir holds no light it found in shadow, so a light shows nothing where it does not reach: rays
// ask, the canonical sample's from the pixel and from each neighbour, then the kept one's. Without them the neighbours in a
// lamp's shadow took their share of its light and brought none, and the lit side of every shadow's edge was dark for some 20
// pixels (0.32 of its light at the edge).
// C++ compiles this file too (rt_reuse_tests.cpp): a floor, a wall and lamps against their light in closed form.
// Asks its includer for lamp_shows(light's number, at, normal, its light on a body there, place, slot): how bright the pixel's
// own stuff would show the light there, and lamp_reaches(from, place, slot, point).
#ifndef NEBULA_RT_LIGHTS_REUSE_HLSLI
#define NEBULA_RT_LIGHTS_REUSE_HLSLI

#include "rt_sampling.hlsli"

static const uint kLampOthers = 2u;
// The candidates a reservoir carries at most, at 60 pictures a second (rt_lasts: the same time at any rate): with more, a light drawn by a bad
// chance stayed for as long.
static const float kMostLightM = 20.0f, kLampsSure = 12.0f;  // kLampsSure: a memory that needs no neighbour's (High)

// This frame's sample out of every lamp that reaches the pixel, in one walk: a lamp that shows `mine` there takes the place of the one held by its share of
// what has been seen so far (weighted sampling with a reservoir of one: Chao 1982; Bitterli et al. 2020, algorithm 3, with every lamp a candidate). One
// lamp is held at the end by its share of them all, and `sum` is what they show together, without noise. One number, `u`, serves the whole walk: what is
// left of it after each answer is even again.
bool lamp_drawn(float mine, RT_INOUT(float) sum, RT_INOUT(float) u) {
    sum += mine;
    const float share = mine / sum;
    const bool taken = u < share;
    u = min(taken ? u / share : (u - share) / max(1.0f - share, 1e-7f), 0.99999994f);
    return taken;
}
static const float kLampsStand = 8.0f;  // the candidates such a sample stands for beside the memory's, at most
// That number: the blue noise's (`drawn`, the middle of one of 256 steps) and a place within that step (`number`, a hash). By the 256 alone a lamp
// whose share fell between two of them was drawn in no frame, and what it lays was missing for good.
float lamp_first(float drawn, uint number) {
    return drawn + ((float(number >> 8u) + 0.5f) / 16777216.0f - 0.5f) / 256.0f;
}

// The candidates, High's and Ultra's and those of the presets below: of more lamps than this, so many of them alone, one out of each even part of their list, each standing for that part. The number in the
// list of the `k`-th of `tries` out of `reaching`, by one number `u` for all of them (lamp_first's): a lamp is among them as often as any other, none is twice,
// and they come in the list's order. Of more than are asked nobody knows what all of them lay together, nor when it changes (rt_lights.hlsl g_lights_whole): with eight
// asked, a garden's wall showed two thirds of its brightness for the first pictures after its lamps had come into view.
static const uint kLampTries = 16u, kLampTriesFew = 4u;
uint lamp_tried(uint k, uint tries, uint reaching, float u) {
    return min(uint((float(k) + u) * (float(reaching) / float(tries))), reaching - 1u);
}

// Whether a pixel shows all of its lamps or the one it kept. The kept one stands for them all: right on average, but its colour and the place of
// its highlight are its own, and a pixel shows one lamp's for many frames while its neighbour shows another's. What all of them lay there unshadowed is
// known without noise (lamp_drawn); where `arrives`, the share of it the reservoir finds let through, is whole, that is shown, by the share that arrives
// (the ratio estimator of Heitz, Hill and McGuire 2018, the ratio by the reservoir's rays). A hidden lamp's colour and highlight are in that sum too, so
// it is shown only where nothing is hidden but what no picture tells: from a fortieth hidden the kept one alone, and never over a hundredth of the light
// is a hidden lamp's. In the open the share strays from whole by a hundredth or two where the pixel's own memory slides or a neighbour's is asked.
float lamp_all_shown(float arrives) {
    return 1.0f - smoothstep(0.005f, 0.025f, abs(arrives - 1.0f));
}

// What a reservoir is kept with beside its light: how many candidates stand behind it, and what the surface that kept it is made of, its roughness by
// steps of a tenth of itself and its metal by sevenths. What a polished metal and the matt paint beside it would show of one lamp is tens of times apart:
// handed over between them it was a flash of up to hundreds of times the pixel's light. Alike as RTXDI asks of a neighbour's material
// (RAB_AreMaterialsSimilar), but nearer: a metal's roughness within half of the other's leaves twice the grain. 15 bits: a half float's normal numbers.
uint lamp_stuff(float roughness, float metal) {
    return uint((1.0f + log2(clamp(roughness, 0.05f, 1.0f)) / log2(20.0f)) * 31.0f + 0.5f) | uint(saturate(metal) * 7.0f + 0.5f) << 5u;
}
bool lamp_same_stuff(uint a, uint b) {
    return (a & 31u) - (b & 31u) + 2u <= 4u && (a >> 5u) == (b >> 5u);  // (no more than two steps apart, either way)
}
static const uint kLampCountMost = 119u;
uint lamp_packed(float count, uint stuff) {  // the half float's bits; 0: no reservoir
    return 1024u + min(uint(max(count, 0.0f) + 0.5f), kLampCountMost) * 256u + stuff;
}
void lamp_unpacked(uint bits, RT_OUT(float) count, RT_OUT(uint) stuff) {
    count = bits < 1024u ? 0.0f : float((bits - 1024u) >> 8u);
    stuff = bits & 255u;
}

struct LampSample {
    uint index, point_;  // the light's number in this frame's list (0xFFFFFFFF: none), the point of its disc
    float weight;        // what its unshadowed light is multiplied by; 0 where it does not reach
    float count;         // the candidates behind it
    float shows;         // how bright the pixel shows it
    float3 light;        // what it lays on a body there
    float4 place;
    uint slot;
};
// One of the frame before's: its light (this frame's number; none where it kept none, its light is gone, or it found it in
// shadow), and the surface that kept it.
struct LampOther {
    uint index, point_;
    float weight, count;
    float3 at, n, from;  // its place, its normal, where its rays left
    bool own;            // the pixel's own point: what reaches one reaches the other
};

// `canon`: this frame's sample with its weight as if it reached. `known`: the frame before had this light too (else none of the
// others could have kept it).
LampSample lamp_share(LampSample canon, bool known, LampOther others[kLampOthers], uint count, float3 at, float3 n, float3 from, float most,
                      RT_INOUT(uint) seed) {
    LampSample r = canon;
    bool reached = canon.index != 0xFFFFFFFFu && canon.weight > 0.0f && lamp_reaches(from, canon.place, canon.slot, canon.point_);
    const bool first = reached;
    const float pair = count != 0u ? 1.0f / float(count) : 1.0f;
    float sum = 0.0f;
    if (first) {
        float own = count != 0u ? 0.0f : 1.0f;
        for (uint j = 0u; j < count; ++j) {
            const LampOther o = others[j];
            float theirs = 0.0f;
            if (known) {
                float3 light;
                float4 place;
                uint slot;
                theirs = o.count * lamp_shows(canon.index, o.at, o.n, light, place, slot);
                if (theirs > 0.0f && !o.own && !lamp_reaches(o.from, place, slot, canon.point_)) {
                    theirs = 0.0f;
                }
            }
            own += pair * (theirs > 0.0f ? canon.count * canon.shows / (canon.count * canon.shows + theirs) : 1.0f);
        }
        sum = own * canon.shows * canon.weight;
    }
    for (uint i = 0u; i < count; ++i) {
        const LampOther o = others[i];
        r.count += o.count;
        if (o.index == 0xFFFFFFFFu || !(o.weight > 0.0f)) {
            continue;
        }
        float3 light, light_there;
        float4 place, place_there;
        uint slot, slot_there;
        const float here = lamp_shows(o.index, at, n, light, place, slot);
        if (!(here > 0.0f)) {
            continue;
        }
        const float theirs = o.count * lamp_shows(o.index, o.at, o.n, light_there, place_there, slot_there);
        const float w = pair * theirs / max(theirs + canon.count * here, 1e-20f) * here * o.weight;
        if (!(w > 0.0f)) {
            continue;
        }
        sum += w;
        if (rt_random(seed) * sum < w) {
            r.index = o.index;
            r.point_ = o.point_;
            r.shows = here;
            r.light = light;
            r.place = place;
            r.slot = slot;
            reached = first && o.index == canon.index && o.point_ == canon.point_;  // else not asked yet
        }
    }
    if (!reached && sum > 0.0f) {
        reached = lamp_reaches(from, r.place, r.slot, r.point_);
    }
    r.weight = reached && r.shows > 0.0f ? sum / r.shows : 0.0f;
    r.count = min(r.count, most);
    return r;
}

#endif  // NEBULA_RT_LIGHTS_REUSE_HLSLI
