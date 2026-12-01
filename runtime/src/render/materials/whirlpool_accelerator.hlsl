// SPDX-License-Identifier: GPL-3.0-only
// WhirlPoolAccelerator (Game/Map/WhirlPoolAccelerator.cpp): the stream's colour from one colour toward another by
// its texture (0), at the vertex alpha; drawn where that alpha is above zero.
struct MaterialConstants {
    float4 low;   // the colour where the texture is black (rgb)
    float4 high;  // and where it is white (rgb)
    // Band draws (R4.2): the points' records are written once; the scroll and the spiral are values.
    float4 spiral;  // x, y: the s and t scroll; z: the spiral's turn (degrees); w: its radius
};

#define NATIVE_COORDS 1
#define NATIVE_BAND_OFFSET 1
#include "native_material.hlsli"

// Point `index`'s place on the spiral: its turn and 25 degrees a point about y, at the radius.
float3 material_band_offset(float index) {
    const float turn = radians(material.spiral.z + 25.0 * index);
    return float3(sin(turn), 0.0, cos(turn)) * material.spiral.w;
}

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.color = v.color0;
    const bool band = (draw_flags & 4u) != 0u;
    o.uv[0] = float4(v.uv[0] + (band ? material.spiral.xy : float2(0.0, 0.0)), 1.0, 0.0);
}

float4 material_color(NativeVaryings i) {
    if (i.color.a <= 0.0) {
        discard;
    }
    const float3 t = TEX(0).Sample(SAMP(0), i.uv[0].xy).rgb;
    return float4(lerp(material.low.rgb, material.high.rgb, t), i.color.a);
}
