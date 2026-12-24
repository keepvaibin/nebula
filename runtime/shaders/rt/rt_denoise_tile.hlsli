// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The 3 x 3 about each pixel of the two signals and their guide, read once for a group of 8 x 8 (its pixels and one around) and not once for
// each pixel: 16 bytes a pixel, 1.6 KB (rt_tile.hlsli). Of a pixel that shows no surface the guide alone is read. Needs rt_denoise_common.hlsli before it.
// NEBULA_RT_DENOISE_SHORT: rt_denoise_short.hlsl makes the two signals itself, of the raw ones of a tile one pixel wider all round.
#ifndef NEBULA_RT_DENOISE_TILE_HLSLI
#define NEBULA_RT_DENOISE_TILE_HLSLI

#include "rt_tile.hlsli"

static const int kTileGroup = 8, kLitSide = kTileGroup + 2;
#ifdef NEBULA_RT_DENOISE_SHORT
static const int kTileSide = kTileGroup + 4;
#else
static const int kTileSide = kTileGroup + 2;
#endif
groupshared uint s_slot[kTileSide * kTileSide];    // the item (the guide's g, b)
groupshared uint s_facing[kTileSide * kTileSide];  // its packed normal's bits, and over them how far off it is (a half); 0: no surface, or past the picture's edge
groupshared uint2 s_light[kLitSide * kLitSide];    // the two signals (rt_denoise_common.hlsli)

#ifndef NEBULA_RT_DENOISE_SHORT
void tile_read(uint2 group, uint flat, int2 size, Texture2D<float4> guides, Texture2D<uint2> signals) {
    [loop] for (int e = int(flat); e < kTileSide * kTileSide; e += kTileGroup * kTileGroup) {
        const int2 at = int2(group) * kTileGroup - 1 + int2(e % kTileSide, e / kTileSide);
        const bool there = all(at >= 0) && all(at < size);
        const float4 guide = there ? guides.Load(int3(at, 0)) : float4(0.0f, 0.0f, 0.0f, 0.0f);
        s_slot[e] = rt_halves(guide.g, guide.b);
        s_facing[e] = guide.a != 0.0f ? rt_halves(guide.a, guide.r) : 0u;
        uint2 light = uint2(kNoLight, kNoLight);
        [branch] if (guide.a != 0.0f) {
            light = signals.Load(int3(at, 0));
        }
        s_light[e] = light;
    }
}
#endif
// The places of the pixel `at` from the group's first: in the tile, and among the two signals. Whether the one at `near` shows the surface of the one at `own`
// (rt_same_surface_now's rule).
int tile_at(int2 at) {
    const int ring = (kTileSide - kTileGroup) / 2;
    return (at.y + ring) * kTileSide + at.x + ring;
}
int lit_at(int2 at) {
    return (at.y + 1) * kLitSide + at.x + 1;
}
bool tile_same(int own, float3 normal, int near) {
    return s_facing[near] != 0u && s_slot[near] == s_slot[own] && rt_tile_faces(s_facing[near] & 0xFFFFu, s_facing[own] & 0xFFFFu, normal);
}
// Whether a pixel `by` beside another that shows the same surface (tile_same) lies on its plane too: `place` the other's in the eye's space.
bool tile_on_plane(int near, int2 pixel, int2 by, float3 place, float3 normal) {
    return abs(dot(denoise_place(pixel + by, f16tof32(s_facing[near] >> 16u)) - place, normal)) < 0.003f * -place.z + 1.0f;
}

#endif
