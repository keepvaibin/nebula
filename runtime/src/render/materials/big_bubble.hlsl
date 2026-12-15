// SPDX-License-Identifier: GPL-3.0-only
// BigBubbleDrawer (Game/MapObj/BigBubbleDrawer.cpp): the rainbow texture (0) with a colour mixed in by the bubble
// environment map's alpha (1, looked up by the eye-space normal), a second colour over it by its alpha; the bubble's
// alpha from the two textures and the second colour. Textures: 0 the rainbow, 1 the bubble environment map.
//
// Enhanced (view_flags bit 1; W4b): the film itself in place of the painted rainbow. Its colours are Airy's sum over
// the two faces of a water film (runtime/shaders/pbr/bubble_film.hlsli: the traced picture's rt_film_airy and
// rt_film_swing), at the cosine to the eye, thinner over the top as a film drains, swirled across the bubble's surface
// (its rainbow coordinates, which ride the surface as it wobbles). It mirrors the surroundings the console's map stands
// for (the map's alpha, tinted by the first colour; a highlight past 1 in the wide scene) and lets through what it does not
// send back, so a bubble seen face-on is nearly clear and its rim a bright Fresnel ring. The second colour (the
// warning pulse) lies over it as before.
struct MaterialConstants {
    float4 mix_color;   // mixed in by the environment map's alpha (rgb)
    float4 over_color;  // laid over by its own alpha (rgba)
    float4 env_row[3];  // eye-space normal -> the environment map's s, t, q
};

#define NATIVE_COORDS 2
#include "native_material.hlsli"

#include "../../../shaders/pbr/bubble_film.hlsli"

// The rainbow coordinates' cells across the bubble for the film's swirl.
static const float kBubbleSwirlCells = 6.0;

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    // Enhanced reads the eye-space normal (color) and place (color1); the original look reads neither.
    o.color = float4(v.eye_nrm, 1.0);
    o.color1 = float4(v.eye, 1.0);
    o.uv[0] = float4(v.uv[0], 1.0, 0.0);
    const float4 n = float4(v.nrm, 1.0);
    o.uv[1] = float4(dot(material.env_row[0], n), dot(material.env_row[1], n), dot(material.env_row[2], n), 1.0);
}

float3 bubble_lin(float3 c) { return pow(max(c, 0.0), 2.2); }
float3 bubble_srgb(float3 c) { return pow(max(c, 0.0), 1.0 / 2.2); }

float4 bubble_enhanced(NativeVaryings i, float env) {
    const float3 eye = i.color1.xyz;
    const float3 to_eye = dot(eye, eye) > 0.0 ? normalize(-eye) : float3(0.0, 0.0, 1.0);
    float3 n = dot(i.color.xyz, i.color.xyz) > 0.0 ? normalize(i.color.xyz) : to_eye;
    n = dot(n, to_eye) < 0.0 ? -n : n;
    const float c = saturate(dot(n, to_eye));
    const float3 up_eye = (view_flags & 1u) != 0u ? view_sky_up : float3(0.0, 1.0, 0.0);
    const float3 place = float3(i.uv[0].x, i.uv[0].y, i.uv[0].x - i.uv[0].y) * (kBubbleSwirlCells * kBubbleCell);
    const float3 film = bubble_film(place, c, dot(n, up_eye), 0.0);
    // The surroundings it mirrors: the console's map (its alpha) tinted by the first colour, its brightest part a
    // highlight past 1 in the wide scene.
    const float3 tint = bubble_lin(saturate(material.mix_color.rgb + 0.5));
    const float3 light = tint * (0.25 + 0.75 * env) + (4.0 * env * env * env * env) * float3(1.0, 1.0, 1.0);
    float4 over = bubble_over(film, light);
    over.rgb = lerp(over.rgb, bubble_lin(material.over_color.rgb), material.over_color.a);
    over.a = lerp(over.a, 0.875, material.over_color.a);
    return float4(bubble_srgb(over.rgb), over.a);
}

float4 material_color(NativeVaryings i) {
    const float4 rainbow = TEX(0).Sample(SAMP(0), i.uv[0].xy);
    const float2 env_uv = i.uv[1].z != 0.0 ? i.uv[1].xy / i.uv[1].z : i.uv[1].xy;
    const float env = TEX(1).Sample(SAMP(1), env_uv).a;
    float4 result;
    [branch] if ((view_flags & 2u) != 0u) {
        result = bubble_enhanced(i, env);
    } else {
        const float3 c = saturate(lerp(saturate(rainbow.rgb + material.mix_color.rgb * env), material.over_color.rgb, material.over_color.a));
        result = float4(c, lerp(env, 0.875, material.over_color.a));
    }
    return result;
}
