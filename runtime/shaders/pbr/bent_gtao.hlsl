// SPDX-License-Identifier: GPL-3.0-only
// What each place of the enhanced picture sees of its surroundings and which way that lies (gtao_core.hlsli), at half the
// picture's size. `main` looks along a few slices, turned and started differently on four by four pixels and from frame to
// frame; `settle` takes the mean of four by four on one surface, then keeps the frames before it where they are the same
// place of the same shot. At a cut nothing is kept (PbrFrame::flags kPbrHistory).
//
// Out of `main`: the bent normal on the octahedral map (0 to 1) and what is seen. Out of `settle`: the same (the normal -1
// to 1) and the distance it is of.
#include "enhanced_io.hlsli"
#include "gtao_core.hlsli"

ConstantBuffer<PbrFrame> frame_ : register(b0);
Texture2D<float2> near_mean_ : register(t0);    // ssr_trace.hlsl pyramid: the nearest distance and the mean, by level
Texture2D<float4> raw_ : register(t1);
Texture2D<float2> motion_ : register(t2);       // the raster's, whole pixels since the frame before
Texture2D<float4> before_ : register(t3);
PBR_IMAGE(rgba8) RWTexture2D<float4> raw_out_ : register(u0);
PBR_IMAGE(rgba16f) RWTexture2D<float4> settled_ : register(u1);

// A half-size pixel's look.
float3 half_ray(float2 pixel) {
    return pbr_ray(float4(frame_.ray.x * 2.0f, frame_.ray.y, frame_.ray.z * 2.0f, frame_.ray.w), pixel);
}
struct Depths {
    float3 place(float2 pixel, float level) {
        const uint l = uint(level + 0.5f);
        const float size = float(1u << l);
        const int2 most = int2((frame_.size.zw + (1u << l) - 1u) >> l) - 1;
        const int2 texel = clamp(int2(floor(pixel / size)), int2(0, 0), most);
        return half_ray((float2(texel) + 0.5f) * size) * near_mean_.Load(int3(texel, l)).y;
    }
};
float3 face_at(int2 p, float3 at) {
    Depths d;
    const float2 c = float2(p) + 0.5f;
    const float3 l = at - d.place(c + float2(-1.0f, 0.0f), 0.0f), r = d.place(c + float2(1.0f, 0.0f), 0.0f) - at;
    const float3 u = at - d.place(c + float2(0.0f, -1.0f), 0.0f), w = d.place(c + float2(0.0f, 1.0f), 0.0f) - at;
    const bool2 last = p == int2(frame_.size.zw) - 1;
    const float3 n = cross(pbr_step_of(u, w, p.y == 0, last.y), pbr_step_of(l, r, p.x == 0, last.x));
    const float3 toward = -normalize(at);
    const float size = dot(n, n);
    const float3 unit_ = size > 1e-20f ? n * rsqrt(max(size, 1e-20f)) : toward;
    return dot(unit_, toward) < 0.0f ? -unit_ : unit_;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size.zw)) {
        Depths d;
        const float2 pixel = float2(id.xy) + 0.5f;
        const float3 at = d.place(pixel, 0.0f);
        float4 o = float4(0.5f, 0.5f, 1.0f, 1.0f);
        [branch] if (-at.z < kPbrFarAway * 0.5f) {
            const float3 n = face_at(int2(id.xy), at);
            // The turns of six frames fill each slice's wedge between them.
            const float later = float(frame_.number % 6u) / 6.0f;
            const PbrOcclusion seen = pbr_occlusion(d, pixel, at, n, frame_.occlusion.x, frame_.occlusion.y, 0.5f / abs(frame_.ray.x),
                                                    frac(pbr_turn_of(id.x, id.y) + later), frac(pbr_turn_of(id.y + 1u, id.x + 2u) + later * 0.5f),
                                                    uint(frame_.occlusion.z), uint(frame_.occlusion.w));
            o = float4(pbr_octa(seen.bent) * 0.5f + 0.5f, seen.seen, 1.0f);
        }
        raw_out_[id.xy] = o;
    }
}

[numthreads(8, 8, 1)]
void settle(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size.zw)) {
        Depths d;
        const int2 last = int2(frame_.size.zw) - 1;
        const float3 at = d.place(float2(id.xy) + 0.5f, 0.0f);
        const float away = -at.z;
        float4 o = float4(0.0f, 0.0f, 1.0f, 0.0f);
        [branch] if (away < kPbrFarAway * 0.5f) {
            const float3 n = face_at(int2(id.xy), at);
            const float slack = 0.02f * away;
            float3 bent = float3(0.0f, 0.0f, 0.0f);
            float sum = 0.0f, whole = 0.0f, least = 1.0f, most = 0.0f;
            for (uint k = 0u; k < 16u; ++k) {
                const int2 p = clamp(int2(id.xy) + int2(k & 3u, k >> 2u) - int2(1, 1), int2(0, 0), last);
                const float4 r = raw_.Load(int3(p, 0));
                const float off = abs(dot(d.place(float2(p) + 0.5f, 0.0f) - at, n));
                const float w = off < slack ? 1.0f - 0.9f * off / slack : 0.0f;
                sum += r.z * w;
                whole += w;
                bent += pbr_unocta(r.xy * 2.0f - 1.0f) * w;
                least = w > 0.0f ? min(least, r.z) : least;
                most = w > 0.0f ? max(most, r.z) : most;
            }
            float seen = whole > 0.0f ? sum / whole : 1.0f;
            bent = dot(bent, bent) > 1e-6f ? normalize(bent) : n;
            // The same place in the frame before, if that was of this shot.
            const uint2 full = min(id.xy * 2u, frame_.size.xy - 1u);
            const float2 was = (float2(id.xy) + 0.5f) - motion_.Load(int3(full, 0)) * 0.5f;
            const int2 was_at = int2(floor(was));
            const bool there = all(was_at >= int2(0, 0)) && all(was_at <= last) && (frame_.flags & kPbrHistory) != 0u;
            const float4 b = before_.Load(int3(clamp(was_at, int2(0, 0), last), 0));
            const float held = there && b.w > 0.0f ? saturate(1.0f - abs(b.w / away - 1.0f) * 20.0f) : 0.0f;
            seen = pbr_occlusion_kept(seen, least, most, b.z, held);
            bent = normalize(lerp(bent, pbr_unocta(b.xy), kPbrAoHeld * held) + n * 1e-3f);
            o = float4(pbr_octa(bent), seen, min(away, 65000.0f));
        }
        settled_[id.xy] = o;
    }
}
