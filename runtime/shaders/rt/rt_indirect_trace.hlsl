// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The bounce light's rays, cast and nothing else: what each meets first (rt_indirect_ray.hlsli gi_ray; rt_shade.hlsli rt_gather: a thing within the
// reach, else the sky's dome where no picture of the sky is drawn), left in four words for the pass that lights it (rt_indirect.hlsl;
// rt_hit_record.hlsli has why). Medium and up: Low's rays look for the open sky alone and need no second pass (rt_indirect_sky.hlsl).
// A record lies at the thread that cast it, not at its pixel: of the checkerboard's pixels one in two or four has a ray, and theirs lie side by side.
// Pass constants: rt_indirect_ray.hlsli's.
#include "rt_shade.hlsli"
#include "rt_indirect_ray.hlsli"

RT_FORMAT(rgba32ui) RWTexture2D<uint4> g_hits : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 thread : SV_DispatchThreadID) {
    uint width, height;
    g_hits.GetDimensions(width, height);
    if (thread.x >= width || thread.y >= height) {
        return;
    }
    const int2 size = int2(width, height), pixel = gi_pixel(thread.xy, 0u);
    RtRayHit hit = rt_ray_none(kRayNone);
    [branch] if (all(pixel < size)) {
        const GiRay ray = gi_ray(pixel, size, (g_pass.z & 1u) != 0u);
        [branch] if (ray.lit) {
            const uint met = rt_gather(ray.from, ray.dir, hit.item, hit.triangle_, hit.where_, hit.far_);
            hit.kind = met == 2u ? kRayThing : met == 1u ? kRayDome : kRayOpen;
        }
    }
    g_hits[thread.xy] = rt_hit_pack(hit);
}
