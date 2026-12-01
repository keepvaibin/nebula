// SPDX-License-Identifier: GPL-3.0-only
// WhirlPool (Game/MapObj/WhirlPool.cpp): the swirl texture at two scrolls multiplied and halved, a highlight band
// where its red is within half a step of the band's level, over the screen behind warped by the indirect texture (its
// alpha and blue signed about 128, read in float) and tinted; alpha the vertex alpha, drawn where above zero. Textures:
// 0 the swirl, 1 the screen, 2 the indirect warp.
struct MaterialConstants {
    float4 band;           // the band's colour (rgb) and the red level it marks (a)
    float4 tint;           // the screen's tint (rgb)
    float4 screen_row[3];  // object position -> the screen texture's s, t, q
    float4 warp;           // xy: the warp per indirect step, in screen texture coordinates
    // Band draws (R4.2): the points' records are written once; the scrolls and the spiral are values.
    float4 scroll;         // the first and second swirl's s scroll; the first and second's t scroll
    float4 spiral;         // x: the warp's t scroll; y: the spiral's turn (degrees); z: its radius
};

#define NATIVE_COORDS 3
#define NATIVE_BAND_OFFSET 1
#include "native_material.hlsli"

// Point `index`'s place on the spiral: its turn and 25 degrees a point about y, at the radius.
float3 material_band_offset(float index) {
    const float turn = radians(material.spiral.y + 25.0 * index);
    return float3(sin(turn), 0.0, cos(turn)) * material.spiral.z;
}

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.color = v.color0;
    if ((draw_flags & 4u) != 0u) {
        // A band record: s the corner's share of the outline and the point's coordinate, t the point's place down.
        o.uv[0] = float4(v.uv[0].x + material.scroll.x, v.uv[0].y + material.scroll.z, v.uv[0].x + material.scroll.y,
                         v.uv[0].y + material.scroll.w);
        o.uv[1] = float4(v.uv[0].x + material.scroll.x, v.uv[0].y + material.spiral.x, 0.0, 0.0);
    } else {
        o.uv[0] = float4(v.uv[0], v.uv[1]);
        o.uv[1] = float4(v.uv[2], 0.0, 0.0);
    }
    const float4 p = float4(v.pos, 1.0);
    o.uv[2] = float4(dot(material.screen_row[0], p), dot(material.screen_row[1], p), dot(material.screen_row[2], p), 0.0);
}

float4 material_color(NativeVaryings i) {
    if (i.color.a <= 0.0) {
        discard;
    }
    const float3 pattern = TEX(0).Sample(SAMP(0), i.uv[0].xy).rgb * TEX(0).Sample(SAMP(0), i.uv[0].zw).rgb * 0.5;
    const float3 band = material.band.rgb * level_line(pattern.r, material.band.a);
    const float2 step = TEX(2).Sample(SAMP(2), i.uv[1].xy).ab * 255.0 - 128.0;
    const float2 screen = (i.uv[2].z != 0.0 ? i.uv[2].xy / i.uv[2].z : i.uv[2].xy) + step * material.warp.xy;
    // Every term is 0 or more, so the one clamp of the sum (native_ps) is what the stages' chain of clamps gave.
    return float4(pattern + band + TEX(1).Sample(SAMP(1), screen).rgb * material.tint.rgb, i.color.a);
}
