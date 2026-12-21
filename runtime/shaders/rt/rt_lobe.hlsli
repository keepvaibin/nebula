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

// `own` S.material's roughness there.
float rt_lobe_rough(int2 pixel, float own) {
    const uint item = g_item_map.Load(int3(pixel, 0)).x;
    const uint named = item != 0u ? g_items.Load(g_at.x + (item - 1u) * kItemBytes + 72u) : 0u;
    if ((named & 0x80000000u) == 0u) {
        return own;  // no record: no coat
    }
    const uint coat = g_items.Load((named & 0x7FFFFFFFu) * 64u + 16u);  // surface_record.hlsli: b.x
    return (coat >> 16u & 255u) != 0u ? min(own, float(coat >> 24u) / 255.0f) : own;
}

// The roughness the blur over space goes by (rt_reflect_space.hlsl): the body's own, where a ray of a rough body is the noise,
// sharp coat or not; `coated` then, the coat's sharp image held by its own light (the pixels' noise, not their lobe).
float rt_lobe_blurred(int2 pixel, float own, out bool coated) {
    coated = own >= 0.05f && rt_lobe_rough(pixel, own) < own;
    return own;
}

// The same where the sharper lobe's roughness is known already (`sharp`: rt_reflect_time.hlsl keeps it with the frames, a half; the
// material's is a byte, so a coat sharper by less than half a step is none).
float rt_lobe_blurred_by(float own, float sharp, out bool coated) {
    coated = own >= 0.05f && sharp < own - 0.5f / 255.0f;
    return own;
}

#endif  // NEBULA_RT_LOBE_HLSLI
