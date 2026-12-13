// SPDX-License-Identifier: GPL-3.0-only
// The filters' one rule for which pixels are the pixel's own surface (the guides rt_surface.hlsl writes: r the distance,
// g and b the item, a the packed normal). The same item is not enough: a panel's 45-degree silver bevel is the same item
// as its top face, and with the item alone every filter over time and space took the top face's red rail light onto
// the bevel (RTAAA-050). A tap is the pixel's surface where it is the same item and faces within kRtSameFacing of the
// pixel's normal, and, over time, stood at the distance the pixel stood then; the frame before's normal is compared in
// the frame before's eye space (g_before's turn). Needs rt_bindings.hlsli and rt_frame.hlsli before it.
// kRtSameFacing is the packed normal's own limit, not a taste: the guide's normal is 5:5 bits on the octahedral map
// (rt_pack_normal), whose largest step between neighbouring cells (a diagonal at the map's folds) is 15.55 degrees, so
// two pixels of one flat face can read normals one such step apart and a cut tighter than cos 15.55 = 0.9634 would split
// them. 0.96 (16.3 degrees) is the tightest that never does; the 0.90 (26 degrees) it replaces took taps from a visibly
// different part of a curve (audit 05 S7). compile_rt_shaders.py gate recomputes the step and refuses any other value.
// A tighter cut needs a finer normal in the guide (outside this file: rt_pack_normal and the guide's format).
#ifndef NEBULA_RT_SAME_SURFACE_HLSLI
#define NEBULA_RT_SAME_SURFACE_HLSLI

static const float kRtSameFacing = 0.96f;

// A normal of this frame's eye space in the frame before's (g_before: the frame before's eye from this frame's).
float3 rt_normal_before(float3 n) {
    return normalize(float3(dot(g_before[0].xyz, n), dot(g_before[1].xyz, n), dot(g_before[2].xyz, n)));
}

// A tap of this frame (`near`) on the pixel's surface (`guide`): the same item, facing the same way.
bool rt_same_surface_now(float4 guide, float4 near) {
    return near.a != 0.0f && near.g == guide.g && near.b == guide.b &&
           dot(rt_unpack_normal(near.a), rt_unpack_normal(guide.a)) >= kRtSameFacing;
}

// A tap of the frame before (`before`) on the pixel's surface: the same item, at `away` (the pixel's distance then)
// within 2 % and a unit, its normal within kRtSameFacing of the pixel's carried into the frame before's eye.
bool rt_same_surface_before(float4 guide, float4 before, float away) {
    return before.a != 0.0f && before.g == guide.g && before.b == guide.b && abs(before.r - away) < 0.02f * away + 1.0f &&
           dot(rt_unpack_normal(before.a), rt_normal_before(rt_unpack_normal(guide.a))) >= kRtSameFacing;
}

#endif
