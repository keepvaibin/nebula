// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Rays apart from what they meet. A mirror's ray and a bounce ray are cast by a small pass that does nothing else (rt_reflect_trace.hlsl,
// rt_indirect_trace.hlsl) and leaves what each met in four words; a second pass puts the rays that met alike things side by side
// (rt_hit_order.hlsl); a third reads and lights what they met in that order (rt_reflect.hlsl, rt_indirect.hlsl). In one pass the card kept all that
// the shading of any material needs in hand while its rays were out, and rays that lie side by side in the picture met a rock, a coin and a leaf:
// each group of them ran every one's program (Laine, Karras, Aila 2013, "Megakernels Considered Harmful: Wavefront Path Tracing on GPUs",
// https://research.nvidia.com/publication/2013-07_megakernels-considered-harmful-wavefront-path-tracing-gpus). The cards' own reordering (DXR 1.2
// MaybeReorderThread, VK_NV_ray_tracing_invocation_reorder) is for ray generation shaders alone; the order here is by the same rule, a stable key of
// the hit's program and its object, in a compute pass every back end has.
// The ray's own way is not among the words: the pass that shades makes it again from the same numbers by the same function (rt_reflect_ray.hlsli,
// rt_indirect_ray.hlsli), so a mirror's way is not rounded to what a word can hold.
// C++ compiles this file too (rt_reuse_tests.cpp): a hit comes back as it went in, and an order holds each ray once.
#ifndef NEBULA_RT_HIT_RECORD_HLSLI
#define NEBULA_RT_HIT_RECORD_HLSLI

// What became of a pixel's ray: none is asked for; none this frame, a neighbour's stands for it; nothing met; the sky's dome; a thing.
static const uint kRayNone = 0u, kRayLeftOut = 1u, kRayOpen = 2u, kRayDome = 3u, kRayThing = 4u;
struct RtRayHit {
    uint kind;
    uint item, triangle_;  // as nearest_on_ray gives them (a triangle's number, or a ring's with kRingHit)
    float2 where_;         // the weights of the second and the third corner
    float far_;            // the way to it
};
RtRayHit rt_ray_none(uint kind) {
    RtRayHit h;
    h.kind = kind;
    h.item = 0u;
    h.triangle_ = 0u;
    h.where_ = float2(0.0f, 0.0f);
    h.far_ = 0.0f;
    return h;
}

// x the item (21 bits, kItemBits) and the high ten of the third corner's weight; y the triangle (28 bits, the top one the ring's) with the kind between;
// z the way, a whole float; w the second corner's weight (21 bits) and the low eleven of the third's. Weights of 16 bits moved a hit on a floor of
// one great triangle by a texel and more, a step to and fro in every mirror of it.
static const uint kHitItem = 0x1FFFFFu, kHitTriangle = 0x8FFFFFFFu;
static const float kHitWeights = 2097151.0f;
uint4 rt_hit_pack(RtRayHit h) {
    const uint u = uint(saturate(h.where_.x) * kHitWeights + 0.5f), v = uint(saturate(h.where_.y) * kHitWeights + 0.5f);
    return uint4((h.item & kHitItem) | (v >> 11u) << 21u, (h.triangle_ & kHitTriangle) | h.kind << 28u, asuint(h.far_), u | (v & 0x7FFu) << 21u);
}
RtRayHit rt_hit_unpack(uint4 bits) {
    RtRayHit h;
    h.kind = bits.y >> 28u & 7u;
    h.item = bits.x & kHitItem;
    h.triangle_ = bits.y & kHitTriangle;
    h.where_ = float2(float(bits.w & kHitItem) / kHitWeights, float((bits.x >> 21u) << 11u | bits.w >> 21u) / kHitWeights);
    h.far_ = asfloat(bits.z);
    return h;
}

// ---- The order. The rays' grid in squares of kOrderSide a side, each square's rays in an order of their own: a square is what one group can sort in
// the memory every back end gives it, and rays from further apart share no textures. `grid` is a whole number of the shading pass's groups of 8 x 8.
static const uint kOrderSide = 32u, kOrderBuckets = 64u;
uint2 order_size(uint2 corner, uint2 grid) {
    return uint2(min(grid.x - corner.x, kOrderSide), min(grid.y - corner.y, kOrderSide));
}
// The k-th thread of a square: group by group of 8 x 8, `across` groups in a row of it, so each group of the shading pass takes 64 rays that follow one
// another in the order.
uint2 order_thread(uint k, uint across) {
    const uint group = k >> 6u;
    return uint2((group % across) * 8u + (k & 7u), (group / across) * 8u + (k >> 3u & 7u));
}
uint order_pack(uint2 within) {
    return within.x | within.y << 5u;
}
// The ray that `thread` of the shading pass takes, `kept` what the order holds there.
uint2 order_ray(uint2 thread, uint kept) {
    return uint2((thread.x & ~31u) + (kept & 31u), (thread.y & ~31u) + (kept >> 5u & 31u));
}

// Which bucket of the order a ray falls in. First what its hit runs: a clear thing is looked through and the walk goes on, a metal sends its own mirror
// ray, a glowing one asks for no light, the rest are lit alike; within that the object, for one object is one record, one mesh and one set of maps.
static const uint kHitClear = 0u, kHitMetal = 1u, kHitGlows = 2u, kHitPlain = 3u;
static const uint kHitObjects = 15u;
uint order_bucket(uint kind, uint program, uint item) {
    return kind == kRayThing ? program * kHitObjects + rt_hash(item) % kHitObjects : kOrderBuckets - 1u - kind;
}
#endif
