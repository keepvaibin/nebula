// SPDX-License-Identifier: GPL-3.0-only
// ShadowSurfaceOval (Game/LiveActor/ShadowSurfaceOval.cpp): its sphere flattened onto the surface, drawn once in its colour
// with the edge's fade in the program (R4.3). The old draw stacked the oval at scales 1, 0.9 and 0.81, each layer's alpha
// over the last (three layers inside 0.81 of the rim, two to 0.9, one to the rim); here the layers fall smoothly from
// three at 0.81 to one at the rim, the alpha 1 - (1 - a)^layers. A fragment's place on the oval is its point on the sphere
// with the direction the flattening collapses taken out (model space), over the sphere's radius.
struct MaterialConstants {
    float4 color;   // rgba, 0-1
    float4 kernel;  // xyz: the model-space direction the flattening collapses (unit length)
};

#define NATIVE_COORDS 1
#include "native_material.hlsli"

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.color = float4(1.0, 1.0, 1.0, 1.0);
    const float3 across = v.pos - material.kernel.xyz * dot(v.pos, material.kernel.xyz);
    o.uv[0] = float4(across, length(v.pos));
}

float4 material_color(NativeVaryings i) {
    const float place = length(i.uv[0].xyz) / max(i.uv[0].w, 1.0e-6);
    const float layers = 1.0 + 2.0 * saturate((1.0 - place) / (1.0 - 0.81));
    return float4(material.color.rgb, 1.0 - pow(saturate(1.0 - material.color.a), layers));
}
