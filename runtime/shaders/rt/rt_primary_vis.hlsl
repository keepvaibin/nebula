// SPDX-License-Identifier: GPL-3.0-only
// The visibility buffer the surface pass reads (t6, rt_common.hlsli g_item_map): what the raster drew on each pixel,
// looked up, never guessed (audit 02 2.5; galaxy/render/rt/vis_buffer.h). The raster writes, for every pixel it draws, the
// draw's item from 1 and its triangle (vis_buffer.hlsl vis_ps: SV_PrimitiveID, the structure's own triangle number);
// this pass takes that word (t8, RtFrameInput::vis) as the pixel's surface. No camera ray is traced, the drawn depth is
// not compared with anything, and no slack exists: a curved surface's pixel names the curved triangle the raster drew,
// so no pixel of it can name another surface or none (the black diamonds, hexagons and neon grass of audit 02 1.2-1.3
// were the old depth-slack test's), and a planet needs no bulge allowance.
// A pixel names nothing where nothing was drawn, outside the viewport, for an item past the frame's table (counted:
// never another item's) and for an item whose mesh the tracer cannot read (no arena: its pixel keeps the frame's own
// light, as every surface the tracer does not hold).
// The clear layer's (g_pass.x 1: core/rt_walk.h "primary-vis-clear"): its first interface as the raster drew it (t8,
// RtFrameInput::water_vis, R32UI read through .x: vis_buffer.hlsl water_vis_ps, its slot among the frame's water and
// glass items and its triangle, the nearest by a depth of its own), the slot named through the frame's slot table.
// Both read the frame's visibility table at t3 from byte g_pass.w (in these passes alone; rt_walk.cpp): the items in the frame's
// table, the water slots given, then the item of each slot (rt::WaterSlots).
#define VIS_BUFFER_WORDS_ONLY
#include "rt_common.hlsli"
#include "vis_buffer.hlsl"

RT_FORMAT(rg32ui) RWTexture2D<uint2> g_vis : register(u0);
// What the raster drew (vis_buffer.h kVisFormat; the clear layer: kWaterVisFormat, one uint read as .x).
Texture2D<uint2> g_raster_vis : register(t8);
// No triangle named (rt_surface.hlsl kItemNoTriangle).
static const uint kItemNoTriangle = 0xFFFFFFFFu;
uint table_items() { return g_drops.Load(g_pass.w); }
uint water_slots() { return g_drops.Load(g_pass.w + 4u); }
uint water_item(uint slot) { return g_drops.Load(g_pass.w + 8u + slot * 4u); }

// Whether the tracer can read item `item`'s triangles (item word 2: its arena, kMeshNone and over none).
bool item_has_mesh(uint item) { return g_items.Load(g_at.x + item * kItemBytes + 8u) < kMeshNone; }

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_vis.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const float2 centre = float2(id.xy) + 0.5f;
    const uint2 drawn = g_raster_vis.Load(int3(id.xy, 0));
    uint item = 0u, primitive = kItemNoTriangle;
    bool named = false;
    if (g_pass.x != 0u) {
        uint slot;
        named = water_vis_unpack(drawn.x, slot, primitive) && slot < water_slots();
        item = named ? water_item(slot) : 0u;
    } else {
        named = vis_unpack(drawn, item, primitive);
    }
    // An item the frame's table does not hold is refused, never read as another's (counter 31 counts what names nothing).
    named = named && in_viewport(centre) && item < table_items() && item_has_mesh(item);
    if (g_pass.x == 0u) {
        rt_count(named ? 30u : 31u);  // a drawn pixel the tracer names, and one it does not
    }
    g_vis[id.xy] = named ? uint2(item + 1u, primitive) : uint2(0u, kItemNoTriangle);
}
