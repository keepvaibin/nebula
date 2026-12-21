// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The sun filter's first pass (plan 7.3): each 16 x 16 tile of the picture, one group a tile, says whether its rays
// all met the same kind of thing on the way to the sun: nothing (0: all lit), something solid (0.5: all shadowed),
// blended things only (0.25: a tinted shadow, one value a caster), or more than one kind (1: a penumbra or an edge
// there, where one ray a pixel is a coin toss between them). By what was met, not by V against a threshold: the edge of
// a red crystal's shadow on lit ground (V 0.3 beside 1) or on a solid one (0.3 beside 0) is a penumbra too, and a
// smooth tint (water's caustics, a cloud's alpha) is not. A tint that jumps from pixel to pixel (kGrainy of them past
// kJump from the two beside them) is rays that disagree, a penumbra's too: copied through, it was one ray's noise.
// The later passes take a pixel as penumbra where its tile or one next to it is (a dilation by one tile); everywhere else
// they copy V through, which is most of the screen and what makes the filter cheap.
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"

Texture2D<float4> g_sun_raw : register(t9);
Texture2D<float4> g_guide : register(t11);
RT_FORMAT(r8) RWTexture2D<float> g_tiles : register(u0);

groupshared uint g_kinds;   // bit 0 nothing met, 1 something solid, 2 blended things that tint
groupshared uint g_jumps;   // tinted pixels that jump from the two beside them
static const uint kGrainy = 12u;
static const float kJump = 0.08f;

// V at a tinted pixel against the mean of the two beside it on its surface, across or down: a slope or a fold is under the
// least of the two ways' jumps, rays that disagree are past both. A way that leaves the picture or the surface says nothing, and the
// other is asked alone; with neither, 0.
float jump_at(int2 at, float v, float4 guide, int2 size) {
    float least = 1.0f;
    bool asked = false;
    for (int way = 0; way < 2; ++way) {
        const int2 step_ = way == 0 ? int2(1, 0) : int2(0, 1);
        const int2 a = at - step_, b = at + step_;
        if (any(a < 0) || any(b >= size)) {
            continue;
        }
        const float4 guide_a = g_guide.Load(int3(a, 0)), guide_b = g_guide.Load(int3(b, 0));
        if (guide_a.a == 0.0f || guide_b.a == 0.0f || any(guide_a.gb != guide.gb) || any(guide_b.gb != guide.gb)) {
            continue;
        }
        const float beside = dot(g_sun_raw.Load(int3(a, 0)).rgb + g_sun_raw.Load(int3(b, 0)).rgb, (1.0f / 6.0f).xxx);
        least = min(least, abs(v - beside));
        asked = true;
    }
    return asked ? least : 0.0f;
}

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint index : SV_GroupIndex) {
    if (index == 0u) {
        g_kinds = 0u;
        g_jumps = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    uint width, height;
    g_sun_raw.GetDimensions(width, height);
    if (id.x < width && id.y < height && g_guide.Load(int3(id.xy, 0)).a != 0.0f) {
        // rt_sun.hlsl: rgb 0 where a solid stood, 1 where nothing took any of the sun (nothing met, a surface turned
        // from the sun, or only blended things that let all of it through), else what blended things let through.
        const float4 asked = g_sun_raw.Load(int3(id.xy, 0));
        const float3 v = asked.rgb;
        // A face turned from the sun (kSunUnasked) is of no kind: no edge stands between it and what is beside it.
        const uint kind = asked.a < 0.0f ? 0u : all(v == 0.0f) ? 2u : all(v == 1.0f) ? 1u : 4u;
        InterlockedOr(g_kinds, kind);
        if (kind == 4u && jump_at(int2(id.xy), dot(v, (1.0f / 3.0f).xxx), g_guide.Load(int3(id.xy, 0)), int2(width, height)) > kJump) {
            InterlockedAdd(g_jumps, 1u);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (index == 0u) {
        const uint kinds = g_kinds;
        g_tiles[group.xy] = countbits(kinds) > 1u || g_jumps >= kGrainy ? 1.0f : kinds == 2u ? 0.5f : kinds == 4u ? 0.25f : 0.0f;
    }
}
