// SPDX-License-Identifier: GPL-3.0-only
// TDDraw's draw mode 0 (Game/Util/DirectDraw.cpp): the vertex colour; drawn where its alpha is above a reference
// (compared in float).
struct MaterialConstants {
    float4 params;  // x: the alpha reference (0-255; drawn where the alpha is above it), -1 always drawn
};

#define NATIVE_COORDS 1
#include "native_material.hlsli"

#if !NATIVE_OWN_VERTEX
void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.color = v.color0;
}
#endif

float4 material_color(NativeVaryings i) {
    if (i.color.a <= material.params.x / 255.0) {
        discard;
    }
    return i.color;
}
