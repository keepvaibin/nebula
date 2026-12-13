// SPDX-License-Identifier: GPL-3.0-only
// What the enhanced picture's passes share beside their arithmetic: the formats of written images, the maps behind
// shadow_core.hlsli, and a place and its face from the depths alone.
#ifndef NEBULA_PBR_ENHANCED_IO_HLSLI
#define NEBULA_PBR_ENHANCED_IO_HLSLI

#include "enhanced_frame.hlsli"

#if defined(NEBULA_VULKAN) || defined(__spirv__)
#define PBR_IMAGE(name) [[vk::image_format(#name)]]
#else
#define PBR_IMAGE(name)
#endif

static const float kPbrFarAway = 1.0e7f;  // units: the distance where nothing is

// The sun's maps and the lamps' atlas (shadow_core.hlsli).
struct PbrSunMaps {
    Texture2DArray<float> maps;
    SamplerState near_;
    SamplerComparisonState no_nearer;
    float4 four(uint map, float2 at) { return maps.GatherRed(near_, float3(at, float(map))); }
    float passes(uint map, float2 at, float depth) { return maps.SampleCmpLevelZero(no_nearer, float3(at, float(map)), depth); }
};
struct PbrLampAtlas {
    Texture2D<float> atlas;
    SamplerState near_;
    SamplerComparisonState no_nearer;
    float4 four(uint, float2 at) { return atlas.GatherRed(near_, at); }
    float passes(uint, float2 at, float depth) { return atlas.SampleCmpLevelZero(no_nearer, at, depth); }
};

// A pixel's place and the face there, from the depths of the pixel and the nearer of its neighbours each way, so that an
// edge bends neither. `at.z` 0 where nothing was drawn.
struct PbrPlace {
    float3 at;
    float3 face;
};
// The surface's step a pixel across or down, from the steps before and after it: the one that stays nearer to its depth.
// The picture's first pixel has none before it and its last none after it.
float3 pbr_step_of(float3 before, float3 after, bool first, bool last) {
    return last || (!first && abs(before.z) < abs(after.z)) ? before : after;
}
float3 pbr_place_of(Texture2D<float> depths, PbrFrame f, int2 p) {
    const int2 held = clamp(p, int2(0, 0), int2(f.size.xy) - 1);
    const float d = depths.Load(int3(held, 0));
    return pbr_ray(f.ray, float2(p) + 0.5f) * (pbr_nothing(f.depth, d) ? kPbrFarAway : pbr_away(f.depth, d));
}
PbrPlace pbr_place(Texture2D<float> depths, PbrFrame f, int2 p) {
    PbrPlace o;
    o.at = pbr_place_of(depths, f, p);
    const float3 l = o.at - pbr_place_of(depths, f, p + int2(-1, 0));
    const float3 r = pbr_place_of(depths, f, p + int2(1, 0)) - o.at;
    const float3 u = o.at - pbr_place_of(depths, f, p + int2(0, -1));
    const float3 d = pbr_place_of(depths, f, p + int2(0, 1)) - o.at;
    const bool2 last = p == int2(f.size.xy) - 1;
    const float3 n = cross(pbr_step_of(u, d, p.y == 0, last.y), pbr_step_of(l, r, p.x == 0, last.x));
    const float size = dot(n, n);
    const float3 toward = -normalize(o.at);
    const float3 unit_ = size > 1e-20f ? n * rsqrt(max(size, 1e-20f)) : toward;
    o.face = dot(unit_, toward) < 0.0f ? -unit_ : unit_;
    return o;
}

// A pixel's turn of its reads (enhanced_frame.hlsli pbr_turn_of) as a cosine and a sine.
float2 pbr_turn_at(uint2 pixel) {
    float s, c;
    sincos(pbr_turn_of(pixel.x, pixel.y) * 6.2831853f, s, c);
    return float2(c, s);
}

// The depths at half the size (ssr_trace.hlsl pyramid): the mean distance of a texel's farthest surface, by level, as places.
struct PbrHalfDepths {
    Texture2D<float2> near_mean;
    float4 ray;
    uint2 size;
    float3 place(float2 pixel, float level) {
        const uint l = uint(level + 0.5f);
        const float across = float(1u << l);
        const int2 most = int2((size + (1u << l) - 1u) >> l) - 1;
        const int2 texel = clamp(int2(floor(pixel / across)), int2(0, 0), most);
        return pbr_ray(ray, (float2(texel) + 0.5f) * across) * near_mean.Load(int3(texel, l)).y;
    }
    float3 face(int2 p, float3 at) {
        const float2 c = float2(p) + 0.5f;
        const float3 l = at - place(c + float2(-1.0f, 0.0f), 0.0f), r = place(c + float2(1.0f, 0.0f), 0.0f) - at;
        const float3 u = at - place(c + float2(0.0f, -1.0f), 0.0f), w = place(c + float2(0.0f, 1.0f), 0.0f) - at;
        const bool2 last = p == int2(size) - 1;
        const float3 n = cross(pbr_step_of(u, w, p.y == 0, last.y), pbr_step_of(l, r, p.x == 0, last.x));
        const float3 toward = -normalize(at);
        const float area = dot(n, n);
        const float3 unit_ = area > 1e-20f ? n * rsqrt(max(area, 1e-20f)) : toward;
        return dot(unit_, toward) < 0.0f ? -unit_ : unit_;
    }
};
PbrHalfDepths pbr_half_depths(Texture2D<float2> near_mean, PbrFrame f) {
    PbrHalfDepths d;
    d.near_mean = near_mean;
    d.ray = float4(f.ray.x * 2.0f, f.ray.y, f.ray.z * 2.0f, f.ray.w);
    d.size = f.size.zw;
    return d;
}

#endif
