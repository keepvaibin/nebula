// SPDX-License-Identifier: GPL-3.0-only
// Bloom in linear light with no threshold: the frame is halved seven times, then built up again with a tent, each level
// joined to the one above, and mixed back by a small share (bloom_core.hlsli). A lamp's halo comes from its radiance;
// the sum of the light in the frame stays what it was (V-10).
//
// Three programs: `down` (level 0 to 1 with the weights, then 1 to 2 ... 6 to 7), `up` (7 to 6 ... 2 to 1) and `mix`. A
// level's alpha is the share the first halving kept, which `up` hands on to `mix`.
#include "bloom_core.hlsli"

#ifdef __spirv__
#define PBR_RGBA16F [[vk::image_format("rgba16f")]]
#else
#define PBR_RGBA16F
#endif

struct BloomStep {
    float2 from_texel;   // one over the size read
    uint2 to_size;       // the size written
    uint first;          // down: 1 for the first halving
    float share;         // up: how much of the wider level; mix: how much bloom (0.04, times the game's own volume)
    float radius;        // up: the tent's reach in texels of the level read
    float spare;
};

#ifdef __spirv__
[[vk::push_constant]] ConstantBuffer<BloomStep> step_;
#else
ConstantBuffer<BloomStep> step_ : register(b0);
#endif
Texture2D<float4> from_ : register(t0);
Texture2D<float4> same_ : register(t1);
SamplerState edge_ : register(s0);  // linear, clamped
PBR_RGBA16F RWTexture2D<float4> to_ : register(u0);

// A colour a halving can carry: nothing under zero, no infinity or not-a-number from a broken pixel above.
float3 bloom_read(float2 uv) {
    const float3 c = from_.SampleLevel(edge_, uv, 0.0f).rgb;
    return all(isfinite(c)) ? clamp(c, 0.0f, 65000.0f) : float3(0.0f, 0.0f, 0.0f);
}

[numthreads(8, 8, 1)]
void down(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= step_.to_size)) {
        return;
    }
    const float2 uv = (float2(id.xy) + 0.5f) / float2(step_.to_size);
    const float2 t = step_.from_texel;
    BloomTaps p;
    p.a = bloom_read(uv + t * float2(-2.0f, -2.0f));
    p.b = bloom_read(uv + t * float2(0.0f, -2.0f));
    p.c = bloom_read(uv + t * float2(2.0f, -2.0f));
    p.d = bloom_read(uv + t * float2(-2.0f, 0.0f));
    p.e = bloom_read(uv);
    p.f = bloom_read(uv + t * float2(2.0f, 0.0f));
    p.g = bloom_read(uv + t * float2(-2.0f, 2.0f));
    p.h = bloom_read(uv + t * float2(0.0f, 2.0f));
    p.i = bloom_read(uv + t * float2(2.0f, 2.0f));
    p.j = bloom_read(uv + t * float2(-1.0f, -1.0f));
    p.k = bloom_read(uv + t * float2(1.0f, -1.0f));
    p.l = bloom_read(uv + t * float2(-1.0f, 1.0f));
    p.m = bloom_read(uv + t * float2(1.0f, 1.0f));
    const BloomHalf o = bloom_halve(p, step_.first != 0u);
    to_[id.xy] = float4(o.light, o.kept);
}

// The wider level through the tent.
float3 bloom_wider(float2 uv) {
    const float2 t = step_.from_texel * step_.radius;
    const float3 sides = bloom_read(uv + float2(-t.x, 0.0f)) + bloom_read(uv + float2(t.x, 0.0f)) + bloom_read(uv + float2(0.0f, -t.y)) +
                         bloom_read(uv + float2(0.0f, t.y));
    const float3 corners = bloom_read(uv - t) + bloom_read(uv + t) + bloom_read(uv + float2(-t.x, t.y)) + bloom_read(uv + float2(t.x, -t.y));
    return bloom_tent(bloom_read(uv), sides, corners);
}

[numthreads(8, 8, 1)]
void up(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= step_.to_size)) {
        return;
    }
    const float2 uv = (float2(id.xy) + 0.5f) / float2(step_.to_size);
    const float4 own = same_.Load(int3(id.xy, 0));
    to_[id.xy] = float4(bloom_join(own.rgb, bloom_wider(uv), step_.share), own.a);
}

[numthreads(8, 8, 1)]
void mix(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= step_.to_size)) {
        return;
    }
    const float2 uv = (float2(id.xy) + 0.5f) / float2(step_.to_size);
    const float4 scene = same_.Load(int3(id.xy, 0));
    const float kept = saturate(from_.SampleLevel(edge_, uv, 0.0f).a);
    to_[id.xy] = float4(bloom_mix(scene.rgb, bloom_wider(uv), kept, step_.share), scene.a);
}
