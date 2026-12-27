// SPDX-License-Identifier: GPL-3.0-only
// Texture 0's colour at the first coordinate, at a constant alpha (FullScreenBlur's layers). The colour stage reads the
// alpha from the material itself: FullScreenBlur's quads are shapes (shape_instances.hlsl), whose vertex stage carries the
// shape's own colour and never runs the one below.
struct MaterialConstants {
    float4 color;  // a: the alpha (0-1)
};

#define NATIVE_COORDS 1
#include "native_material.hlsli"

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.uv[0] = float4(v.uv[0], 1.0, 0.0);
}

float4 material_color(NativeVaryings i) {
    return float4(TEX(0).Sample(SAMP(0), i.uv[0].xy).rgb, material.color.a);
}
