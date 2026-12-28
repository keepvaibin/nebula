// SPDX-License-Identifier: GPL-3.0-only
// Mii heads (Game/Mii/MiiHead.cpp Head::drawOpa / drawXlu, and the stages the game adds for its Mii NPCs:
// Game/NPC/MiiFacePartsHolder.cpp draw). Stage 0 is the part's own form; the chain after it is Mii's
// lit stage or the NPC holder's two stages, in the same form. Texture 0 at the part's own coordinates.
//   form (params.x): 0 the constant colour (beard, nose, forehead, hair); 1 the cap, (K + K tex) / 2; 2 the face
//     texture over the faceline colour, lerp(K, tex.rab, tex.g) (swap table N + 1: R, A, B, G, a swizzle); 3 the mask,
//     the drawn face with its levels (mii_levels.hlsli); 4 the nose line, black; 5 the glasses, K tex. Forms 0-2 are
//     opaque (alpha 1: the constant's 8/8), 3-5 take the texture's alpha.
//   chain (params.y): 0 none; 1 Mii's light, colour times the lit channel; 2 the holder's opaque stages; 3 the holder's
//     translucent stages.
//   The lit channel (chains 1-3), at the pixel, from its own normal: the material colour times the ambient plus lights
//     (lights.x the colour channel's mask, lights.y its diffuse function, lights.z its attenuation form; chain 2 also the
//     alpha channel, light 2, signed diffuse).
//   The alpha test (params.z): 0 above 0, 1 not full (alpha within half a step of 1 is not drawn).
//   Under enhanced lighting and ray tracing (view_flags bits 1 and 3) the part is its substance (params.w): the same
//   lights at the same strength, falling off as the substance scatters them, in linear light, with its own highlights and
//   its reflection of the light from all about:
//     0 skin: light goes on past where it falls, red farthest; a highlight of roughness 0.45 (F0 0.028).
//     1 hair: two highlights across the strands, which run down from the crown: a white one, and one in the hair's colour.
//     2 the cap's cloth: the soft brightening of its threads toward its rim (Estevez and Kulla 2017).
//     3 the drawn face: as skin, its highlight sharper.
//     4 glasses: a clear coat (roughness 0.12), its highlight whole where the lens is thin.
//   A part a mod tints (svc.mii) takes its colour times the tint, moved toward the tint by tint_extra.w, before the light,
//   and tint_extra.rgb after it. A faded part (tint_rgba.a below 0.999) keeps its picture's alpha times that, whatever
//   its chain and alpha test say.
struct MaterialConstants {
    float4 kcolor;     // the part's constant colour (rgba, 0-1)
    float4 params;     // x form, y chain, z the alpha test, w the substance
    float4 mat_color;  // the lit channel's material colour
    float4 amb_color;  // and its ambient colour
    float4 lights;     // x the colour channel's light mask, y its diffuse function, z its attenuation form, w 1: a head the
                       // tracer's scene holds (svc.mii)
    float4 tint_rgba;  // svc.mii: the tint and, below 0.999, the part's opacity; 1, 1, 1, 1 changes nothing
    float4 tint_extra; // rgb added after the light, w how far the colour is the tint itself; 0, 0, 0, 0 changes nothing
};

#define NATIVE_COORDS 1
#define NATIVE_LIT 1
#define NATIVE_BRIGHT 1
#include "native_material.hlsli"
#include "mii_levels.hlsli"

static const uint kSkin = 0u;
static const uint kHair = 1u;
static const uint kCloth = 2u;
static const uint kDrawn = 3u;
static const uint kGlasses = 4u;

// A direction in two numbers and back (octahedron).
float2 way_packed(float3 n) {
    const float2 p = n.xy / max(abs(n.x) + abs(n.y) + abs(n.z), 1.0e-6);
    const float2 sides = float2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
    return n.z >= 0.0 ? p : (1.0 - abs(p.yx)) * sides;
}

float3 way_unpacked(float2 p) {
    float3 n = float3(p, 1.0 - abs(p.x) - abs(p.y));
    const float under = saturate(-n.z);
    n.xy += float2(n.x >= 0.0 ? -under : under, n.y >= 0.0 ? -under : under);
    return normalize(n);
}

// What the pixel takes: color the place in the eye's space and the light set's first row, color1 the normal there, the
// coordinate's z and w the head's up.
void material_vertex(NativeVertex v, inout NativeVaryings o) {
    const uint nq = v.pn_row;
    const float3 up = float3(native_normal_row(nq).y, native_normal_row(nq + 1u).y, native_normal_row(nq + 2u).y);
    o.uv[0] = float4(v.uv[0], way_packed(up));
    o.color = float4(v.eye, float(g_light_base));
    o.color1 = float4(native_lit_normal(v), 0.0);
}

