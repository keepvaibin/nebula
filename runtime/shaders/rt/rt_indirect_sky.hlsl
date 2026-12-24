// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The sky's light on Low: traced ambient occlusion and no bounce. One ray a pixel within kSkyReach, at the pixels the checkerboard gives one
// (rt_indirect_ray.hlsli gi_pixel): what stands in its way hides the sky, open sky is the lighting sky's mean. No hit is read, no reservoir kept.
// Writes I raw as rt_indirect.hlsl does: rgb the light, a the way to what hides the sky (kNoOccluder open sky; -1 no ray this frame, or a pixel that takes
// no light).
// Pass constants: rt_indirect_ray.hlsli's g_pass.z bits 3 and 5; bit 2 the host reads the dome's counts (rt_dome_read); g_pass.w the shading frame's
// first byte in t4.
#include "rt_shade.hlsli"
#include "rt_indirect_ray.hlsli"

RT_FORMAT(rgba16f) RWTexture2D<float4> g_raw : register(u0);

static const float kSkyReach = 800.0f;

[numthreads(8, 8, 1)]
void main(uint3 thread : SV_DispatchThreadID) {
    uint width, height;
    g_raw.GetDimensions(width, height);
    if ((g_pass.z & 4u) != 0u && all(thread.xy < uint2(64u, 64u))) {
        rt_shade_begin(g_pass.w);
        rt_count_dome_directions(thread.xy);  // the dome's mean, the stage's, not the view's
    }
    const int2 size = int2(width, height), pixel = gi_pixel(thread.xy, 0u);
    [loop] for (uint k = 1u; k < gi_every(); ++k) {
        const int2 other = gi_pixel(thread.xy, k);
        if (all(other < size)) {
            g_raw[uint2(other)] = float4(0.0f, 0.0f, 0.0f, -1.0f);
        }
    }
    if (any(pixel >= size)) {
        return;
    }
    const GiRay ray = gi_ray(pixel, size, false);
    float4 light = float4(1.0f, 1.0f, 1.0f, -1.0f);
    [branch] if (ray.lit) {
        uint item, triangle_;
        float2 where_;
        float far_;
        const bool hit = rt_closest(ray.from, ray.dir, kSkyReach, kMaskSeen, item, triangle_, where_, far_);
        light = hit ? float4(0.0f, 0.0f, 0.0f, min(far_, kNoOccluder)) : float4(rt_sky_mean(), kNoOccluder);
    }
    g_raw[uint2(pixel)] = rt_finite(light);
}
