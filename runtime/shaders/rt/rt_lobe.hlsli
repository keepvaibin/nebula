// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// How sharp the image in a pixel's faces is, for the reflections' filters: the sharper of its own lobe and its coat's. A coat's
// sharp image stands over a rough body's blurred one in the same signal, and filtered as the body's it was smeared.
// Included after rt_bindings.hlsli and rt_frame.hlsli; a pass that takes rt_common.hlsli has its item table and map.
#ifndef NEBULA_RT_LOBE_HLSLI
#define NEBULA_RT_LOBE_HLSLI

#ifndef NEBULA_RT_COMMON_HLSLI
ByteAddressBuffer g_items : register(t1);    // the item table and the surface records after it (rt_common.hlsli's)
Texture2D<uint2> g_item_map : register(t6);  // the pixel's item, from 1, and its triangle
#endif

// The pixel's clear coat, its record's word (surface_record.hlsli: b.x): bits 16-23 how much of one, 24-31 its roughness; 0: none.
uint rt_lobe_coat(int2 pixel) {
    const uint item = g_item_map.Load(int3(pixel, 0)).x;
    const uint named = item != 0u ? g_items.Load(g_at.x + (item - 1u) * kItemBytes + 72u) : 0u;
    const uint coat = (named & 0x80000000u) != 0u ? g_items.Load((named & 0x7FFFFFFFu) * 64u + 16u) : 0u;  // no record: no coat
    return (coat >> 16u & 255u) != 0u ? coat : 0u;
}
// `own` S.material's roughness there.
float rt_lobe_rough(int2 pixel, float own) {
    const uint coat = rt_lobe_coat(pixel);
    return coat != 0u ? min(own, float(coat >> 24u) / 255.0f) : own;
}
// Whether the pixel's own thing changes by itself (rt_frame.hlsli kItemChangesAt).
bool rt_lobe_changes(int2 pixel) {
    const uint item = g_item_map.Load(int3(pixel, 0)).x;
    return item != 0u && (g_items.Load(g_at.x + (item - 1u) * kItemBytes + kItemChangesAt) & kItemChanges) != 0u;
}

#endif  // NEBULA_RT_LOBE_HLSLI
