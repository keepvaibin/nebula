// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The visibility buffer the surface pass reads (t6, rt_common.hlsli g_item_map): what the raster drew on each pixel,
// looked up, never guessed (audit 02 2.5; galaxy/render/rt/vis_buffer.h). The raster writes, for every pixel it draws, the
// draw's frame list item from 1 and its triangle (program.hlsli NATIVE_VIS, each draw's own programs in their vis form:
// SV_PrimitiveID, the structure's own triangle number); this pass takes that word (t8, RtFrameInput::vis) through the
// frame's list map to the tracer's item as the pixel's surface. No camera ray is traced, the drawn depth is
// not compared with anything, and no slack exists: a curved surface's pixel names the curved triangle the raster drew,
// so no pixel of it can name another surface or none (the black diamonds, hexagons and neon grass of audit 02 1.2-1.3
// were the old depth-slack test's), and a planet needs no bulge allowance.
// A pixel names nothing where nothing was drawn, outside the viewport, for a list item past the map or one the tracer
// holds no item for, for an item past the frame's table (counted: never another item's) and for an item whose mesh the
// tracer cannot read (no arena: its pixel keeps the frame's own light, as every surface the tracer does not hold).
// The clear layer's (g_pass.x 1: core/rt_walk.h "primary-vis-clear") lists its tiles too, by what they hold (rt_clear_tiles.hlsli), and
// says in its guide where it has no surface: its passes run on those tiles alone. It is its first interface as the raster drew it (t8,
// RtFrameInput::water_vis, the same word: the clear draws' own programs in their vis form, the nearest by a depth of its
// own, render_core's walk_water_vis), named through the same map.
// Where the stage's traced rings take a body of water (g_pass.y 1: a frame with rings placed), the clear layer names them
// in place of the game's own sea draws (rt_water_vis.hlsli): a raster word that names a draw of such a body
// (kItemRinged) is dropped, and the eye's ray met with the rings names the nearer of them and the raster's own clear
// surface (glass, ice, water no ring takes), by the distance along the ray to each. The opaque layer is the raster's
// word looked up alone.
// Both read the frame's visibility table at t3 from byte g_pass.w (in these passes alone; rt_walk.h rt_vis_table_write):
// the items in the frame's table, the water slots given and each slot's item (rt::WaterSlots), the list map's count,
// then by frame list item the tracer's item from 1 (0: none; RtWalk::frame_vis_items).
#define VIS_BUFFER_WORDS_ONLY
#include "rt_common.hlsli"
#include "vis_buffer.hlsl"
#include "rt_water_vis.hlsli"
#define RT_CLEAR_TILES_WRITTEN
#include "rt_clear_tiles.hlsli"

RT_FORMAT(rg32ui) RWTexture2D<uint2> g_vis : register(u0);
RT_FORMAT(r32ui) RWTexture2D<uint> g_tile_list : register(u1);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_layer_guide : register(u2);
// kTileCountBytes a kind, then a word a kind for each block of tiles: a bit a tile that holds the kind, the tiles that told so from bit 16.
// Started over by the opaque layer's pass: it runs first.
RWByteAddressBuffer g_tile_counts : register(u9);
// What the raster drew (vis_buffer.h kVisFormat; the clear layer: kWaterVisFormat, the same word).
Texture2D<uint2> g_raster_vis : register(t8);
uint table_items() { return g_drops.Load(g_pass.w); }
uint water_slots() { return g_drops.Load(g_pass.w + 4u); }
uint list_at() { return g_pass.w + 8u + water_slots() * 4u; }
uint list_items() { return g_drops.Load(list_at()); }

// A raster word (the frame list item from 1, the triangle) taken to the tracer's item and triangle (vis_buffer.h
// vis_list_lookup): false where nothing was drawn, for a list item past the map or one the tracer holds no item for.
bool list_lookup(uint2 word, out uint item, out uint primitive) {
    item = 0u;
    primitive = kItemNoTriangle;
    if (word.x == 0u || word.x > list_items()) {
        return false;
    }
    const uint mapped = g_drops.Load(list_at() + 4u + (word.x - 1u) * 4u);
    item = mapped != 0u ? mapped - 1u : 0u;
    primitive = mapped != 0u ? word.y : kItemNoTriangle;
    return mapped != 0u;
}

// Whether the tracer can read item `item`'s triangles (item word 2: its arena, kMeshNone and over none).
bool item_has_mesh(uint item) { return g_items.Load(g_at.x + item * kItemBytes + 8u) < kMeshNone; }

