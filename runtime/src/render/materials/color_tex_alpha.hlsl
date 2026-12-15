// SPDX-License-Identifier: GPL-3.0-only
// A colour at a texture's alpha (texture 0, the first coordinate): StarPointerBlur's trail, SnowFloor's layers,
// CollisionShadow's shadow; drawn where the alpha passes a test against a reference. The alpha is compared as it is,
// in float; equal and not equal are a band of half a step (1/255) around the reference. With params.z set the
// coordinate is a projection of the vertex's position (CollisionShadow: the host lerps the three rows between game
// steps, so a generated frame samples where the shadow's centre is at its time). With params.w above 1 one draw stands
// for that many blends of the same quad over itself (SnowFloorTile's layer, P-196): its alpha is 1 - (1 - a)^w, which
// blended once by alpha gives what w blends gave, but for the target's rounding between them.
struct MaterialConstants {
    float4 color;   // rgb
    float4 params;  // x: the alpha reference (0-255, -1 with test 0: always drawn), y: the test (0 above the
                    // reference, 1 equal to it, 2 not equal), z: 1 the coordinate is projected from the position,
                    // w: the blends one draw stands for (0 or 1: one)
    float4 axis_s;  // xyz: the s axis scaled to coordinate units
    float4 axis_t;  // xyz: the t axis scaled to coordinate units
    float4 origin;  // xyz: the point whose coordinate is (0.5, 0.5)
};

#define NATIVE_COORDS 1
#include "native_material.hlsli"

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.color = float4(material.color.rgb, 1.0);
    if (material.params.z != 0.0) {
        const float3 d = v.pos - material.origin.xyz;
        o.uv[0] = float4(0.5 + dot(material.axis_s.xyz, d), 0.5 + dot(material.axis_t.xyz, d), 1.0, 0.0);
    } else {
        o.uv[0] = float4(v.uv[0], 1.0, 0.0);
    }
}

float4 material_color(NativeVaryings i) {
    const float a = TEX(0).Sample(SAMP(0), i.uv[0].xy).a;
    const float reference = material.params.x / 255.0;
    const bool at_reference = abs(a - reference) < 0.5 / 255.0;
    const uint test = uint(material.params.y);
    const bool shown = test == 1u ? at_reference : test == 2u ? !at_reference : a > reference;
    if (!shown) {
        discard;
    }
    return float4(i.color.rgb, material.params.w > 1.0 ? 1.0 - pow(saturate(1.0 - a), material.params.w) : a);
}
