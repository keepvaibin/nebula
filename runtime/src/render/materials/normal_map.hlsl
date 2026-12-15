// SPDX-License-Identifier: GPL-3.0-only
// NormalMapBase (Game/MapObj/NormalMapBase.cpp drawSetting, setStageForObject, drawMaterialSetting): a normal-mapped
// shape lit through light A's ramp. The normal map's normal (texture 0, coordinate 0; 8-bit, less 128 in x, y and z)
// through the matrix the two light directions make is how far, in the ramp's texels, its point is from the ramp's
// centre (texel 128); the ramp there gives light A's level and its alpha (ramp_at). Channel 0 (clamped diffuse, the
// colour mask's lights) and its alpha (signed diffuse, the alpha mask's lights) light it; the shape's texture (texture 2,
// coordinate 2) mixes C1 toward the lit colour, plus C0; the back-light mode picks how they end. Each step clamped:
//   lit A = light A x raster (A: 0, 1 or the ramp; raster: channel 0 or 1 in mode 4); its alpha the ramp's
//   lit = lit A + light B x raster (B: 0, 1 or the ramp's alpha); back = A0 + K (1 - (channel alpha or the ramp's))
//   mixed = C0 + lerp(C1, lit, texture 2) (modes 2 and 3: back in place of C0; 4 and 7: lit; 5: texture 2)
//   modes 0-2, doubled: 0 mixed + back, 1 mixed x back, 2 C0 + lit x mixed
// Mode 6 is channel 0 alone. K is the alpha the program gives (1). The alpha is not written (the draw's alpha update is
// off).
struct MaterialConstants {
    float4 mat0;     // channel 0's material colour (rgb) and its alpha channel's (a), 0-1
    float4 amb0;     // and its ambient colour
    float4 reg0;     // C0 (rgb), A0 (a)
    float4 reg1;     // C1
    float4 ind0;     // the indirect matrix's rows (xyz)
    float4 ind1;
    float4 params;   // x: the colour lights' mask, y: the alpha lights', z: sources (bit 0 the material colour from the
                     // vertex, bit 1 the ambient), w: the back-light mode
    float4 params2;  // x: light A (0 none, 1 one, 2 the ramp), y: light B (0 none, 1 one, 2 the ramp's alpha),
                     // z: 1 the raster is one (mode 4), w: 1 the back light's alpha from the ramp
    float4 params3;  // x: 1 coordinate 0 through matrix 0 (the BTK), else the vertex's; y: K; z, w: the ramp's low and high
                     // levels (0-255)
    float4 ramp;     // x, y: the ambient and material levels the ramp runs between (0-255); z: its curve (0 linear, 1
                     // squared, 2 square root, else none); w: bit 0 sampled nearest, bit 1 no alpha
    float4 coord[9];  // texture matrices, three rows each (coordinates 0 and 2)
};

#define NATIVE_COORDS 2
#include "native_material.hlsli"

float2 normal_map_coord(NativeVertex v, uint i) {
    const float4 c = float4(v.uv[0], 1.0, 1.0);
    return float2(dot(c, material.coord[3u * i]), dot(c, material.coord[3u * i + 1u]));
}

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    const uint nq = v.pn_row;
    const float3 nt = float3(dot(native_normal_row(nq).xyz, v.nrm), dot(native_normal_row(nq + 1u).xyz, v.nrm),
                             dot(native_normal_row(nq + 2u).xyz, v.nrm));
    const float3 nrm = dot(nt, nt) > 0.0 ? normalize(nt) : nt;
    const uint maskColor = uint(material.params.x);
    const uint maskAlpha = uint(material.params.y);
    const uint src = uint(material.params.z);
    float3 litColor = float3(0.0, 0.0, 0.0);
    float litAlpha = 0.0;
    for (uint n = 0u; n < min(native_light_count(), 8u); ++n) {
        if (((maskColor >> n) & 1u) != 0u) {
            litColor += channel_light(n, 2u, 2u, v.eye, nrm).rgb;
        }
        if (((maskAlpha >> n) & 1u) != 0u) {
            litAlpha += channel_light(n, 2u, 1u, v.eye, nrm).a;
        }
    }
    const float3 mat = (src & 1u) != 0u ? v.color0.rgb : material.mat0.rgb;
    const float3 amb = (src & 2u) != 0u ? v.color0.rgb : material.amb0.rgb;
    o.color = float4(mat * saturate((amb * 255.0 + litColor) / 255.0),
                     material.mat0.a * saturate((material.amb0.a * 255.0 + litAlpha) / 255.0));
    o.uv[0] = float4(material.params3.x != 0.0 ? normal_map_coord(v, 0u) : v.uv[0], 0.0, 0.0);
    o.uv[1] = float4(normal_map_coord(v, 2u), 0.0, 0.0);
}

