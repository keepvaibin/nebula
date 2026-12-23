// SPDX-License-Identifier: GPL-3.0-only
// FurDrawer (Game/Util/FurDrawer.cpp): one fur shell. Channel 0 lit by its lights (clamped diffuse), channel 1 the
// specular lights; the body texture (0) by channel 0 plus the shell's brightness, mixed toward the shell colour by
// the fur texture (1) plus the specular, doubled; the alpha the shell's base plus the fur's alpha by the shell alpha;
// drawn above the reference (compared in float); fog.
struct MaterialConstants {
    float4 mat0;     // channel 0's material and ambient colours (0-1)
    float4 amb0;
    float4 mat1;     // channel 1's (specular)
    float4 amb1;
    float4 kshell;   // r: the shell's brightness, g: its alpha, b: its base alpha
    float4 color;    // rgb: the shell colour
    float4 params;   // x: channel 0's light mask, y: channel 1's, z: sources (bit 0 channel 0's ambient from the vertex,
                     // 1 its material, 2 and 3 channel 1's), w: 1 when specular
    float4 fog;      // start, end, near, far
    float4 fog_color;  // rgb; w: the fog type
    float4 coord[6];  // texture matrices (body, fur), three rows each
    float4 shell;     // x: how far this shell reaches, y: the alpha reference (0-255)
};

#define NATIVE_SHELL 1
#define NATIVE_COORDS 1
#define NATIVE_LIT 1
#include "native_material.hlsli"
#include "../../../shaders/rt/rt_fur.hlsli"

float2 fur_coord(NativeVertex v, uint i) {
    const float4 c = float4(v.uv[0], 1.0, 1.0);
    return float2(dot(c, material.coord[3u * i]), dot(c, material.coord[3u * i + 1u]));
}

// Channels 0 and 1 (the specular) at a place: the lights each mask names over the channel's ambient.
void fur_light(float3 eye, float3 nrm, float4 color0, out float3 c0, out float3 c1) {
    const uint mask0 = uint(material.params.x);
    const uint mask1 = uint(material.params.y);
    const uint src = uint(material.params.z);
    float3 lit0 = float3(0.0, 0.0, 0.0);
    float3 lit1 = float3(0.0, 0.0, 0.0);
    // A mask is the data's byte, lights 0 to 7: light 4's term sums the point lights from number 8 on (light_term).
    for (uint n = 0u; n < min(native_light_count(), 8u); ++n) {
        if (((mask0 >> n) & 1u) != 0u) {
            lit0 += channel_light(n, 2u, 2u, eye, nrm).rgb;
        }
        if (((mask1 >> n) & 1u) != 0u) {
            lit1 += channel_light(n, 1u, 0u, eye, nrm).rgb;
        }
    }
    const float3 amb0 = (src & 1u) != 0u ? color0.rgb : material.amb0.rgb;
    const float3 mat0 = (src & 2u) != 0u ? color0.rgb : material.mat0.rgb;
    const float3 amb1 = (src & 4u) != 0u ? color0.rgb : material.amb1.rgb;
    const float3 mat1 = (src & 8u) != 0u ? color0.rgb : material.mat1.rgb;
    // The lights' sum is in 0-255 units (light_term); each channel's clamp stays, several lights add past 1.
    c0 = mat0 * saturate(amb0 + lit0 / 255.0);
    c1 = mat1 * saturate(amb1 + lit1 / 255.0);
}

// Enhanced (view_flags bit 1): the strands lit as strands (Kajiya and Kay 1989), along the shell's direction, its
// normal. A light's diffuse share is the sine between strand and light, the strand lit from every side its cylinder
// faces, held by the side of the skin it is on (half wrapped, so the dark side keeps the fuzz the light passes into);
// its highlight the cone of directions the strand mirrors the light into: the traced fur's lobe (rt_fur.hlsli
// rt_fur_lobe, sin(T, H)^kFurShine normalised over every direction of H), held by the same side, the channel's colour its
// reflectance. The same masks, sources, colours and clamps as the original channels: only the lights' shapes change.

// Light n's colour by its spot and distance attenuation (no facing) at `eye` and the direction to it, one light.
float3 fur_one_kk(uint n, float3 eye, float3 strand, float3 view, float3 nrm, bool shine) {
    if (n >= native_light_count()) {
        return float3(0.0, 0.0, 0.0);
    }
    const float3 lpos = float3(native_light_row(n, 2u).z, native_light_row(n, 2u).w, native_light_row(n, 3u).x);
    const float3 delta = lpos - eye;
    const float dd = dot(delta, delta);
    const float3 ldir = dd > 0.0 ? delta * rsqrt(dd) : strand;
    const float3 lit = channel_light(n, shine ? 1u : 2u, 0u, eye, nrm).rgb;  // its colour by its attenuation alone
    const float tl = dot(strand, ldir);
    const float side = saturate(kFurWrap + (1.0 - kFurWrap) * dot(nrm, ldir));
    if (!shine) {
        return lit * sqrt(saturate(1.0 - tl * tl)) * side;
    }
    return lit * (rt_fur_lobe(strand, ldir, view) * side);
}