// How far a substance carries light past where it falls: the red, green and blue light's reach (0 none).
float3 mii_reach(uint substance) {
    return substance == kSkin ? float3(0.38, 0.17, 0.10) : substance == kDrawn ? float3(0.20, 0.12, 0.08)
         : substance == kHair ? float3(0.25, 0.25, 0.25) : float3(0.0, 0.0, 0.0);
}

// The colour channel's lights over its ambient. The lights' sum is in 0-255 units (light_term). With `reach` a light goes
// on past the edge of its half of the head by that much: as strong where it falls straight on.
float3 mii_lights(float3 eye, float3 nrm, float3 reach) {
    const uint mask = uint(material.lights.x);
    const uint diffuse = uint(material.lights.y);
    const uint atten = uint(material.lights.z);
    float3 sum = float3(0.0, 0.0, 0.0);
    for (uint n = 0u; n < min(native_light_count(), 8u); ++n) {
        if ((mask & (1u << n)) != 0u) {
            if (diffuse == 2u && atten == 2u && n != kPointLight && any(reach > 0.0)) {
                const float3 whole = channel_light(n, atten, 0u, eye, nrm).rgb;
                float3 way;
                float attn;
                float3 colour;
                enh_light(g_light_base, n, false, eye, way, attn, colour);
                sum += whole * saturate((dot(nrm, way) + reach) / (1.0 + reach));
            } else {
                sum += channel_light(n, atten, diffuse, eye, nrm).rgb;
            }
        }
    }
    return material.amb_color.rgb + sum / 255.0;
}

// The holder's rim: how much of the light chain 2 adds over the part's colour, from the alpha channel lit by light 2.
// The game's stage 1 alpha: A0 + lerp(A1, 1/4, RASA) with A0 -89 and A1 246; it goes below 0 for a lit alpha near 1, and
// the stage clamps it there.
float mii_rim(float3 eye, float3 nrm) {
    const float lit = material.mat_color.a * saturate(material.amb_color.a + channel_light(2u, 2u, 1u, eye, nrm).a / 255.0);
    return saturate(-89.0 / 255.0 + lerp(246.0 / 255.0, 64.0 / 255.0, lit));
}

// The share of the light from all about a substance of `f0` and `rough` reflects (Karis' fit, as enh_sky_reflection).
float mii_reflected(float f0, float rough, float nov) {
    const float4 r = rough * float4(-1.0, -0.0275, -0.572, 0.022) + float4(1.0, 0.0425, 1.04, -0.04);
    const float a004 = min(r.x * r.x, exp2(-9.28 * nov)) * r.x + r.y;
    const float2 ab = float2(-1.04, 1.04) * a004 + r.zw;
    return saturate(f0 * ab.x + ab.y);
}

// A strand highlight: `along` the strand's way moved toward the normal by `shift`.
float mii_strand(float3 along, float3 normal, float3 half_way, float shift, float power) {
    const float c = dot(normalize(along + normal * shift), half_way);
    return smoothstep(-1.0, 0.0, c) * pow(abs(saturate(1.0 - c * c)), 0.5 * power) * (power + 2.0) / (8.0 * 3.14159265);
}

// One light's highlight on the substance, `radiance` its colour in linear light (its irradiance over pi).
float3 mii_highlight(uint substance, EnhShade e, float3 way, float3 up, float3 radiance, float3 colour) {
    const float nol = saturate(dot(e.Nv, way));
    const float3 h = normalize(way + e.V);
    const float fresnel = pow(1.0 - saturate(dot(e.V, h)), 5.0);
    float3 lobe = float3(0.0, 0.0, 0.0);
    if (substance == kHair) {
        // The strands run down the head; at the crown, where the surface faces up, away from the viewer.
        const float3 flat_up = up - e.N * dot(up, e.N);
        const float3 away = float3(0.0, 0.0, -1.0) - e.N * -e.N.z;
        const float3 along = normalize(flat_up + away * 0.1 + 1.0e-4);
        const float white = 0.046 + 0.954 * fresnel;
        lobe = float3(white, white, white) * mii_strand(along, e.N, h, 0.08, 90.0) +
               colour * 0.6 * mii_strand(along, e.N, h, -0.14, 18.0);
    } else if (substance == kCloth) {
        const float noh = saturate(dot(e.Nv, h));
        const float threads = 4.0 / 6.2831853 * (1.0 - noh * noh);  // the sheen's distribution at roughness 0.5
        lobe = sqrt(colour) * 0.35 * threads / (4.0 * max(nol + e.NoV - nol * e.NoV, 0.05));
    } else {
        const float rough = substance == kGlasses ? 0.12 : substance == kDrawn ? 0.35 : 0.45;
        const float f0 = substance == kGlasses ? 0.05 : 0.028;
        const float a2 = min(rough * rough * rough * rough + e.a2_filter, 1.0);
        const float one = enh_ggx(saturate(dot(e.Nv, h)), a2) * enh_vis(nol, e.NoV, sqrt(a2)) * (f0 + (1.0 - f0) * fresnel);
        lobe = float3(one, one, one);
    }
    return radiance * lobe * (nol * kEnhSheen);
}

