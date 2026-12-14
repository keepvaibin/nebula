// SPDX-License-Identifier: GPL-3.0-only
// WaterPlant (Game/Map/WaterPlant.cpp): the plant texture (0), drawn where its alpha is above 50 (of 255), fogged
// linearly toward the water's blue by the distance from the eye (radial, native_fog) between the fog's start and end.
struct MaterialConstants {
    float4 fog;        // x: start, y: end (distance from the eye)
    float4 fog_color;  // rgb
};

#define NATIVE_COORDS 1
#include "native_material.hlsli"

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.color = float4(1.0, 1.0, 1.0, 1.0);
    o.uv[0] = float4(v.uv[0], 1.0, 0.0);
}

float4 material_color(NativeVaryings i) {
    const float4 t = TEX(0).Sample(SAMP(0), i.uv[0].xy);
    if (t.a <= 50.0 / 255.0) {
        discard;
    }
    // The fog amount is 0 before the start and 1 past the end.
    const float f = saturate((length(i.fog_eye) - material.fog.x) / max(material.fog.y - material.fog.x, 1.0e-6));
    return float4(program_fog(t.rgb, material.fog_color.rgb, f), t.a);
}
