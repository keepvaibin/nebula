// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The light on what the screen shows where another denoiser takes the signals raw (rt_walk.h RtPlan::raw): the lamps' and the bounce's in one, as
// this frame's rays have it. The next frame's rays that meet a thing this one showed take it from here (rt_shade.hlsli rt_screen_cache_before), and
// so do this frame's through glass and water (rt_transmit.hlsl). Where the built-in denoiser runs, its own memory is that picture.
// Of this frame alone, no mean over frames: the denoiser that follows averages over time, and light it has met before is a pattern to it, not grain.
// A pixel the checkerboards left out (a under 0) takes the mean of those about it on its own surface that have a ray. A lone ray far brighter than
// all about it is spread over them (rt_lone): met by a bounce ray it would stand in that ray's reservoir for a third of a second.
// Writes the light in the form of the denoiser's short memory (rt_denoise_packed.hlsli denoise_short), so one read serves both; kNoLight where there is
// none (the sky, a surface that shows itself, no ray about): a hit there asks the light cache.
// Pass constants: g_pass.w bit 0 the lamps' rays ran, bit 1 the bounce's (else the open sky's mean stands for it, as on the picture).
#include "rt_denoise_common.hlsli"

Texture2D<float4> g_lamps : register(t9);    // rgb D, a its way; -1 no ray this frame
Texture2D<float4> g_bounce : register(t10);  // rgb I, a its way; -1 no ray this frame
Texture2D<float4> g_guide : register(t11);
RT_FORMAT(rg32ui) RWTexture2D<uint2> g_seen : register(u0);

// One signal's light at the middle of nine pixels, `on` those of its surface; false where none of them has a ray.
bool seen_of(Texture2D<float4> rays, int2 pixel, bool on[9], out float3 light) {
    float3 own = float3(0.0f, 0.0f, 0.0f), sum = float3(0.0f, 0.0f, 0.0f);
    float first = 0.0f, square = 0.0f, top = 0.0f, count = 0.0f;
    bool has = false;
    [unroll] for (int k = 0; k < 9; ++k) {
        [branch] if (on[k]) {
            const float4 ray = rays.Load(int3(pixel + int2(k % 3 - 1, k / 3 - 1), 0));
            if (ray.a >= 0.0f) {
                const float3 brought = max(ray.rgb, 0.0f);
                const float seen = rt_perceived(rt_ycocg_luma(brought));
                sum += brought;
                first += seen;
                square += seen * seen;
                top = max(top, seen);
                count += 1.0f;
                if (k == 4) {
                    own = brought;
                    has = true;
                }
            }
        }
    }
    const float3 mean = sum / max(count, 1.0f);
    light = has ? lerp(own, mean, rt_lone(top, first, square, count)) : mean;
    return count > 0.0f;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_seen.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy), size = int2(width, height);
    const float4 guide = g_guide.Load(int3(pixel, 0));
    uint2 seen = uint2(kNoLight, 0u);
    [branch] if (guide.a != 0.0f) {
        bool on[9];
        [unroll] for (int k = 0; k < 9; ++k) {
            const int2 at = pixel + int2(k % 3 - 1, k / 3 - 1);
            on[k] = k == 4 || (all(at >= 0) && all(at < size) && rt_same_surface_now(guide, g_guide.Load(int3(at, 0))));
        }
        float3 lamps = float3(0.0f, 0.0f, 0.0f), bounce = max(g_sky_light.rgb, 0.0f);
        const bool lit = (g_pass.w & 1u) == 0u || seen_of(g_lamps, pixel, on, lamps);
        const bool about = (g_pass.w & 2u) == 0u || seen_of(g_bounce, pixel, on, bounce);
        if (lit && about) {
            seen = denoise_short(denoise_packed(lamps + bounce), 0.0f, 0.0f);
        }
    }
    g_seen[id.xy] = seen;
}
