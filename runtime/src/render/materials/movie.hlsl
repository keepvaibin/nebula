// SPDX-License-Identifier: GPL-3.0-only
// The movie's frame (Game/Screen/MovieDraw.cpp): its Y, U and V planes (textures 0, 1, 2; one
// channel each, U and V at half size) to RGB with the THP coefficients (in 8-bit units, its material
// stages' weights: 180/256 V for red, 88/256 U and 183/256 V for green, 227/256 U for blue). Opaque; depth ignored.
// An HDR10 movie's planes are 16 bits a texel (ten-bit codes over 1023, BT.2020 studio range, PQ) and read in red alone,
// where a byte plane reads the same in every channel: its picture is brought to this one's white (203 nits) and BT.709,
// its highlights under white (movie_upscale.h movie_highlights; the movie pass keeps them on an HDR display).
struct MaterialConstants {
    float4 unused;
};

#define NATIVE_COORDS 1
#include "native_material.hlsli"

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.uv[0] = float4(v.uv[0], 0.0, 0.0);
}

float3 hdr10_light(float3 code) {
    const float y = (code.x * 1023.0 - 64.0) / 876.0;
    const float cb = (code.y * 1023.0 - 512.0) / 896.0;
    const float cr = (code.z * 1023.0 - 512.0) / 896.0;
    const float3 encoded = saturate(float3(y + 1.4746 * cr, y - 0.164553 * cb - 0.571353 * cr, y + 1.8814 * cb));
    const float3 p = pow(encoded, 32.0 / 2523.0);
    const float3 wide = 10000.0 / 203.0 * pow(max(p - 0.8359375, 0.0) / (18.8515625 - 18.6875 * p), 16384.0 / 2610.0);
    return max(float3(dot(wide, float3(1.660491, -0.587641, -0.072850)), dot(wide, float3(-0.124550, 1.132900, -0.008349)),
                      dot(wide, float3(-0.018151, -0.100579, 1.118730))), 0.0);
}

float3 hdr10_color(float3 code) {
    float3 light = hdr10_light(code);
    const float most = max(light.r, max(light.g, light.b));
    if (most > 0.75) {
        light *= (1.0 - 0.25 * exp(-(most - 0.75) / 0.25)) / most;
    }
    const float3 low = light * 12.92;
    const float3 high = 1.055 * pow(max(light, 1.0e-6), 1.0 / 2.4) - 0.055;
    return float3(light.r <= 0.0031308 ? low.r : high.r, light.g <= 0.0031308 ? low.g : high.g, light.b <= 0.0031308 ? low.b : high.b);
}

float4 material_color(NativeVaryings i) {
    const float y = TEX(0).Sample(SAMP(0), i.uv[0].xy).r;
    const float2 u = TEX(1).Sample(SAMP(1), i.uv[0].xy).rg;
    const float v = TEX(2).Sample(SAMP(2), i.uv[0].xy).r;
    float3 rgb;
    if (u.g < u.r) {
        rgb = hdr10_color(float3(y, u.r, v));
    } else {
        rgb = float3(y * 255.0 + 2.0 * (v * 255.0 * (180.0 / 256.0) - 90.0),
                     y * 255.0 + 135.0 - (u.r * 88.0 + v * 183.0) * 255.0 / 256.0,
                     y * 255.0 + 2.0 * (u.r * 255.0 * (227.0 / 256.0) - 114.0)) / 255.0;
    }
    return float4(saturate(rgb), 1.0);
}
