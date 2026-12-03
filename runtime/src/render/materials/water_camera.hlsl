// SPDX-License-Identifier: GPL-3.0-only
// WaterCameraFilter (Game/Screen/WaterCameraFilter.cpp): under water, the screen behind (texture 1, coordinate 1)
// warped by the filter texture (texture 0, coordinate 0 turned by the filter's matrix; its alpha and blue signed about
// 128, read in float) and darkened by the water's colour, blended here by the filter's alpha (no change where it is zero).
struct MaterialConstants {
    float4 water;          // the water's colour (rgb), subtracted from the screen's, and the filter's alpha (a)
    float4 filter_row[2];  // coordinate 0 -> the filter texture's s and t (the wave's turn about the middle)
    float4 warp;           // xy: the warp per indirect step, a share of the picture (0.05 authored texels)
};

#define NATIVE_COORDS 2
#include "native_material.hlsli"

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    const float4 c = float4(v.uv[0], 1.0, 1.0);
    o.uv[0] = float4(dot(material.filter_row[0], c), dot(material.filter_row[1], c), v.uv[1]);
}

float4 material_color(NativeVaryings i) {
    const float4 frame = TEX(1).Sample(SAMP(1), i.uv[0].zw);
    const float2 step = TEX(0).Sample(SAMP(0), i.uv[0].xy).ab * 255.0 - 128.0;
    const float3 screen = TEX(1).Sample(SAMP(1), i.uv[0].zw + step * material.warp.xy).rgb;
    // Opaque over the taken frame: its own blend by the filter's alpha, the frame's alpha kept. The clamp stays: a
    // screen colour under the water's colour goes below 0, and the blend would carry that into the result.
    return float4(lerp(frame.rgb, saturate(screen - material.water.rgb), material.water.a), frame.a);
}
