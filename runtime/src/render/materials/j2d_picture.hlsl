// SPDX-License-Identifier: GPL-3.0-only
// A screen picture (Game/Util/DrawUtil.cpp, the layouts' pictures): texture 0's colour (its alpha where the texture has
// one, else 1), each further texture s blended in by the constant colour's and constant alpha's channel for its stage
// (A, B, G for 1-3: the K0/K2 selections 0x20 - 4s, 0x22 - 4s), all at the first coordinate; remapped between black and
// white, times the vertex colour; drawn where the alpha is above 0.
// Read along its edges where it is drawn larger than its texels (picture_edges.hlsli).
struct MaterialConstants {
    float4 konst_color;  // the colour ratios (rgba, 0-1)
    float4 konst_alpha;  // the alpha ratios
    float4 black;
    float4 white;
    float4 params;       // x: the texture count (1-4), y: the textures with alpha (bit s), z: 0, or no picture but the
                         // vertex colour: above 0 outside a circle of radius 1 in a square z radii each way, below it all
};

#define NATIVE_COORDS 1
#include "native_material.hlsli"
#include "picture_edges.hlsli"

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.color = v.color0;
    o.uv[0] = float4(v.uv[0], 1.0, 0.0);
}

// How much of the pixel at `uv` lies outside the circle of radius 1 in a square `reach` radii each way.
float outside_circle(float2 uv, float reach) {
    const float from_edge = length((uv * 2.0 - 1.0) * reach) - 1.0;
    const float pixel = length(float2(ddx(from_edge), ddy(from_edge)));
    return saturate(from_edge / max(pixel, 1e-6) + 0.5);
}

float4 picture_color(NativeVaryings i) {
    const uint count = uint(material.params.x);
    const uint alphas = uint(material.params.y);
    const float2 uv = i.uv[0].xy;
    float4 c = picture_map(0u, uv, (alphas & 1u) != 0u);
    [unroll] for (uint s = 1u; s < 4u; ++s) {
        if (s < count) {
            const float4 ts = picture_map(s, uv, ((alphas >> s) & 1u) != 0u);
            const float kc = s == 1u ? material.konst_color.a : s == 2u ? material.konst_color.b : material.konst_color.g;
            const float ka = s == 1u ? material.konst_alpha.a : s == 2u ? material.konst_alpha.b : material.konst_alpha.g;
            c = saturate(float4(lerp(c.rgb, ts.rgb, kc), lerp(c.a, ts.a, ka)));
        }
    }
    return saturate(lerp(material.black, material.white, c)) * i.color;
}

float4 material_color(NativeVaryings i) {
    float4 c;
    [branch] if (material.params.z != 0.0) {
        const float part = material.params.z > 0.0 ? outside_circle(i.uv[0].xy, material.params.z) : 1.0;
        c = float4(i.color.rgb, i.color.a * part);
    } else {
        c = picture_color(i);
    }
    if (c.a <= 0.0) {
        discard;
    }
    return c;
}
