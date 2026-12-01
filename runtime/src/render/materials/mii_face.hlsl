// SPDX-License-Identifier: GPL-3.0-only
// Mii heads (Game/Mii/MiiHead.cpp Head::drawOpa / drawXlu, and the stages the game adds for its Mii NPCs:
// Game/NPC/MiiFacePartsHolder.cpp draw). Stage 0 is the part's own form; the chain after it is Mii's
// lit stage or the NPC holder's two stages, in the same form. Texture 0 at the part's own coordinates.
//   form (params.x): 0 the constant colour (beard, nose, forehead, hair); 1 the cap, (K + K tex) / 2; 2 the face
//     texture over the faceline colour, lerp(K, tex.rab, tex.g) (swap table N + 1: R, A, B, G, a swizzle); 3 the mask,
//     tex; 4 the nose line, black; 5 the glasses, K tex. Forms 0-2 are opaque (alpha 1: the constant's 8/8), 3-5 take
//     the texture's alpha.
//   chain (params.y): 0 none; 1 Mii's light, colour times the lit channel; 2 the holder's opaque stages; 3 the holder's
//     translucent stages.
//   The lit channel (chains 1-3): the material colour times the ambient plus lights (lights.x the colour channel's
//     mask, lights.y its diffuse function, lights.z its attenuation form; chain 2 also the alpha channel, light 2,
//     signed diffuse).
//   The alpha test (params.z): 0 above 0, 1 not full (alpha within half a step of 1 is not drawn).
//   Colours and textures are 0-1, so a form's colour and a chain's product stay in 0-1; a clamp stays only where a
//   sum or a stage scale can take a value past 1 (the lit sums, the holder's opaque and translucent stages).
struct MaterialConstants {
    float4 kcolor;     // the part's constant colour (rgba, 0-1)
    float4 params;     // x form, y chain, z the alpha test
    float4 mat_color;  // the lit channel's material colour
    float4 amb_color;  // and its ambient colour
    float4 lights;     // x the colour channel's light mask, y its diffuse function, z its attenuation form
};

#define NATIVE_COORDS 1
#define NATIVE_LIT 1
#include "native_material.hlsli"

// The lit channel's colour at a place: the lights the colour mask names over the ambient. The lights' sum is in 0-255
// units (light_term); the channel's clamp stays, several lights add past 1.
float3 mii_light(float3 eye, float3 nrm) {
    const uint mask = uint(material.lights.x);
    const uint diffuse = uint(material.lights.y);
    const uint atten = uint(material.lights.z);
    float3 sum = float3(0.0, 0.0, 0.0);
    for (uint n = 0u; n < min(native_light_count(), 24u); ++n) {
        if ((mask & (1u << n)) != 0u) {
            sum += channel_light(n, atten, diffuse, eye, nrm).rgb;
        }
    }
    return material.mat_color.rgb * saturate(AMBIENT_TERM(material.amb_color.rgb) + sum / 255.0);
}


void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.uv[0] = float4(v.uv[0], 1.0, 0.0);
    o.color = float4(1.0, 1.0, 1.0, 1.0);
    const uint chain = uint(material.params.y);
    if (chain == 0u) {
        return;
    }
    const float3 nrm = native_lit_normal(v);
    o.color.rgb = mii_light(v.eye, nrm);
    if (chain == 2u) {
        o.color.a = material.mat_color.a * saturate(material.amb_color.a + channel_light(2u, 2u, 1u, v.eye, nrm).a / 255.0);
    }
}

float4 material_color(NativeVaryings i) {
    const uint form = uint(material.params.x);
    const float4 t = TEX(0).Sample(SAMP(0), i.uv[0].xy);
    const float3 k = material.kcolor.rgb;
    float3 c;
    float a;
    if (form == 0u) {
        c = k;
        a = 1.0;
    } else if (form == 1u) {
        c = (k + k * t.rgb) * 0.5;
        a = 1.0;
    } else if (form == 2u) {
        c = lerp(k, t.rab, t.g);
        a = 1.0;
    } else if (form == 3u) {
        c = t.rgb;
        a = t.a;
    } else if (form == 4u) {
        c = float3(0.0, 0.0, 0.0);
        a = t.a;
    } else {
        c = k * t.rgb;
        a = t.a;
    }
    const uint chain = uint(material.params.y);
    if (chain == 1u) {
        c = c * i.color.rgb;
    } else if (chain == 2u) {
        // the game's stage 1: colour C0 + lerp(C1, PREV, RASC) with C0 and C1 black; alpha A0 + lerp(A1, 1/4, RASA) with
        // A0 -89 and A1 246. Stage 2: colour (PREV + RASC APREV) x2; alpha the constant 1/4 x2. The alpha term goes below 0
        // for a lit alpha near 1, and the stage clamps it there; the x2 sum goes past 1.
        c = c * i.color.rgb;
        const float a1 = saturate(-89.0 / 255.0 + lerp(246.0 / 255.0, 64.0 / 255.0, i.color.a));
        c = saturate((c + i.color.rgb * a1) * 2.0);
        a = 128.0 / 255.0;
    } else if (chain == 3u) {
        c = saturate(c * i.color.rgb * 2.0);
    }
    if (material.params.z != 0.0 ? abs(a - 1.0) < 0.5 / 255.0 : a <= 0.0) {
        discard;
    }
    return float4(c, a);
}
