// SPDX-License-Identifier: GPL-3.0-only
// A picture drawn larger than its texels, read along its edges (FidelityFX Super Resolution 1's EASU, AMD, MIT license:
// twelve texels under a Lanczos kernel turned and stretched along the edge), not blended between four: a line stays a line at
// any size. Its colours count by their alpha, so what lies under the transparent texels does not show at an edge. The
// screen's pictures (j2d_picture.hlsl) and the parts of a Mii's face (mii_texture.hlsl). After native_material.hlsli.

#ifndef PICTURE_EDGES_HLSLI
#define PICTURE_EDGES_HLSLI

// One texel's part in the edge's direction (xy) and strength (z): the texel lC with its neighbours above, left, right and
// below.
float3 picture_edge(float w, float lA, float lB, float lC, float lD, float lE) {
    float2 turn = float2(lD - lB, lE - lA);
    float2 most = float2(max(abs(lD - lC), abs(lC - lB)), max(abs(lE - lC), abs(lC - lA)));
    float2 even = saturate(abs(turn) / max(most, 1.0 / 32768.0));
    return float3(turn, dot(even, even)) * w;
}

struct PictureKernel {
    float2 dir;   // along the edge's steepest way
    float2 len;   // the kernel's stretch that way and across
    float lob;    // its window: how strong its negative part is
    float clip;   // and where it ends, squared
};

// The kernel for an edge's direction (xy) and strength (z).
PictureKernel picture_kernel(float3 edge) {
    PictureKernel k;
    const float squared = dot(edge.xy, edge.xy);
    k.dir = squared < 1.0 / 32768.0 ? float2(1.0, 0.0) : edge.xy * rsqrt(max(squared, 1.0 / 32768.0));
    const float len = 0.25 * edge.z * edge.z;
    const float stretch = dot(k.dir, k.dir) / max(abs(k.dir.x), abs(k.dir.y));
    k.len = float2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    k.lob = 0.5 + (0.25 - 0.04 - 0.5) * len;
    k.clip = 1.0 / k.lob;
    return k;
}

// A texel's weight under the kernel, `off` from the place read.
float picture_weight(float2 off, PictureKernel k) {
    const float2 v = float2(dot(off, k.dir), off.y * k.dir.x - off.x * k.dir.y) * k.len;
    const float d2 = min(dot(v, v), k.clip);
    const float wb = 0.4 * d2 - 1.0;
    const float wa = k.lob * d2 - 1.0;
    return (25.0 / 16.0 * wb * wb - (25.0 / 16.0 - 1.0)) * wa * wa;
}

// Two texels side by side under the kernel, added by their weights: `f` the place read, `row` their row, `first` the first
// one's column.
void picture_row(inout float4 sum, inout float weight, PictureKernel k, float2 f, float row, float first, float4 a, float4 b) {
    const float wa = picture_weight(float2(first, row) - f, k);
    const float wb = picture_weight(float2(first + 1.0, row) - f, k);
    sum += a * wa + b * wb;
    weight += wa + wb;
}

// A texel of `map` at its centre through the texture's own sampler, so the map repeats and ends as the sampler does: its
// colour times its alpha (opaque where it has none).
float4 picture_texel(uint map, float2 at, float2 size, bool has_alpha) {
    float4 c = FORM(map, MAP_AT(map).SampleLevel(SAMP(map), (at + 0.5) / size, 0.0));
    c.a = has_alpha ? c.a : 1.0;
    return float4(c.rgb * c.a, c.a);
}

float picture_light(float4 c) {
    return dot(c, float4(0.5, 1.0, 0.5, 1.0));
}

// Texture `map` at `uv` read along its edges: the twelve texels around the place,
//     b c
//   e f g h
//   i j k l
//     n o
float4 picture_sharp(uint map, float2 uv, float2 size, bool has_alpha) {
    const float2 at = uv * size - 0.5;
    const float2 base = floor(at);
    const float2 f = at - base;
    const float4 tb = picture_texel(map, base + float2(0, -1), size, has_alpha);
    const float4 tc = picture_texel(map, base + float2(1, -1), size, has_alpha);
    const float4 te = picture_texel(map, base + float2(-1, 0), size, has_alpha);
    const float4 tf = picture_texel(map, base, size, has_alpha);
    const float4 tg = picture_texel(map, base + float2(1, 0), size, has_alpha);
    const float4 th = picture_texel(map, base + float2(2, 0), size, has_alpha);
    const float4 ti = picture_texel(map, base + float2(-1, 1), size, has_alpha);
    const float4 tj = picture_texel(map, base + float2(0, 1), size, has_alpha);
    const float4 tk = picture_texel(map, base + float2(1, 1), size, has_alpha);
    const float4 tl = picture_texel(map, base + float2(2, 1), size, has_alpha);
    const float4 tn = picture_texel(map, base + float2(0, 2), size, has_alpha);
    const float4 to = picture_texel(map, base + float2(1, 2), size, has_alpha);
    const float lb = picture_light(tb), lc = picture_light(tc), le = picture_light(te), lf = picture_light(tf);
    const float lg = picture_light(tg), lh = picture_light(th), li = picture_light(ti), lj = picture_light(tj);
    const float lk = picture_light(tk), ll = picture_light(tl), ln = picture_light(tn), lo = picture_light(to);
    const float3 edge = picture_edge((1.0 - f.x) * (1.0 - f.y), lb, le, lf, lg, lj) + picture_edge(f.x * (1.0 - f.y), lc, lf, lg, lh, lk) +
                        picture_edge((1.0 - f.x) * f.y, lf, li, lj, lk, ln) + picture_edge(f.x * f.y, lg, lj, lk, ll, lo);
    const PictureKernel k = picture_kernel(edge);
    float4 sum = 0.0;
    float weight = 0.0;
    picture_row(sum, weight, k, f, -1.0, 0.0, tb, tc);
    picture_row(sum, weight, k, f, 0.0, -1.0, te, tf);
    picture_row(sum, weight, k, f, 0.0, 1.0, tg, th);
    picture_row(sum, weight, k, f, 1.0, -1.0, ti, tj);
    picture_row(sum, weight, k, f, 1.0, 1.0, tk, tl);
    picture_row(sum, weight, k, f, 2.0, 0.0, tn, to);
    // No ringing past the four texels around the place.
    const float4 c = clamp(sum / weight, min(min(tf, tg), min(tj, tk)), max(max(tf, tg), max(tj, tk)));
    return float4(c.a > 0.0 ? c.rgb / c.a : 0.0, c.a);
}

// Texture `map` at `uv`: read along its edges the more a texel covers more than a pixel, from 1 on; else filtered as always.
float4 picture_map(uint map, float2 uv, bool has_alpha) {
    float4 c = SAMPLE_MAP(map, uv);
    c.a = has_alpha ? c.a : 1.0;
    float2 size;
    MAP_AT(map).GetDimensions(size.x, size.y);
    const float2 across = ddx(uv * size);
    const float2 down = ddy(uv * size);
    const float texels = sqrt(0.5 * (dot(across, across) + dot(down, down)));
    const float sharp = saturate((1.0 - texels) * 4.0);
    [branch] if (sharp > 0.0) {
        c = lerp(c, picture_sharp(map, uv, size, has_alpha), sharp);
    }
    return c;
}

#endif  // PICTURE_EDGES_HLSLI
