// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The mirrors' rays, cast and nothing else: what each pixel's ray meets first (rt_reflect_ray.hlsli mirror_ray), left in four words for the pass that
// lights it (rt_reflect.hlsl; rt_hit_record.hlsli has why). A pixel that mirrors nothing worth a ray is kRayNone, one whose turn it is not kRayLeftOut.
// Pass constants: rt_reflect_ray.hlsli's.
#include "rt_shade.hlsli"
#include "rt_reflect_ray.hlsli"

RT_FORMAT(rgba32ui) RWTexture2D<uint4> g_hits : register(u0);

// The checkerboard: a thread a pair of pixels side by side, one of them traced, on a grid half the width (the walk's dispatch), so every wave
// traces whole; a thread a pixel left half of each wave's lanes waiting on the others' rays. Else a thread a pixel.
[numthreads(8, 8, 1)]
void main(uint3 thread : SV_DispatchThreadID) {
    uint width, height;
    g_hits.GetDimensions(width, height);
    uint2 px = thread.xy, other = thread.xy;
    bool both = false;
    if ((g_pass.z & 40u) != 0u) {
        // The one of the pair whose (x ^ y ^ frame) & 1 is 1: the built-in denoiser takes the body's light at one half of the board and the faces' at the other
        // (rt_nrd_pack.hlsl). Another denoiser's composite has both at the same half.
        const uint turn = (thread.y ^ g_more.y ^ ((g_more.z & 2048u) != 0u ? 0u : 1u)) & 1u;
        px = uint2(thread.x * 2u + turn, thread.y);
        other = uint2(thread.x * 2u + 1u - turn, thread.y);
        if (other.x < width && other.y < height) {
            const int3 there = int3(other, 0);
            const float4 material = g_material.Load(there);
            const uint item = g_item_map.Load(there).x;
            const bool none = g_guide.Load(there).a == 0.0f || !reflects(material, item);
            both = !none && !half_enough(material.r, item);
            if (!both) {
                g_hits[other] = rt_hit_pack(rt_ray_none(none ? kRayNone : kRayLeftOut));
            }
        }
    }
    [loop] for (uint k = 0u; k < (both ? 2u : 1u); ++k) {  // (a loop: the pass holds one copy of the ray)
        const uint2 at = k == 0u ? px : other;
        if (at.x < width && at.y < height) {
            const MirrorRay ray = mirror_ray(at);
            RtRayHit hit = rt_ray_none(kRayNone);
            [branch] if (ray.cast_) {
                const bool met = rt_closest(ray.from, ray.dir, kReflectReach, kMaskSeen, hit.item, hit.triangle_, hit.where_, hit.far_);
                hit.kind = met ? kRayThing : kRayOpen;
            }
            g_hits[at] = rt_hit_pack(hit);
        }
    }
}
