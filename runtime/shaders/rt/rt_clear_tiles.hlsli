// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The tiles of 16 x 16 pixels that hold any of the clear layer, listed by rt_primary_vis.hlsl, a list a kind; the layer's passes run on
// them alone (core/rt_walk.h RtGrid::ClearTiles). Over the whole picture a pass with nothing to do took .1 to .15 ms at native 4K.
// The last row of groups runs past the list's end: what stands there is a tile named twice, or one with nothing of the kind, and each
// pixel comes out the same.
#ifndef RT_CLEAR_TILES_HLSLI
#define RT_CLEAR_TILES_HLSLI

static const uint kTileSide = 16u, kTileRow = 32u;  // pixels a side; tiles a row of groups
static const uint kTilesAny = 0u, kTilesWater = 1u, kTilesGlass = 2u, kTilesFall = 3u, kTileKinds = 4u;
static const uint kTileCountBytes = 40u;  // a kind's tiles, then its groups of 16 x 16, 16 x 8 and 8 x 8 pixels (rt_walk.h)
// Tiles are listed a block of 4 x 4 at a time: rays that start side by side run side by side. Listed one by one as their groups
// ended, the eye's look through the sea's surface took 6.2 ms at native 4K, 5.6 over the picture's rows.
static const uint kTileBlock = 4u;

#ifndef RT_CLEAR_TILES_WRITTEN
Texture2D<uint> g_clear_tiles : register(t19);

uint2 clear_tile(uint kind, uint at) {
    uint width, height;
    g_clear_tiles.GetDimensions(width, height);
    height /= kTileKinds;
    const uint tile = at < width * height ? g_clear_tiles.Load(int3(at % width, at / width + kind * height, 0)) : 0xFFFFFFFFu;
    return uint2(tile & 0xFFFFu, tile >> 16u);  // (none: off the picture)
}
// Where a thread of an 8 x 8 group stands on the picture, or on the checkerboard's grid of half its width (`halved`).
uint3 clear_tile_thread(uint kind, uint2 group, uint2 within, bool halved) {
    const uint2 parts = uint2(halved ? 1u : 2u, 2u);  // groups a tile
    const uint2 tile = clear_tile(kind, group.y / parts.y * kTileRow + group.x / parts.x);
    return uint3((tile * parts + group % parts) * 8u + within, 0u);
}
#endif

#endif
