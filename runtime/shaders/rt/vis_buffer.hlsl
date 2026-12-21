// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The visibility buffer's words (galaxy/render/rt/vis_buffer.h; audit 02 2.5), as the tracer's passes read them
// (rt_primary_vis.hlsl, with VIS_BUFFER_WORDS_ONLY defined).
//
// The raster writes them in each draw's own programs (program.hlsli NATIVE_VIS, galaxy/render/program_table.h
// kProgramVis), in the scene's motion pass: the opaque visibility (kVisFormat RG32UI), the draw's frame list item from 1
// (each instance of a batched call the next) and its triangle (SV_PrimitiveID: the structure is built from the draw's
// index range in the same order, so the raster's triangle is the structure's), beside the scene's motion. The clear
// layer's first interface (kWaterVisFormat, the same word) is drawn by the clear draws' own programs again once the
// tracer named them, over a 32-bit depth of its own (reversed: GREATER), so only the nearest sheet's word stands and no
// opaque surface shares it.
#ifndef NEBULA_VIS_BUFFER_HLSL
#define NEBULA_VIS_BUFFER_HLSL

static const uint kVisNoPrimitive = 0xFFFFFFFFu;
static const uint kVisItemsMost = 1u << 21u;  // rt_scene.h kItemsMost; program_table.h kVisListItemsMost

uint2 vis_pack(uint item, uint primitive) { return uint2(item + 1u, primitive); }
// The item and triangle a pixel names; false where nothing was drawn or the item is past the table.
bool vis_unpack(uint2 word, out uint item, out uint primitive) {
    const bool named = word.x != 0u && word.x <= kVisItemsMost;
    item = named ? word.x - 1u : 0u;
    primitive = named ? word.y : kVisNoPrimitive;
    return named;
}
// The motion in pixels (x right, y down) from the two clip positions; 0 where either lies behind the eye.
float2 vis_motion(float4 now, float4 before, float2 size) {
    if (!(now.w > 0.0f) || !(before.w > 0.0f)) {
        return float2(0.0f, 0.0f);
    }
    const float2 a = (now.xy / now.w) * float2(0.5f, -0.5f), b = (before.xy / before.w) * float2(0.5f, -0.5f);
    return (a - b) * size;
}

#endif
