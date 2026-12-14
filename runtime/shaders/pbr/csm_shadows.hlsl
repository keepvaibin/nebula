// SPDX-License-Identifier: GPL-3.0-only
// The shadow of the stage's one sun over the enhanced picture (shadow_core.hlsli): four maps, the nearest first, each laid
// out about the sun's fixed way in the stage (galaxy/render/pbr/enhanced_pbr.h), and an edge as wide as the sun's disc
// makes it. `main` reads the maps, each pixel turned its own way, and keeps how wide the edge is there; `even` takes the
// mean of four by four pixels of one surface, which together hold every turn, so nothing of the pattern is left and nothing
// needs a frame before it. A pixel farther off than the edge is wide is no part of that edge: a sharp shadow stays sharp.
#include "enhanced_io.hlsli"
#include "shadow_core.hlsli"

ConstantBuffer<PbrFrame> frame_ : register(b0);
Texture2D<float> depth_ : register(t0);
Texture2DArray<float> maps_ : register(t1);
Texture2D<float2> raw_ : register(t2);
SamplerState near_ : register(s0);
SamplerComparisonState no_nearer_ : register(s1);
PBR_IMAGE(rg8) RWTexture2D<float2> raw_out_ : register(u0);
PBR_IMAGE(r8) RWTexture2D<float> seen_ : register(u1);

// An edge's width in eight bits, by its root: up to so many of the pixels' own widths at its distance.
static const float kWidest = 64.0f;
float width_kept(float units, float away) { return sqrt(saturate(units / (kWidest * away * abs(frame_.ray.x)))); }
float width_of(float kept, float away) { return kept * kept * kWidest * away * abs(frame_.ray.x); }

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size.xy)) {
        float2 seen = float2(1.0f, 0.0f);
        const float depth = depth_.Load(int3(id.xy, 0));
        [branch] if (!pbr_nothing(frame_.depth, depth) && (frame_.flags & kPbrSunMapped) != 0u) {
            const PbrPlace place = pbr_place(depth_, frame_, int2(id.xy));
            // Looked up from the side the sun is on: a leaf's far side is lit through the leaf, and a body's far side lies
            // behind its own near one.
            const float3 n = dot(place.face, frame_.sun.xyz) < 0.0f ? -place.face : place.face;
            PbrSunMaps maps;
            maps.maps = maps_;
            maps.near_ = near_;
            maps.no_nearer = no_nearer_;
            const PbrShadow shadow = pbr_sun_shadow(maps, frame_, place.at, n, pbr_turn_at(id.xy));
            seen = float2(shadow.seen, width_kept(shadow.wide, -place.at.z));
        }
        raw_out_[id.xy] = seen;
    }
}

[numthreads(8, 8, 1)]
void even(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size.xy)) {
        const int2 last = int2(frame_.size.xy) - 1;
        const float own = raw_.Load(int3(id.xy, 0)).x, wide = raw_.Load(int3(id.xy, 0)).y;
        float least = own, most = own;
        float2 seen[16];
        uint k;
        for (k = 0u; k < 16u; ++k) {
            const int2 p = clamp(int2(id.xy) + int2(k & 3u, k >> 2u) - int2(1, 1), int2(0, 0), last);
            seen[k] = raw_.Load(int3(p, 0));
            least = min(least, seen[k].x);
            most = max(most, seen[k].x);
        }
        float mean = own;
        [branch] if (most > least) {
            // Within an edge: those on this pixel's own face, as far as the wider of the two edges goes.
            const PbrPlace place = pbr_place(depth_, frame_, int2(id.xy));
            const float slack = 0.004f * -place.at.z;
            float sum = own, whole = 1.0f;
            for (k = 0u; k < 16u; ++k) {
                const int2 p = clamp(int2(id.xy) + int2(k & 3u, k >> 2u) - int2(1, 1), int2(0, 0), last);
                const float3 from = pbr_place_of(depth_, frame_, p) - place.at;
                const float far_ = length(from), reach = width_of(max(wide, seen[k].y), -place.at.z);
                const float w = k != 5u && abs(dot(from, place.face)) < slack ? saturate(2.0f - 2.0f * far_ / max(reach, 1e-3f)) : 0.0f;
                sum += seen[k].x * w;
                whole += w;
            }
            mean = sum / whole;
        }
        seen_[id.xy] = mean;
    }
}
