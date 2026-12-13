// SPDX-License-Identifier: GPL-3.0-only
// The shadow of the stage's one sun over the enhanced picture (shadow_core.hlsli): four maps, the nearest first, each laid
// out about the sun's fixed way in the stage (galaxy/render/pbr/enhanced_pbr.h), and an edge as wide as the sun's disc
// makes it. `main` reads the maps, each pixel turned its own way; `even` takes the mean of four by four pixels of one
// surface, which together hold every turn, so nothing of the pattern is left and nothing needs a frame before it.
#include "enhanced_io.hlsli"
#include "shadow_core.hlsli"

ConstantBuffer<PbrFrame> frame_ : register(b0);
Texture2D<float> depth_ : register(t0);
Texture2DArray<float> maps_ : register(t1);
Texture2D<float> raw_ : register(t2);
SamplerState near_ : register(s0);
SamplerComparisonState no_nearer_ : register(s1);
PBR_IMAGE(r8) RWTexture2D<float> seen_ : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size.xy)) {
        float seen = 1.0f;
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
            seen = pbr_sun_shadow(maps, frame_, place.at, n, pbr_turn_at(id.xy)).seen;
        }
        seen_[id.xy] = seen;
    }
}

[numthreads(8, 8, 1)]
void even(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size.xy)) {
        const int2 last = int2(frame_.size.xy) - 1;
        const float own = raw_.Load(int3(id.xy, 0));
        float least = own, most = own;
        float seen[16];
        uint k;
        for (k = 0u; k < 16u; ++k) {
            const int2 p = clamp(int2(id.xy) + int2(k & 3u, k >> 2u) - int2(1, 1), int2(0, 0), last);
            seen[k] = raw_.Load(int3(p, 0));
            least = min(least, seen[k]);
            most = max(most, seen[k]);
        }
        float mean = own;
        [branch] if (most > least) {
            // Within an edge: those on this pixel's own face.
            const PbrPlace place = pbr_place(depth_, frame_, int2(id.xy));
            const float slack = 0.004f * -place.at.z;
            float sum = 0.0f, whole = 0.0f;
            for (k = 0u; k < 16u; ++k) {
                const int2 p = clamp(int2(id.xy) + int2(k & 3u, k >> 2u) - int2(1, 1), int2(0, 0), last);
                const float off = abs(dot(pbr_place_of(depth_, frame_, p) - place.at, place.face));
                const float w = off < slack ? 1.0f : 0.0f;
                sum += seen[k] * w;
                whole += w;
            }
            mean = whole > 0.0f ? sum / whole : own;
        }
        seen_[id.xy] = mean;
    }
}
