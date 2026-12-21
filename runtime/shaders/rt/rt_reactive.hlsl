// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The upscaler's reactive mask where the added light changed: rt_lights_time.hlsl puts in its moments' a
// whether the filtered light moved by more than a quarter from its history; there FSR 3, DLSS and XeSS take this
// frame's colour (0.9: as much as AMD's guide gives a mask), so a flickering or flashing light leaves no trail behind
// it. Run at the scene's end, after the blended draws wrote their alpha into the mask; elsewhere it is left alone.
// A waterfall's or foam's pixel (the second layer's item, class kClassWaterFoam or the old cook's falling water) takes
// kFoamReactive (0.85): its scrolling foam is this frame's, never a trail. g_pass.w bit 0: the reflections' change is
// bound (t10); bit 1: the second layer's item map is bound at t6 (and the items at t1); bit 2: the lamps' moments (t9);
// bit 3: the outside denoiser leaves the clear layer alone (rt_denoiser.h GuideForm clear_apart): its water and glass take at
// least g_pass_value[0].x, as much as that denoiser asks, for its history holds waves that have no motion to follow.
// Dispatched by the walk at the scene's end (core/rt_walk.h RtWalk::reactive, RenderCore::rt_reactive).
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"

ByteAddressBuffer g_items : register(t1);      // the item table (rt_common.hlsli's)
Texture2D<uint2> g_item_map : register(t6);    // the second layer's items, from 1
static const uint kReactiveClassFoam = 10u;    // rt_common.hlsli kClassWaterFoam
static const float kReactiveFoam = 0.85f;      // rt_common.hlsli kFoamReactive

Texture2D<float4> g_lights_moments : register(t9);  // this frame's moments of the added light: a below 0: it changed
Texture2D<float> g_reflect_moved : register(t10);    // 1 where the reflections changed (rt_reflect_time.hlsl); g_pass.w 1
RT_FORMAT(r16f) RWTexture2D<float> g_reactive : register(u7);  // the renderer's reactive mask (vk::kReactiveFormat on Vulkan)

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_reactive.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const bool lamps_changed = (g_pass.w & 4u) != 0u && g_lights_moments.Load(int3(id.xy, 0)).a < 0.0f;
    if (lamps_changed || ((g_pass.w & 1u) != 0u && g_reflect_moved.Load(int3(id.xy, 0)) > 0.5f)) {
        g_reactive[id.xy] = 0.9f;
    } else if ((g_pass.w & (2u | 8u)) != 0u) {
        const uint item = g_item_map.Load(int3(id.xy, 0)).x;
        if (item != 0u) {
            const uint at = g_at.x + (item - 1u) * kItemBytes;
            const uint look = g_items.Load(at + 44u);
            const bool fall = (look & 255u) == kReactiveClassFoam ||
                              ((g_items.Load(at + 60u) >> 12u & 255u) == 33u && (look >> 16u & 255u) == 8u);
            if (fall && (g_pass.w & 2u) != 0u) {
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
