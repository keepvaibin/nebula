// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The order the hits of a pass's rays are shaded in (rt_hit_record.hlsli): one group a square of 32 x 32 rays, a counting sort by what a hit runs and
// by its object, the rays that met nothing and the places without a ray last. Every thread of the shading pass has one ray in it and every ray one
// thread, whatever the hits are. Two nodes run it, the mirrors' and the bounce's.
// Reads t9 the records. Writes u0, at each thread of the shading pass, which ray of its square is its own (order_pack).
// Pass constants: g_pass.y, z the rays' grid, a whole number of groups of 8 x 8 each way (it may pass the picture's edge by seven: no ray there).
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_hit_record.hlsli"

ByteAddressBuffer g_items : register(t1);  // the item table (rt_common.hlsli's)
Texture2D<uint4> g_hits : register(t9);
RT_FORMAT(r32ui) RWTexture2D<uint> g_order : register(u0);

static const uint kThreads = 64u;
groupshared uint g_buckets[kOrderSide * kOrderSide];  // of each ray, by its place in the square (order_thread)
groupshared uint g_counts[kOrderBuckets], g_next[kOrderBuckets];

// What the hit on an item runs (rt_hit_record.hlsli kHitClear ...), by its class alone (word 11's low byte).
uint program_of(uint item) {
    const uint class_ = g_items.Load(g_at.x + item * kItemBytes + 44u) & 255u;
    return class_ == kClassGlass || class_ == kClassWater || class_ == kClassWaterFoam ? kHitClear
           : class_ == kClassMetal                                                    ? kHitMetal
           : class_ == kClassEmissive                                                 ? kHitGlows
                                                                                      : kHitPlain;
}

[numthreads(64, 1, 1)]
void main(uint3 group : SV_GroupID, uint thread : SV_GroupIndex) {
    uint width, height;
    g_hits.GetDimensions(width, height);
    const uint2 corner = group.xy * kOrderSide, size = order_size(corner, uint2(g_pass.y, g_pass.z));
    const uint across = size.x >> 3u, rays = size.x * size.y;
    g_counts[thread] = 0u;
    GroupMemoryBarrierWithGroupSync();
    [loop] for (uint i = thread; i < rays; i += kThreads) {
        const uint2 at = corner + order_thread(i, across);
        uint kind = kRayNone, program = 0u, item = 0u;
        [branch] if (at.x < width && at.y < height) {
            const RtRayHit hit = rt_hit_unpack(g_hits.Load(int3(at, 0)));
            kind = hit.kind;
            item = hit.item;
            [branch] if (kind == kRayThing) {
                program = program_of(item);
            }
        }
        const uint bucket = order_bucket(kind, program, item);
        g_buckets[i] = bucket;
        InterlockedAdd(g_counts[bucket], 1u);
    }
    GroupMemoryBarrierWithGroupSync();
    uint before = 0u;
    [loop] for (uint b = 0u; b < thread; ++b) {
        before += g_counts[b];
    }
    g_next[thread] = before;
    GroupMemoryBarrierWithGroupSync();
    [loop] for (uint k = thread; k < rays; k += kThreads) {
        uint turn;
        InterlockedAdd(g_next[g_buckets[k]], 1u, turn);
        g_order[corner + order_thread(turn, across)] = order_pack(order_thread(k, across));
    }
}
