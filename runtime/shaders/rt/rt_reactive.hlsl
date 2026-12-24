// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The upscaler's reactive mask where the added light changed: the denoiser's pass over time tells of both signals
// whether they left their histories (rt_denoise_packed.hlsli told_changed); there FSR 3, DLSS and XeSS take this
// frame's colour (0.9: as much as AMD's guide gives a mask), so a flickering or flashing light leaves no trail behind
// it. Run at the scene's end, after the blended draws wrote their alpha into the mask; elsewhere it is left alone.
// A waterfall's or foam's pixel (the second layer's item, class kClassWaterFoam or the old cook's falling water) takes
// kFoamReactive (0.85): its scrolling foam is this frame's, never a trail. g_pass.w bit 1: the
// second layer's item map is bound at t6 (and the items at t1); bit 2: what the denoiser tells (t9);
// bit 3: the outside denoiser leaves the clear layer alone (rt_denoiser.h GuideForm clear_apart): its water and glass take at
// least g_pass_value[0].x, as much as that denoiser asks, for its history holds waves that have no motion to follow.
// Where the signals go out raw (g_more.z bit 2048) the mask is DLSS Ray Reconstruction's bias toward this frame's colour, and that
// colour is one ray a pixel: where it is set the denoiser gives up its history and shows the noise. A lamp's or a reflection's
// change is told there from raw rays, so chance alone set it. So it holds only
// what moves and has no motion to follow, and never the whole of it: foam (kBiasFoam), a blended draw by as much as it hides of what lies behind
// it (kBiasCover: the rest is the ground's own noise; from no alpha up, or thin glitter kept a trail under a step at 0.6), and something that moves in a mirror and was outside the picture the frame before
// (kBiasLost, t10 where g_pass.w bit 6: rt_reflect.hlsl). Metal's denoiser keeps the mask as the other upscalers have it.
// Dispatched by the walk at the scene's end (core/rt_walk.h RtWalk::reactive, RenderCore::rt_reactive).
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_denoise_packed.hlsli"

ByteAddressBuffer g_items : register(t1);      // the item table (rt_common.hlsli's)
Texture2D<uint2> g_item_map : register(t6);    // the second layer's items, from 1
static const uint kReactiveClassFoam = 10u;    // rt_common.hlsli kClassWaterFoam
static const float kReactiveFoam = 0.85f;      // rt_common.hlsli kFoamReactive

Texture2D<uint2> g_told : register(t9);  // RtRes::DenoiseNoise
#if !defined(NEBULA_METAL)
Texture2D<float4> g_reflect_hit_info : register(t10);  // xy the motion of what a mirror shows, z 1 where it moves itself; g_pass.w 64
static const float kBiasFoam = 0.6f, kBiasCover = 0.5f, kBiasLost = 0.5f;  // of 1, no history at all
static const float kCoverWhole = 0.9f;  // the most a blended draw's alpha comes to (program.hlsli)
#endif
RT_FORMAT(r16f) RWTexture2D<float> g_reactive : register(u7);  // the renderer's reactive mask (vk::kReactiveFormat on Vulkan)

// Whether the clear layer's item at a pixel (from 1) is foam or falling water.
bool reactive_falls(uint item) {
    const uint at = g_at.x + (item - 1u) * kItemBytes;
    const uint look = g_items.Load(at + 44u);
    return (look & 255u) == kReactiveClassFoam || ((g_items.Load(at + 60u) >> 12u & 255u) == 33u && (look >> 16u & 255u) == 8u);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_reactive.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
#if !defined(NEBULA_METAL)
    if ((g_more.z & 2048u) != 0u) {
        // Read as well as written: only the adapters DLSS Ray Reconstruction runs on come here, and they read this format.
        float bias = kBiasCover * saturate(g_reactive[id.xy] / kCoverWhole);
        const uint falls = (g_pass.w & 2u) != 0u ? g_item_map.Load(int3(id.xy, 0)).x : 0u;
        if (falls != 0u && reactive_falls(falls)) {
            bias = kBiasFoam;
        }
        if ((g_pass.w & 64u) != 0u) {
            const float4 met = g_reflect_hit_info.Load(int3(id.xy, 0));
            const float2 was = float2(id.xy) + 0.5f + met.xy;
            if (met.z > 0.5f && (any(was < g_viewport.xy) || any(was >= g_viewport.xy + g_viewport.zw))) {
                bias = max(bias, kBiasLost * saturate(met.w));
            }
        }
        g_reactive[id.xy] = bias;
        return;
    }
#endif
    if ((g_pass.w & 4u) != 0u && told_changed(g_told.Load(int3(id.xy, 0)))) {
        g_reactive[id.xy] = 0.9f;
    } else if ((g_pass.w & (2u | 8u)) != 0u) {
        const uint item = g_item_map.Load(int3(id.xy, 0)).x;
        if (item != 0u) {
            if ((g_pass.w & 2u) != 0u && reactive_falls(item)) {
                g_reactive[id.xy] = kReactiveFoam;
            } else if ((g_pass.w & 8u) != 0u) {
#if defined(NEBULA_METAL)
                // Over what the blended draws wrote, the larger. Only Metal's denoiser asks for this, and a load from this mask's
                // format is not every Direct3D 12 device's.
                g_reactive[id.xy] = max(g_reactive[id.xy], g_pass_value[0].x);
#else
                g_reactive[id.xy] = g_pass_value[0].x;
#endif
            }
        }
    }
}
