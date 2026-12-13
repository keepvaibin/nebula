// SPDX-License-Identifier: GPL-3.0-only
// What the enhanced picture's mirrors show of the picture itself (ssr_core.hlsli), at half its size.
//   pyramid  the depths' levels: the nearest distance of each texel (what a look is marched over) and the mean of what
//            stands there on one surface (what bent_gtao.hlsl reads); one level a dispatch, the first from the depth target
//            (pyramid_first)
//   main     each pixel's mirrored look marched over the levels, and the light of the frame before where it ended, at the
//            level a rough surface's cone is as wide as; the light times its share, and the share
//   keep     the picture's light and its levels, for the next frame's `main`; one level a dispatch
// The frame before is read only within a shot (PbrFrame::flags kPbrHistory); without it nothing is found and the mirrors
// take the surroundings, as they do for the rest of every share (enhanced_shade.hlsl).
#include "enhanced_core.hlsli"
#include "enhanced_io.hlsli"

// One level's work (b1).
struct PbrStep {
    uint2 from;       // the read level's texels
    uint2 to;         // the written one's
    uint level;       // written: 0 the first
    uint3 free_;
};

ConstantBuffer<PbrFrame> frame_ : register(b0);
ConstantBuffer<PbrStep> step_ : register(b1);
Texture2D<float> depth_ : register(t0);
Texture2D<float2> near_mean_ : register(t1);
Texture2D<uint> face_ : register(t2);
Texture2D<float4> numbers_ : register(t3);
Texture2D<float2> motion_ : register(t4);
Texture2D<float4> light_ : register(t5);        // main: the frame before's, with its levels; keep: the level above
SamplerState linear_ : register(s0);
PBR_IMAGE(rg32f) RWTexture2D<float2> level_ : register(u0);
PBR_IMAGE(rgba16f) RWTexture2D<float4> out_ : register(u1);

// One texel of a level from the four under it: the nearest of them, and the mean of those on the farthest one's surface.
// What stands in front by more than a tenth is another thing, and a mean across the two would be a place where nothing is.
float2 four_in_one(float2 four[4]) {
    const float nearest = min(min(four[0].x, four[1].x), min(four[2].x, four[3].x));
    const float farthest = max(max(four[0].y, four[1].y), max(four[2].y, four[3].y));
    const float solid = farthest < kPbrFarAway * 0.5f ? farthest : nearest;
    float sum = 0.0f, whole = 0.0f;
    for (uint k = 0u; k < 4u; ++k) {
        const float w = abs(four[k].y - solid) < 0.1f * solid ? 1.0f : 0.0f;
        sum += four[k].y * w;
        whole += w;
    }
    return float2(nearest, whole > 0.0f ? sum / whole : solid);
}
uint2 one_of_four(uint2 at, uint k) { return min(at * 2u + uint2(k & 1u, k >> 1u), step_.from - 1u); }

[numthreads(8, 8, 1)]
void pyramid_first(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < step_.to)) {
        float2 four[4];
        for (uint k = 0u; k < 4u; ++k) {
            const float d = depth_.Load(int3(one_of_four(id.xy, k), 0));
            const float away = pbr_nothing(frame_.depth, d) ? kPbrFarAway : pbr_away(frame_.depth, d);
            four[k] = float2(away, away);
        }
        level_[id.xy] = four_in_one(four);
    }
}

[numthreads(8, 8, 1)]
void pyramid(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < step_.to)) {
        float2 four[4];
        for (uint k = 0u; k < 4u; ++k) {
            four[k] = near_mean_.Load(int3(one_of_four(id.xy, k), 0));
        }
        level_[id.xy] = four_in_one(four);
    }
}

struct Depths {
    float near_(int x, int y, uint level) { return near_mean_.Load(int3(x, y, level)).x; }
};

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size.zw)) {
        float4 o = float4(0.0f, 0.0f, 0.0f, 0.0f);
        const float away = near_mean_.Load(int3(id.xy, 0)).x;
        const uint2 full = min(id.xy * 2u, frame_.size.xy - 1u);
        const float rough = numbers_.Load(int3(full, 0)).a;
        const float smooth_ = pbr_ssr_rough(rough, frame_.reflection.z, frame_.reflection.w);
        [branch] if ((frame_.flags & kPbrHistory) != 0u && away < kPbrFarAway * 0.5f && smooth_ > 0.0f) {
            const float4 ray = float4(frame_.ray.x * 2.0f, frame_.ray.y, frame_.ray.z * 2.0f, frame_.ray.w);
            const float3 at = pbr_ray(ray, float2(id.xy) + 0.5f) * away;
            const float3 n = pbr_face_of(face_.Load(int3(full, 0)));
            const float3 look = normalize(at);
            const float3 way = reflect(look, n);
            uint width, height, levels;
            near_mean_.GetDimensions(0u, width, height, levels);
            Depths d;
            const PbrFound found = pbr_ssr_march(d, ray, frame_.size.z, frame_.size.w, levels, at, way, frame_.reflection.x, frame_.reflection.y);
            [branch] if (found.share > 0.0f) {
                // Where what was met stood in the frame before, and its light there.
                const uint2 met = min(uint2(found.pixel * 2.0f), frame_.size.xy - 1u);
                const float2 was = (found.pixel * 2.0f - motion_.Load(int3(met, 0))) / float2(frame_.size.xy);
                const float2 in_ = saturate(min(was, 1.0f - was) * 20.0f);
                const float level = pbr_cone_level(found.length_, rough, found.distance_, 0.5f / abs(frame_.ray.x));
                const float share = found.share * smooth_ * in_.x * in_.y * pbr_ssr_shown(pbr_face_of(face_.Load(int3(met, 0))), way);
                const float3 light = max(light_.SampleLevel(linear_, was, level).rgb, 0.0f);
                o = float4(min(light, 65000.0f) * share, share);
            }
        }
        out_[id.xy] = o;
    }
}

[numthreads(8, 8, 1)]
void keep(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < step_.to)) {
        // The mean of four, a pixel brighter than the rest held to them, so that one spark is not a moving disc in every
        // rough mirror.
        float3 sum = float3(0.0f, 0.0f, 0.0f);
        float whole = 0.0f;
        for (uint k = 0u; k < 4u; ++k) {
            const float3 c = light_.Load(int3(one_of_four(id.xy, k), 0)).rgb;
            const float3 held = all(isfinite(c)) ? max(c, 0.0f) : float3(0.0f, 0.0f, 0.0f);
            const float w = step_.level == 0u ? 1.0f / (1.0f + pbr_luminance(held)) : 1.0f;
            sum += held * w;
            whole += w;
        }
        out_[id.xy] = float4(sum / whole, 1.0f);
    }
}
