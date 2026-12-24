// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The 3 x 3 about each pixel of two signals and their guide, read once for a group (its pixels and one around) and not once for
// each pixel: 24 bytes a pixel, 2.4 KB for 8 x 8 and 7.6 for 16 x 16. Needs rt_denoise_common.hlsli and the group's side, RT_TILE_GROUP, before it.
#ifndef NEBULA_RT_DENOISE_TILE_HLSLI
#define NEBULA_RT_DENOISE_TILE_HLSLI

#include "rt_tile.hlsli"

static const int kTileSide = RT_TILE_GROUP + 2;
groupshared uint s_slot[kTileSide * kTileSide];     // the item (the guide's g, b)
groupshared uint s_facing[kTileSide * kTileSide];   // its packed normal's bits; 0: no surface, or past the picture's edge
groupshared uint2 s_diffuse[kTileSide * kTileSide];
groupshared uint2 s_specular[kTileSide * kTileSide];

void tile_read(uint2 group, uint flat, int2 size, Texture2D<float4> guides, Texture2D<float4> diffuse, Texture2D<float4> specular) {
    for (int e = int(flat); e < kTileSide * kTileSide; e += RT_TILE_GROUP * RT_TILE_GROUP) {
        const int2 at = int2(group) * RT_TILE_GROUP - 1 + int2(e % kTileSide, e / kTileSide);
        const bool there = all(at >= 0) && all(at < size);
        const float4 guide = there ? guides.Load(int3(at, 0)) : float4(0.0f, 0.0f, 0.0f, 0.0f);
        s_slot[e] = rt_halves(guide.g, guide.b);
        s_facing[e] = f32tof16(guide.a);
        s_diffuse[e] = there ? rt_halves4(diffuse.Load(int3(at, 0))) : uint2(0u, 0u);
        s_specular[e] = there ? rt_halves4(specular.Load(int3(at, 0))) : uint2(0u, 0u);
    }
}
// The tile's place of the group's pixel `local`; whether the one at `near` shows the surface of the one at `own` (rt_same_surface_now's rule).
int tile_at(uint2 local) {
    return (int(local.y) + 1) * kTileSide + int(local.x) + 1;
}
bool tile_same(int own, float3 normal, int near) {
    return s_facing[near] != 0u && s_slot[near] == s_slot[own] && rt_tile_faces(s_facing[near], s_facing[own], normal);
}

#endif
