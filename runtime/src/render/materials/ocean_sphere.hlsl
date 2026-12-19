// SPDX-License-Identifier: GPL-3.0-only
// OceanSphere's surface (Game/Map/OceanSphere.cpp loadMaterialFace): the water texture (0) at the first coordinate
// tinted by a colour, times the same texture at the second coordinate, doubled; where its red is within half a step of
// the highlight level, the highlight colour added (unclamped); then from the deep colour toward the shallow one by
// that result's low eight bits (the register wrap, low8: the highlight takes the sum past 1, and the game's art wraps
// it); alpha the deep colour's.
struct MaterialConstants {
    float4 highlight;  // rgb added where the red is at a (the level)
    float4 deep;       // rgb, and the surface's alpha
    float4 shallow;    // rgb
    float4 tint;       // rgb
    float4 scroll;     // the texture's two scrolls (xy, zw), running sums the renderer blends between two steps
};

#define NATIVE_COORDS 2
#include "native_material.hlsli"

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.color = float4(1.0, 1.0, 1.0, 1.0);
    o.uv[0] = float4(v.uv[0] + material.scroll.xy, v.uv[1] + material.scroll.zw);
}

float4 material_color(NativeVaryings i) {
    const float3 t0 = TEX(0).Sample(SAMP(0), i.uv[0].xy).rgb;
    const float3 t1 = TEX(0).Sample(SAMP(0), i.uv[0].zw).rgb;
    // The doubled product goes to 2, and the highlight band reads the clamped value: this clamp stays (the tint is 0-1,
    // so the tinted texture alone stays in 0-1).
    const float3 base = saturate(t1 * (t0 * material.tint.rgb) * 2.0);
    const float3 shade = base + material.highlight.rgb * level_line(base.r, material.highlight.a);
    return float4(lerp(material.deep.rgb, material.shallow.rgb, low8(shade)), material.deep.a);
}