static const uint kTileBlocksMost = 16384u;  // rt_walk.h kRtTileBlocks
uint block_at(uint2 block, uint width) { return block.y * ((width + kTileBlock - 1u) / kTileBlock) + block.x; }
uint block_words(uint2 block, uint width) { return kTileKinds * (kTileCountBytes + 4u * block_at(block, width)); }
// A word a block after all of those: the tiles that hold any of the clear layer, a bit each, and from bit 16 those that did the frame before. The layer's
// picture is drawn over the scene by its cover: a tile the layer has left is listed once more, and the filter over time (rt_clear_time.hlsl) empties it.
uint held_word(uint2 block, uint width) { return kTileKinds * (kTileCountBytes + 4u * kTileBlocksMost) + 4u * block_at(block, width); }
bool held_before(uint2 tile, bool holds, uint2 tiles) {
    const uint bit = 1u << (tile.y % kTileBlock * kTileBlock + tile.x % kTileBlock);
    uint held;
    g_tile_counts.InterlockedOr(held_word(tile / kTileBlock, tiles.x), holds ? bit : 0u, held);
    return (held >> 16u & bit) != 0u;
}
// The last tile of a block to tell what it holds lists the block's.
void list_tile(uint2 tile, uint kinds, uint2 tiles) {
    const uint2 block = tile / kTileBlock, held = min(tiles - block * kTileBlock, kTileBlock), in_ = tile % kTileBlock;
    for (uint kind = 0u; kind < kTileKinds; ++kind) {
        uint told;
        const uint tells = 1u << 16u | (kinds >> kind & 1u) << (in_.y * kTileBlock + in_.x);
        g_tile_counts.InterlockedAdd(block_words(block, tiles.x) + kind * 4u, tells, told);
        told += tells;
        const uint counts = kind * kTileCountBytes, listed = countbits(told & 0xFFFFu);
        if (told >> 16u != held.x * held.y || listed == 0u) {
            continue;
        }
        uint at;
        g_tile_counts.InterlockedAdd(counts, listed, at);
        const uint rows = (at + listed + kTileRow - 1u) / kTileRow - (at + kTileRow - 1u) / kTileRow;  // of groups, that begin in it
        g_tile_counts.InterlockedAdd(counts + 8u, rows);
        g_tile_counts.InterlockedAdd(counts + 20u, 2u * rows);
        g_tile_counts.InterlockedAdd(counts + 32u, 2u * rows);
        for (uint left = told & 0xFFFFu; left != 0u; left &= left - 1u) {
            const uint next = firstbitlow(left);
            const uint2 named = block * kTileBlock + uint2(next % kTileBlock, next / kTileBlock);
            g_tile_list[uint2(at % tiles.x, at / tiles.x + kind * tiles.y)] = named.x | named.y << 16u;
            ++at;
        }
    }
}

groupshared bool s_eye_under;  // water_eye_under: one look a tile, on a frame of halves alone
groupshared float s_sheet_over;  // water_sheet_over: the same, on one of a drawn sheet

