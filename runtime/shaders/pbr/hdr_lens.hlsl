// SPDX-License-Identifier: GPL-3.0-only
// The lens's own effects on the linear light at the picture's size, between the upscale and the bloom (hdr_lens.hlsli has
// the arithmetic, galaxy/render/pbr/hdr_post.h post_plan the order): one program each, each reading the picture before it
// and the scene's depth, none copying the frame.
#include "hdr_lens.hlsli"

#ifdef __spirv__
#define PBR_RGBA16F [[vk::image_format("rgba16f")]]
#else
#define PBR_RGBA16F
#endif

ConstantBuffer<PostFrame> frame_ : register(b0);
ConstantBuffer<PostLens> lens_ : register(b1);
Texture2D<float4> picture_ : register(t0);   // the light so far, at the picture's size
Texture2D<float> depth_ : register(t1);      // the scene's, at the light's size before the upscale
Texture2D<float4> half_ : register(t2);      // focus: the light halved
SamplerState edge_ : register(s0);           // linear, clamped
PBR_RGBA16F RWTexture2D<float4> out_ : register(u0);

float2 uv_of(uint2 id) {
    return (float2(id) + 0.5f) / float2(frame_.size);
}
// The eye's distance of what stands at `uv`: the scene's depth at the pixel there.
float away_at(float2 uv) {
    const float2 held = saturate(uv);
    const uint2 at = min(uint2(held * float2(frame_.scene_size)), frame_.scene_size - uint2(1u, 1u));
    return lens_away(lens_, depth_.Load(int3(at, 0)));
}
float3 light_at(float2 uv) {
    const float3 c = picture_.SampleLevel(edge_, uv, 0.0f).rgb;
    return all(isfinite(c)) ? max(c, float3(0.0f, 0.0f, 0.0f)) : float3(0.0f, 0.0f, 0.0f);
}

[numthreads(8, 8, 1)]
void field(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size)) {
        const float2 uv = uv_of(id.xy);
        const float z = away_at(uv);
        const float4 c = picture_.Load(int3(id.xy, 0));
        out_[id.xy] = float4(lens_field(frame_, lens_, max(c.rgb, float3(0.0f, 0.0f, 0.0f)), lens_place(frame_, uv, z), z), c.a);
    }
}

[numthreads(8, 8, 1)]
void haze(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size)) {
        const float2 uv = uv_of(id.xy);
        const float2 moved = uv + lens_haze_offset(frame_, lens_, uv, away_at(uv));
        // What stands before the board is not drawn into the shimmer behind it.
        const bool behind = lens_haze_depth(lens_, away_at(moved)) > 0.0f || lens_frost_edge(frame_, lens_, uv) > 0.0f;
        const float3 c = light_at(behind ? moved : uv);
        out_[id.xy] = float4(lens_frost(frame_, lens_, c, uv), picture_.Load(int3(id.xy, 0)).a);
    }
}

// The light at half the size, four pixels to one, for the focus's gather.
[numthreads(8, 8, 1)]
void halve(uint3 id : SV_DispatchThreadID) {
    const uint2 size = max(frame_.size / 2u, uint2(1u, 1u));
    if (all(id.xy < size)) {
        const uint2 last = frame_.size - uint2(1u, 1u);
        const uint2 at = id.xy * 2u;
        float3 sum = float3(0.0f, 0.0f, 0.0f);
        for (uint n = 0u; n < 4u; ++n) {
            const float3 c = picture_.Load(int3(min(at + uint2(n & 1u, n >> 1u), last), 0)).rgb;
            sum = sum + (all(isfinite(c)) ? max(c, float3(0.0f, 0.0f, 0.0f)) : float3(0.0f, 0.0f, 0.0f));
        }
        out_[id.xy] = float4(sum * 0.25f, 1.0f);
    }
}

[numthreads(8, 8, 1)]
void focus(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size)) {
        const float2 uv = uv_of(id.xy);
        const float height = float(frame_.size.y);
        const float z = away_at(uv);
        const float own = lens_circle(lens_, z) * height;
        const float most = lens_.focus_most * height;
        const float4 sharp = picture_.Load(int3(id.xy, 0));
        if (lens_focus_mix(own) <= 0.0f) {
            out_[id.xy] = sharp;
            return;
        }
        float weight = lens_own_weight(own);
        float3 sum = half_.SampleLevel(edge_, uv, 0.0f).rgb * weight;
        [loop]
        for (uint n = 0u; n < kLensDisc; ++n) {
            const float2 d = lens_disc(n) * most;
            const float2 at = uv + d / float2(frame_.size);
            const float zs = away_at(at);
            const float w = lens_disc_weight(sqrt(dot(d, d)), lens_circle(lens_, zs) * height, own, zs > z);
            sum = sum + half_.SampleLevel(edge_, at, 0.0f).rgb * w;
            weight += w;
        }
        const float3 kept = all(isfinite(sharp.rgb)) ? max(sharp.rgb, float3(0.0f, 0.0f, 0.0f)) : float3(0.0f, 0.0f, 0.0f);
        out_[id.xy] = float4(lerp(kept, sum / max(weight, 1e-6f), lens_focus_mix(own)), sharp.a);
    }
}

[numthreads(8, 8, 1)]
void sweep(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size)) {
        const float2 uv = uv_of(id.xy);
        const float3 own = light_at(uv);
        float3 c = own;
        if (lens_.sweep_length > 0.0f) {
            float3 sum = float3(0.0f, 0.0f, 0.0f);
            float weight = 0.0f;
            [loop]
            for (uint n = 0u; n < kLensSweep; ++n) {
                const float w = lens_sweep_weight(lens_, n);
                sum = sum + light_at(lens_sweep_place(lens_, uv, n)) * w;
                weight += w;
            }
            c = lerp(own, sum / max(weight, 1e-6f), lens_sweep_depth(lens_, away_at(uv)));
        }
        out_[id.xy] = float4(lens_grade(lens_, c), picture_.Load(int3(id.xy, 0)).a);
    }
}