// The part's colour `c` (0-1) at alpha `a` under the chain's lights as its substance takes them.
float3 mii_substance(uint chain, float3 c, float a, float3 eye, float3 nrm, float3 up) {
    const uint substance = uint(material.params.w);
    const float stage = chain == 1u ? 1.0 : 2.0;
    const EnhShade e = enh_begin(eye, nrm);
    // Lights that add past 1, which the game cuts off there, come near it on a shoulder: the round stays round.
    const float3 level = material.mat_color.rgb * enh_shoulder(max(mii_lights(eye, nrm, mii_reach(substance)), 0.0)) * stage;
    const float rim = chain == 2u ? mii_rim(eye, nrm) : 0.0;
    float3 lit = enh_lin((c + rim) * level);
    if (e.valid) {
        const float rough = substance == kGlasses ? 0.12 : substance == kDrawn ? 0.35 : substance == kSkin ? 0.45 : 0.6;
        const float reflected = mii_reflected(substance == kGlasses ? 0.05 : 0.028, rough, e.NoV);
        const float3 about = enh_lin(material.mat_color.rgb * material.amb_color.rgb * stage) *
                             (1.0 + kEnhHemi * dot(reflect(-e.V, e.Nv), enh_up()));
        float3 over = about * reflected;
        const uint mask = uint(material.lights.x);
        const float3 colour = enh_lin(c);
        for (uint n = 0u; n < min(native_light_count(), 8u); ++n) {
            if ((mask & (1u << n)) != 0u) {
                float3 way;
                float attn;
                float3 light;
                enh_light(g_light_base, n, uint(material.lights.z) == 3u, eye, way, attn, light);
                over += mii_highlight(substance, e, way, up, enh_lin(material.mat_color.rgb * light * stage) * attn, colour);
            }
        }
        // Drawn over what is behind it by its alpha, a thin lens still shows its whole highlight.
        lit = lit * (1.0 - reflected) + over / (substance == kGlasses ? max(a, 0.25) : 1.0);
    }
    return enh_srgb((view_flags & 4u) != 0u ? lit : enh_knee(lit));
}

float4 material_color(NativeVaryings i) {
    const uint form = uint(material.params.x);
    const float2 uv = i.uv[0].xy;
    const float4 t = TEX(0).Sample(SAMP(0), uv);
    const float4 drawn = face_at(uv);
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
        c = drawn.rgb;
        a = drawn.a;
    } else if (form == 4u) {
        c = float3(0.0, 0.0, 0.0);
        a = t.a;
    } else {
        c = k * t.rgb;
        a = t.a;
    }
#if NATIVE_VIS
    // The tracer's form of a part drawn by its picture (RenderCore::rt_solid_pipeline): cut where its rays cut it
    // (rt_mii.h kRtMiiCut), so no pixel past the picture's edge is named.
    if (material.lights.w != 0.0 && form >= 3u && a < 0.5) {
        discard;
    }
#endif
    c = lerp(c * material.tint_rgba.rgb, material.tint_rgba.rgb, material.tint_extra.w);
    const bool faded = material.tint_rgba.a < 0.999;
    const uint chain = uint(material.params.y);
    if (chain != 0u) {
        const float3 eye = i.color.xyz;
        const float3 nrm = dot(i.color1.xyz, i.color1.xyz) > 0.0 ? normalize(i.color1.xyz) : float3(0.0, 0.0, 0.0);
        g_light_base = uint(i.color.w + 0.5);
        if ((view_flags & 10u) != 0u) {
            c = mii_substance(chain, c, a, eye, nrm, way_unpacked(i.uv[0].zw));
        } else {
            // the game's stage 1: colour C0 + lerp(C1, PREV, RASC) with C0 and C1 black, and the rim's alpha. Stage 2: colour
            // (PREV + RASC APREV) x2, which goes past 1; alpha the constant 1/4 x2.
            const float3 lit = material.mat_color.rgb * saturate(mii_lights(eye, nrm, float3(0.0, 0.0, 0.0)));
            c = chain == 1u ? c * lit : chain == 2u ? saturate((c + mii_rim(eye, nrm)) * lit * 2.0) : saturate(c * lit * 2.0);
        }
        if (chain == 2u && !faded) {
            a = 128.0 / 255.0;
        }
    }
    if (material.params.z != 0.0 && !faded ? abs(a - 1.0) < 0.5 / 255.0 : a <= 0.0) {
        discard;
    }
    return float4(c + material.tint_extra.rgb, faded ? a * material.tint_rgba.a : a);
}
