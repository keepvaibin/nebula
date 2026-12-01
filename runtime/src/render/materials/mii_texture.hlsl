// SPDX-License-Identifier: GPL-3.0-only
// A Mii's face texture parts (Game/Mii/MiiFaceTexture.cpp makeFaceTexture: the eyes, eyebrows, mouth, mustache and mole drawn
// into the face texture), texture 0 at the quad's coordinates:
//   form (params.x): 0 the colour c0 at the texture's alpha (mole, eyebrows, mustache); 1 the mouth, c0 red + c1 green
//   + blue (swap tables R, G, B); 2 the eye, c0 red + c1 blue + green (the channels' swap a swizzle). Alpha the
//   texture's; drawn where above zero. The sum's terms are 0 or more, so its one clamp (native_ps) is what the stages'
//   chain of clamps gave.
struct MaterialConstants {
    float4 c0;      // colour register 0 (rgba, 0-1)
    float4 c1;      // colour register 1
    float4 params;  // x the form
};

#define NATIVE_COORDS 1
#include "native_material.hlsli"

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.color = v.color0;
    o.uv[0] = float4(v.uv[0], 1.0, 0.0);
}

float4 material_color(NativeVaryings i) {
    const float4 t = TEX(0).Sample(SAMP(0), i.uv[0].xy);
    if (t.a <= 0.0) {
        discard;
    }
    const uint form = uint(material.params.x);
    if (form == 0u) {
        return float4(material.c0.rgb, t.a);
    }
    const float3 s = form == 1u ? t.rgb : t.rbg;
    return float4(material.c0.rgb * s.r + material.c1.rgb * s.g + s.b, t.a);
}
