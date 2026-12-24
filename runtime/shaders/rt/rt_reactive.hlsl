// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The upscaler's reactive mask where the added light changed: the denoiser's pass over time tells how far the light it shows went in
// this frame (rt_denoise_packed.hlsli told_went); by so much FSR 3, DLSS and XeSS take this frame's colour (kReactiveLight, as much as
// AMD's guide gives a mask, for a light that halves or doubles), so a flash leaves no trail behind it and a light that settles keeps the upscaler's
// history. Run at the scene's end, after the blended draws wrote their alpha into the mask: over that, the larger.
// A waterfall's or foam's pixel (the second layer's item, class kClassWaterFoam or the old cook's falling water) takes
// kFoamReactive (0.85): its scrolling foam is this frame's, never a trail. A sea whose waves move takes up to kReactiveSea (0.5), as far as its own memory
// was cut short for them (rt_clear_time.hlsl, t11 where g_pass.w bit 4): the renderer's motion there is the still sheet's, and with no mark the upscaler
// smeared each wave along it; calm water takes none. g_pass.w bit 1: the
// second layer's item map is bound at t6 (and the items at t1); bit 2: what the denoiser tells (t9), of the
// groups it worked at (g_pass.y: rt_surface_groups.hlsli);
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
#include "rt_history.hlsli"
#include "rt_surface_groups.hlsli"

ByteAddressBuffer g_items : register(t1);      // the item table (rt_common.hlsli's)
Texture2D<uint2> g_item_map : register(t6);    // the second layer's items, from 1
static const uint kReactiveClassFoam = 10u;    // rt_common.hlsli kClassWaterFoam
static const float kReactiveFoam = 0.85f;      // rt_common.hlsli kFoamReactive
static const float kReactiveLight = 0.9f, kReactiveSea = 0.5f;

Texture2D<uint> g_told : register(t9);  // RtRes::DenoiseNoise
Texture2D<float4> g_clear_average : register(t11);  // a: the clear layer's memory, 2 n + cover (rt_clear_time.hlsl clear_pack)
#if !defined(NEBULA_METAL)
Texture2D<float4> g_reflect_hit_info : register(t10);  // xy the motion of what a mirror shows, z whether it moves itself (rt_met_moves); g_pass.w 64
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
        float bias = kBiasCover * saturate(g_reactive[id.xy] / kCoverWhole);
        const uint falls = (g_pass.w & 2u) != 0u ? g_item_map.Load(int3(id.xy, 0)).x : 0u;
        if (falls != 0u && reactive_falls(falls)) {
            bias = kBiasFoam;
        }
        if ((g_pass.w & 64u) != 0u) {
            const float4 met = g_reflect_hit_info.Load(int3(id.xy, 0));
            const float2 was = float2(id.xy) + 0.5f + met.xy;
            if (rt_met_moves(met.z) && (any(was < g_viewport.xy) || any(was >= g_viewport.xy + g_viewport.zw))) {
                bias = max(bias, kBiasLost * saturate(met.w));
            }
        }
        g_reactive[id.xy] = bias;
        return;
    }
#endif
    float own = 0.0f;
    [branch] if ((g_pass.w & 4u) != 0u && surface_group(id.xy / 8u)) {
        own = kReactiveLight * told_went(g_told.Load(int3(id.xy, 0)));
    }
    const uint item = (g_pass.w & 2u) != 0u ? g_item_map.Load(int3(id.xy, 0)).x : 0u;
    if (item != 0u) {
        own = max(own, reactive_falls(item) ? kReactiveFoam : (g_pass.w & 8u) != 0u ? g_pass_value[0].x : 0.0f);
        [branch] if ((g_pass.w & 16u) != 0u && (g_items.Load(g_at.x + (item - 1u) * kItemBytes + 44u) & 255u) == kClassWater) {
            const float held = g_clear_average.Load(int3(id.xy, 0)).a, frames = floor(0.5f * held);  // 0: no water shows here
            own = held > 0.0f ? max(own, kReactiveSea * rt_clear_moved(frames, rt_history_scale()) * saturate(held - 2.0f * frames)) : own;
        }
    }
    // (Every device that traces reads the mask's format as well as it writes it: renderer_d3d12.cpp's rt.bindless.)
    if (own > 0.0f) {
        g_reactive[id.xy] = max(g_reactive[id.xy], own);
    }
}