// Light n as light_term sums it: light 4 with the more point lights.
float3 fur_kk(uint n, float3 eye, float3 strand, float3 view, float3 nrm, bool shine) {
    float3 term = fur_one_kk(n, eye, strand, view, nrm, shine);
    if (n == kPointLight) {
        for (uint m = kMorePointLights; m < native_light_count(); ++m) {
            term += fur_one_kk(m, eye, strand, view, nrm, shine);
        }
    }
    return term;
}

void fur_light_strands(float3 eye, float3 nrm, float4 color0, out float3 c0, out float3 c1) {
    const uint mask0 = uint(material.params.x);
    const uint mask1 = uint(material.params.y);
    const uint src = uint(material.params.z);
    const float3 strand = nrm;
    const float3 view = dot(eye, eye) > 0.0 ? normalize(-eye) : float3(0.0, 0.0, 1.0);
    float3 lit0 = float3(0.0, 0.0, 0.0);
    float3 lit1 = float3(0.0, 0.0, 0.0);
    if (dot(nrm, nrm) > 0.0) {
        for (uint n = 0u; n < min(native_light_count(), 8u); ++n) {
            if (((mask0 >> n) & 1u) != 0u) {
                lit0 += fur_kk(n, eye, strand, view, nrm, false);
            }
            if (((mask1 >> n) & 1u) != 0u) {
                lit1 += fur_kk(n, eye, strand, view, nrm, true);
            }
        }
    }
    const float3 amb0 = (src & 1u) != 0u ? color0.rgb : material.amb0.rgb;
    const float3 mat0 = (src & 2u) != 0u ? color0.rgb : material.mat0.rgb;
    const float3 amb1 = (src & 4u) != 0u ? color0.rgb : material.amb1.rgb;
    const float3 mat1 = (src & 8u) != 0u ? color0.rgb : material.mat1.rgb;
    c0 = mat0 * saturate(amb0 + lit0 / 255.0);
    c1 = mat1 * saturate(amb1 + lit1 / 255.0);
}

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    float3 c0, c1;
    [branch] if (enh_on()) {
        fur_light_strands(v.eye, native_lit_normal(v), v.color0, c0, c1);
    } else {
        fur_light(v.eye, native_lit_normal(v), v.color0, c0, c1);
    }
    o.color = float4(c0, material.mat0.a);
    o.color1 = float4(c1, material.mat1.a);
    o.uv[0] = float4(fur_coord(v, 0u), fur_coord(v, 1u));
}


// A shell held over the traced picture (view_flags bit 4: draw_walker.cpp rt_draw_held_overlays). The picture under it
// is the skin the tracer lit, shaded and coloured, so the shell brings no light and no colour of its own: it multiplies
// what is there by the fur's pattern over that pattern's mean (the fur map's last level), as far as it covers. The
// blend is twice source times destination (rt_walk.h rt_fur_over_state), so half the factor is written.
float4 fur_over_traced(NativeVaryings i, float4 t0, float4 t1, float a) {
    const float3 body = saturate(t0.rgb + material.kshell.r);
    const float3 mean = lerp(material.color.rgb, body, TEX(1).SampleLevel(SAMP(1), i.uv[0].zw, 16.0).rgb);
    const float3 ratio = clamp(lerp(material.color.rgb, body, t1.rgb) / max(mean, 1.0 / 255.0), 0.0, 2.0);
    return float4(lerp(float3(1.0, 1.0, 1.0), ratio, saturate(a)) * 0.5, a);
}

float4 material_color(NativeVaryings i) {
    const float4 t0 = TEX(0).Sample(SAMP(0), i.uv[0].xy);
    const float4 t1 = TEX(1).Sample(SAMP(1), i.uv[0].zw);
    // The body's brightness added to the lit texture can pass 1, which the blend toward the shell colour would carry;
    // and the sum doubled passes 1 before the fog blends it: both clamps stay.
    const float3 c0 = saturate(t0.rgb * i.color.rgb + material.kshell.r);
    const float3 spec = material.params.w != 0.0 ? i.color1.rgb : float3(0.0, 0.0, 0.0);
    const float3 c = saturate((lerp(material.color.rgb, c0, t1.rgb) + spec) * 2.0);
    // The alpha is tested as it is, in float, against the reference (0-255 units divided by 255). It is not clamped
    // here: a value past 1 is drawn either way (the reference is under 255) and native_ps clamps what is written.
    const float a = material.kshell.b + t1.a * material.kshell.g;
    if (a <= material.shell.y / 255.0) {
        discard;
    }
    // One way out: the Direct3D 11 compiler takes a second return after a discard for a value never set.
    float4 shown = float4(native_fog(c, i.pos, i.fog_eye, material.fog, material.fog_color), a);
    [branch] if ((view_flags & 16u) != 0u) {
        shown = fur_over_traced(i, t0, t1, a);
    }
    return shown;
}