// Names a pixel; what it holds of the clear layer, a bit a kind.
uint vis_pixel(uint3 id) {
    uint width, height;
    g_vis.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return 0u;
    }
    const float2 centre = float2(id.xy) + 0.5f;
    const uint2 drawn = g_raster_vis.Load(int3(id.xy, 0));
    uint item, primitive;
    bool named = list_lookup(drawn, item, primitive);
    // An item the frame's table does not hold is refused, never read as another's (counter 31 counts what names nothing).
    named = named && in_viewport(centre) && item < table_items() && item_has_mesh(item);
    if (g_pass.x == 0u && (g_more.z & kRtPassCounts) != 0u) {
        // The scene's pixels the tracer names (30) and all others (31); of those the sky's, a dome's or where nothing is drawn (36),
        // and a thing drawn in the depth that no item names (37).
        const bool sky = named ? (g_items.Load(g_at.x + item * kItemBytes + 4u) & kItemSky) != 0u : rt_far(g_depth, g_depth_map.Load(int3(id.xy, 0)));
        // Each counter by a sum of its own: one count for both of a pair puts a wave's pixels all in its first lane's counter.
        rt_count_sum(30u, named && !sky ? 1u : 0u);
        rt_count_sum(31u, named && !sky ? 0u : 1u);
        rt_count_sum(36u, sky ? 1u : 0u);
        rt_count_sum(37u, named || sky ? 0u : 1u);
    }
    // A sheet of water before the lens is behind the look, which begins on its other side.
    [branch] if (named && g_pass.x == 1u && rt_eye_sheet() && (g_items.Load(g_at.x + item * kItemBytes + 44u) & 255u) == kClassWater) {
        named = water_vis_drawn_t(centre, item, primitive) >= kEyeLens;
    }
    uint2 word = named ? uint2(item + 1u, primitive) : uint2(0u, kItemNoTriangle);
    [branch] if (g_pass.x == 1u && g_pass.y == 1u && in_viewport(centre)) {
        // The water the rings take: a draw of it is never named; the rings are, where nothing the raster drew of the
        // clear layer stands nearer. An effect's bubbles, which no raster draws as spheres, are found the same way.
        if (named && (g_items.Load(g_at.x + item * kItemBytes + 4u) & kItemRinged) != 0u) {
            word = uint2(0u, kItemNoTriangle);
            named = false;
        }
        uint ring_item, ring_triangle;
        float ring_t;
        bool ring_under;
        if (water_rings_seen(centre, water_vis_reach(-place_at(int2(id.xy)).z), table_items(), ring_item, ring_triangle, ring_t, ring_under) &&
            (!named || ring_t < water_vis_drawn_t(centre, item, primitive))) {
            // On a frame of halves the distance's last bit is the side the look came from (rt_clear_under).
            const uint away = rt_eye_halves() ? (asuint(ring_t) & ~1u) | (ring_under ? 1u : 0u) : asuint(ring_t);
            word = uint2(ring_item + 1u, ring_triangle == kItemNoTriangle ? kVisRingHit | away : ring_triangle);
        }
    }
    g_vis[id.xy] = word;
    if (g_pass.x == 0u) {
        return 0u;
    }
    if (word.x == 0u) {
        // On a frame of halves the guide of a pixel that meets nothing clear holds the side its look begins on (rt_common.hlsli rt_empty_under).
        bool under = false;
        [branch] if (rt_eye_sheet()) {
            under = water_sheet_begins_under(centre, s_sheet_over);
        } else if (g_pass.y == 1u && rt_eye_halves()) {
            under = water_begins_under(centre, table_items(), s_eye_under);
        }
        g_layer_guide[id.xy] = float4(0.0f, under ? 1.0f : 0.0f, 0.0f, 0.0f);
        return 0u;
    }
    const uint klass = g_items.Load(g_at.x + (word.x - 1u) * kItemBytes + 44u) & 255u;
    return 1u << kTilesAny | (klass == kClassWater ? 1u << kTilesWater : klass == kClassGlass ? 1u << kTilesGlass : klass == kClassWaterFoam ? 1u << kTilesFall : 0u);
}

groupshared uint s_kinds;

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint flat : SV_GroupIndex) {
    uint2 tiles;
    g_vis.GetDimensions(tiles.x, tiles.y);
    tiles = (tiles + kTileSide - 1u) / kTileSide;
    if (flat == 0u) {
        s_kinds = 0u;
        s_eye_under = false;
        s_sheet_over = kNoSheet;
        [branch] if (g_pass.x == 1u && rt_eye_sheet()) {
            s_sheet_over = water_sheet_over(table_items());
        } else if (g_pass.x == 1u && g_pass.y == 1u && rt_eye_halves()) {
            s_eye_under = water_eye_under(table_items());
        }
        for (uint kind = 0u; g_pass.x == 0u && all(group.xy == 0u) && kind < kTileKinds; ++kind) {
            g_tile_counts.Store4(kind * kTileCountBytes, uint4(0u, kTileRow, 0u, 1u));
            g_tile_counts.Store3(kind * kTileCountBytes + 16u, uint3(kTileRow, 0u, 1u));
            g_tile_counts.Store3(kind * kTileCountBytes + 28u, uint3(2u * kTileRow, 0u, 1u));
        }
        if (g_pass.x == 0u && all(group.xy % kTileBlock == 0u)) {
            g_tile_counts.Store4(block_words(group.xy / kTileBlock, tiles.x), uint4(0u, 0u, 0u, 0u));
            const uint held = held_word(group.xy / kTileBlock, tiles.x);
            g_tile_counts.Store(held, g_tile_counts.Load(held) << 16u);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    const uint kinds = vis_pixel(id);
    if (kinds != 0u) {
        InterlockedOr(s_kinds, kinds);
    }
    GroupMemoryBarrierWithGroupSync();
    // g_pass.z 1: what stands in the layer's picture off its tiles is not known (its filter over time did not run the frame before, or runs in none): every tile.
    if (flat == 0u && g_pass.x != 0u && all(group.xy < tiles)) {
        const bool left = held_before(group.xy, s_kinds != 0u, tiles);
        list_tile(group.xy, s_kinds | (left || g_pass.z != 0u ? 1u << kTilesAny : 0u), tiles);
    }
}
