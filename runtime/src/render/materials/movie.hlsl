// SPDX-License-Identifier: GPL-3.0-only
// The movie's frame (Game/Screen/MovieDraw.cpp): its Y, U and V planes (textures 0, 1, 2; one
// channel each, U and V at half size) to RGB with the THP coefficients (in 8-bit units, its material
// stages' weights: 180/256 V for red, 88/256 U and 183/256 V for green, 227/256 U for blue). Opaque; depth ignored.
// An HDR10 movie's planes are 16 bits a texel (ten-bit codes over 1023, BT.2020 studio range, PQ) and read in red alone,
// where a byte plane reads the same in every channel: its picture is brought to this one's white (203 nits) and BT.709,
// its highlights under white (movie_upscale.h movie_highlights).
//
// Drawn larger than its luma (a texel covers more than a pixel), the planes are read as they grow, more the larger
// (movie_scale, all but all of it from 4/3 on):
// - Y along its edges (picture_edges.hlsli: FidelityFX Super Resolution 1's EASU, twelve texels), then sharpened by
//   amplifying its difference from the plain blend, from 4/3 on and at most by a quarter (from 4x on), never past
//   the four texels around the place (no halo);
// - U and V by Catmull-Rom (sixteen texels) held inside the four around the place, at the chroma's own siting (JPEG's
//   centred; a video's left of the pair of luma columns: view_flags bits 5 and 6, draw_walker.cpp).
// At one texel a pixel or less every plane is filtered as the sampler filters it, and nothing is added. No dithering
// here: the scene's target holds ten bits or more and the presentation's last write dithers it to the display's codes
// (post_process.hlsl FinalWrite).
struct MaterialConstants {
    float4 unused;
};

#define NATIVE_COORDS 1
#include "native_material.hlsli"
#include "picture_edges.hlsli"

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

// The sixteen texels of a plane around `base` (the texel at or before the place read), t[row][column] from (-1, -1): four
// gathers, each at the corner its four texels share. The planes hold one channel.
#define MOVIE_QUAD(t, col, row, q) \
    t[row][col] = q.w;             \
    t[row][col + 1] = q.z;         \
    t[row + 1][col] = q.x;         \
    t[row + 1][col + 1] = q.y
#define MOVIE_TEXELS(t, n, base, size)                                              \
    {                                                                               \
        const float4 q0 = MAP_AT(n).Gather(SAMP(n), (base) / (size));               \
        const float4 q1 = MAP_AT(n).Gather(SAMP(n), ((base) + float2(2, 0)) / (size)); \
        const float4 q2 = MAP_AT(n).Gather(SAMP(n), ((base) + float2(0, 2)) / (size)); \
        const float4 q3 = MAP_AT(n).Gather(SAMP(n), ((base) + float2(2, 2)) / (size)); \
        MOVIE_QUAD(t, 0, 0, q0);                                                    \
        MOVIE_QUAD(t, 2, 0, q1);                                                    \
        MOVIE_QUAD(t, 0, 2, q2);                                                    \
        MOVIE_QUAD(t, 2, 2, q3);                                                    \
    }

// Y at `f` past the texel t[1][1]: along the edges, then sharpened by `amount`, inside the four texels around the place.
float movie_luma(float t[4][4], float2 f, float amount) {
    // Twice the code, as the kernel's edges take a luma (0 to 2).
    const float b = 2.0 * t[0][1], c = 2.0 * t[0][2];
    const float e = 2.0 * t[1][0], fl = 2.0 * t[1][1], g = 2.0 * t[1][2], h = 2.0 * t[1][3];
    const float i = 2.0 * t[2][0], j = 2.0 * t[2][1], k = 2.0 * t[2][2], l = 2.0 * t[2][3];
    const float n = 2.0 * t[3][1], o = 2.0 * t[3][2];
    const float3 edge = picture_edge((1.0 - f.x) * (1.0 - f.y), b, e, fl, g, j) + picture_edge(f.x * (1.0 - f.y), c, fl, g, h, k) +
                        picture_edge((1.0 - f.x) * f.y, fl, i, j, k, n) + picture_edge(f.x * f.y, g, j, k, l, o);
    const PictureKernel kernel = picture_kernel(edge);
    float sum = 0.0;
    float weight = 0.0;
    [unroll] for (int y = 0; y < 4; ++y) {
        [unroll] for (int x = 0; x < 4; ++x) {
            if ((x == 0 || x == 3) && (y == 0 || y == 3)) {
                continue;
            }
            const float w = picture_weight(float2(x - 1, y - 1) - f, kernel);
            sum += w * t[y][x];
            weight += w;
        }
    }
    const float least = min(min(t[1][1], t[1][2]), min(t[2][1], t[2][2]));
    const float most = max(max(t[1][1], t[1][2]), max(t[2][1], t[2][2]));
    const float blend = lerp(lerp(t[1][1], t[1][2], f.x), lerp(t[2][1], t[2][2], f.x), f.y);
    const float along = clamp(sum / weight, least, most);
    return clamp(blend + (1.0 + amount) * (along - blend), least, most);
}