float3 normal_map_select(float s, float3 x) {
    return s == 0.0 ? float3(0.0, 0.0, 0.0) : s == 1.0 ? float3(1.0, 1.0, 1.0) : x;
}

// Light A's ramp (P-190), where the game made a 256 x 256 texture of it at each actor's start. Entry i of the ramp is
// its level between the low and high levels on its curve (0 to 255, whole), taken from the ambient to the material level
// and kept whole, in 255ths. The game wrote both ramps' entries in rows and the texture was read in the console's 4 x 4
// tiles, so texel (x, y) holds colour entry e & 255 and alpha entry (y & ~3) + (e >> 8), e = (x & ~3) * 4 + (y & 3) * 4 +
// (x & 3). (Rows 0 to 3, which the game wrote another way, are never read: the normal moves a point at most 112 texels
// from the centre.)
float ramp_entry(uint i) {
    const float low = material.params3.z;
    const float high = material.params3.w;
    const float v = float(i);
    float level = 255.0;
    if (v < low) {
        level = 0.0;
    } else if (v < high) {
        const float rate = 1.0 - (high - v) / (high - low);
        const float curve = material.ramp.z;
        level = curve == 0.0 ? trunc(255.0 * rate) : curve == 1.0 ? trunc(255.0 * (rate * rate))
              : curve == 2.0 ? trunc(255.0 * sqrt(rate)) : v;
    }
    const float ambient = material.ramp.x;
    return trunc(ambient + level / 255.0 * (material.ramp.y - ambient)) / 255.0;
}

float2 ramp_texel(int2 at) {
    const uint2 t = uint2(clamp(at, int2(0, 0), int2(255, 255)));
    const uint e = (t.x & ~3u) * 4u + (t.y & 3u) * 4u + (t.x & 3u);
    const float alpha = (uint(material.ramp.w) & 2u) != 0u ? 0.0 : ramp_entry((t.y & ~3u) + (e >> 8u));
    return float2(ramp_entry(e & 255u), alpha);
}

// The ramp at `at` (in texels) as the game sampled it: the nearest texel, or between the four about it.
float2 ramp_at(float2 at) {
    float2 ramp;
    if ((uint(material.ramp.w) & 1u) != 0u) {
        ramp = ramp_texel(int2(floor(at)));
    } else {
        const float2 p = at - 0.5;
        const int2 i = int2(floor(p));
        const float2 f = p - floor(p);
        ramp = lerp(lerp(ramp_texel(i), ramp_texel(i + int2(1, 0)), f.x), lerp(ramp_texel(i + int2(0, 1)), ramp_texel(i + int2(1, 1)), f.x),
                    f.y);
    }
    return ramp;
}

float4 material_color(NativeVaryings i) {
    const uint mode = uint(material.params.w);
    const float k = material.params3.y;
    if (mode == 6u) {
        return float4(i.color.rgb, k);
    }
    const float3 ind = round(TEX(0).Sample(SAMP(0), i.uv[0].xy).abg * 255.0) - 128.0;
    const float2 ramp = ramp_at(128.0 + float2(dot(material.ind0.xyz, ind), dot(material.ind1.xyz, ind)));
    const float3 raster = material.params2.z != 0.0 ? float3(1.0, 1.0, 1.0) : i.color.rgb;

    const float3 litA = saturate(normal_map_select(material.params2.x, ramp.xxx) * raster);
    const float3 lit = saturate(litA + normal_map_select(material.params2.y, ramp.yyy) * raster);
    const float back = saturate(material.reg0.a + k * (1.0 - (material.params2.w != 0.0 ? ramp.y : i.color.a)));
    const float3 texel = TEX(2).Sample(SAMP(2), i.uv[1].xy).rgb;
    if (mode == 4u || mode == 7u) {
        return float4(lit, k);
    }
    if (mode == 5u) {
        return float4(texel, k);
    }
    const float3 mixed = saturate((mode == 2u || mode == 3u ? back.xxx : material.reg0.rgb) + lerp(material.reg1.rgb, lit, texel));
    if (mode == 3u) {
        return float4(mixed, k);
    }
    const float3 c = mode == 1u ? back * mixed : mode == 2u ? material.reg0.rgb + lit * mixed : mixed + back;
    return float4(saturate(c * 2.0), k);
}
