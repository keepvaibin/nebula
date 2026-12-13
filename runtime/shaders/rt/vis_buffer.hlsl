// SPDX-License-Identifier: GPL-3.0-only
// The visibility buffer's words and the raster's pixel stages that write them (galaxy/render/rt/vis_buffer.h; audit 02
// 2.5). Included with VIS_BUFFER_WORDS_ONLY defined, only the words: the tracer's passes read them so (rt_primary_vis.hlsl).
//
// The opaque visibility (vis_ps, kVisFormat RG32UI): the draw's item from 1 (the row of the frame's item table the draw is:
// RtWalk::frame_vis_items, set by the draw as g_vis_item) and its triangle (SV_PrimitiveID: the structure is built from the
// draw's index range in the same order, so the raster's triangle is the structure's), and the pixel's motion since the
// frame before from the vertex stage's two clip positions (RG16F, pixels, y down). The clear layer's first interface
// (water_vis_ps, kWaterVisFormat R32UI): its slot among the frame's water and glass items and its triangle in one word,
// drawn with a 32-bit depth of its own (LESS), so only the nearest sheet's word stands and no opaque surface shares it.
#ifndef NEBULA_VIS_BUFFER_HLSL
#define NEBULA_VIS_BUFFER_HLSL

static const uint kVisNoPrimitive = 0xFFFFFFFFu;
static const uint kVisItemsMost = 1u << 21u;  // rt_scene.h kItemsMost
static const uint kWaterSlotBits = 11u;
static const uint kWaterPrimitiveBits = 32u - kWaterSlotBits;
static const uint kWaterSlotsMost = (1u << kWaterSlotBits) - 1u;
static const uint kWaterPrimitivesMost = 1u << kWaterPrimitiveBits;

uint2 vis_pack(uint item, uint primitive) { return uint2(item + 1u, primitive); }
// The item and triangle a pixel names; false where nothing was drawn or the item is past the table.
bool vis_unpack(uint2 word, out uint item, out uint primitive) {
    const bool named = word.x != 0u && word.x <= kVisItemsMost;
    item = named ? word.x - 1u : 0u;
    primitive = named ? word.y : kVisNoPrimitive;
    return named;
}
// The first interface's word; 0 (none) for a slot or triangle past its bits, never another surface's.
uint water_vis_pack(uint slot, uint primitive) {
    return slot < kWaterSlotsMost && primitive < kWaterPrimitivesMost ? (slot + 1u) << kWaterPrimitiveBits | primitive : 0u;
}
bool water_vis_unpack(uint word, out uint slot, out uint primitive) {
    const uint named = word >> kWaterPrimitiveBits;
    slot = named != 0u ? named - 1u : 0u;
    primitive = word & (kWaterPrimitivesMost - 1u);
    return named != 0u;
}
// The motion in pixels (x right, y down) from the two clip positions; 0 where either lies behind the eye.
float2 vis_motion(float4 now, float4 before, float2 size) {
    if (!(now.w > 0.0f) || !(before.w > 0.0f)) {
        return float2(0.0f, 0.0f);
    }
    const float2 a = (now.xy / now.w) * float2(0.5f, -0.5f), b = (before.xy / before.w) * float2(0.5f, -0.5f);
    return (a - b) * size;
}

#ifndef VIS_BUFFER_WORDS_ONLY

cbuffer VisDraw : register(b0) {
    uint g_vis_item;        // the draw's item from 1 (RtWalk::frame_vis_items); 0: the tracer does not hold it
    uint g_vis_water_slot;  // the clear layer's draws: the item's slot (rt::WaterSlots)
    float2 g_vis_size;      // the target's size in pixels
};

struct VisIn {
    float4 position : SV_Position;
    float4 now : TEXCOORD0;     // the vertex's clip position this frame
    float4 before : TEXCOORD1;  // and the frame before (its rows then, or a posed mesh's other slot)
};

struct VisOut {
    uint2 vis : SV_Target0;
    float2 motion : SV_Target1;
};

VisOut vis_ps(VisIn i, uint primitive : SV_PrimitiveID) {
    VisOut o;
    o.vis = g_vis_item != 0u ? uint2(g_vis_item, primitive) : uint2(0u, kVisNoPrimitive);
    o.motion = vis_motion(i.now, i.before, g_vis_size);
    return o;
}

uint water_vis_ps(VisIn i, uint primitive : SV_PrimitiveID) : SV_Target0 {
    return water_vis_pack(g_vis_water_slot, primitive);
}

#endif
#endif