// Catmull-Rom's four weights for a place `f` past the second texel.
float4 movie_cubic(float f) {
    return float4(f * (-0.5 + f * (1.0 - 0.5 * f)), 1.0 + f * f * (-2.5 + 1.5 * f), f * (0.5 + f * (2.0 - 1.5 * f)),
                  f * f * (-0.5 + 0.5 * f));
}

// A chroma plane at `f` past t[1][1], inside the four texels around the place.
float movie_chroma(float t[4][4], float2 f) {
    const float4 across = movie_cubic(f.x);
    const float4 down = movie_cubic(f.y);
    float sum = 0.0;
    [unroll] for (int y = 0; y < 4; ++y) {
        sum += down[y] * dot(across, float4(t[y][0], t[y][1], t[y][2], t[y][3]));
    }
    return clamp(sum, min(min(t[1][1], t[1][2]), min(t[2][1], t[2][2])), max(max(t[1][1], t[1][2]), max(t[2][1], t[2][2])));
}

float4 material_color(NativeVaryings i) {
    float y = TEX(0).Sample(SAMP(0), i.uv[0].xy).r;
    float2 u = TEX(1).Sample(SAMP(1), i.uv[0].xy).rg;
    float v = TEX(2).Sample(SAMP(2), i.uv[0].xy).r;
    const bool hdr10 = u.g < u.r;
    float2 size;
    MAP_AT(0).GetDimensions(size.x, size.y);
    // The luma texels a pixel covers, along the axis where it covers most, and how much of the reading for a larger
    // picture that takes: none from one texel a pixel on (a little under it, so a picture at its own size is never
    // touched by a rounding), all of it from 3/4.
    const float texels = max(length(ddx(i.uv[0].xy * size)), length(ddy(i.uv[0].xy * size)));
    const float movie_scale = saturate((1.0 - texels) * 4.0 - 1.0 / 64.0);
    [branch] if (movie_scale > 0.0) {
        float t[4][4];
        const float2 at = i.uv[0].xy * size - 0.5;
        const float2 base = floor(at);
        MOVIE_TEXELS(t, 0, base, size)
        y = lerp(y, movie_luma(t, at - base, 0.25 * saturate((0.75 - texels) * 2.0)), movie_scale);
        // The chroma's place in its own texels: half the luma's, and a quarter further where its samples sit on the
        // left (bit 5) or top (bit 6) luma column or row of each pair.
        float2 chroma_size;
        MAP_AT(1).GetDimensions(chroma_size.x, chroma_size.y);
        const float2 siting = float2((view_flags >> 5u) & 1u, (view_flags >> 6u) & 1u);
        const float2 chroma_at = i.uv[0].xy * size * 0.5 + 0.25 * siting - 0.5;
        const float2 chroma_base = floor(chroma_at);
        MOVIE_TEXELS(t, 1, chroma_base, chroma_size)
        u.r = lerp(u.r, movie_chroma(t, chroma_at - chroma_base), movie_scale);
        MOVIE_TEXELS(t, 2, chroma_base, chroma_size)
        v = lerp(v, movie_chroma(t, chroma_at - chroma_base), movie_scale);
    }
    float3 rgb;
    if (hdr10) {
        rgb = hdr10_color(float3(y, u.r, v));
    } else {
        rgb = float3(y * 255.0 + 2.0 * (v * 255.0 * (180.0 / 256.0) - 90.0),
                     y * 255.0 + 135.0 - (u.r * 88.0 + v * 183.0) * 255.0 / 256.0,
                     y * 255.0 + 2.0 * (u.r * 255.0 * (227.0 / 256.0) - 114.0)) / 255.0;
    }
    return float4(saturate(rgb), 1.0);
}
