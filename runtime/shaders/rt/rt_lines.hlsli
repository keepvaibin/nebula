// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The glowing lines (rt_strand.hlsli: the list's first g_grid.w emitters) on the screen. No tile lists them and no reservoir holds one: what each lays and
// shows at a pixel is added whole, in closed form, so nothing of a ring's light is a matter of chance but its shadow. Three passes:
//   rt_lines.hlsl       a tile of 16 x 16 pixels: which segments light it, as finely as any place in it needs them (the walk of the lines' trees, once for
//                       256 pixels), and which of them can show their highlight there;
//   rt_line_light.hlsl  a pixel: their sum;
//   rt_lights.hlsl      the shadow ray, to one segment drawn by what it shows.
// A tile's 256 texels of RtRes::LineTiles:
//   from 0       a segment each: x its place in the list, from bit 16 its line; y the tile's chance to draw it, added up to it (a float's bits)
//   kLineMasks   four a quarter of the tile: a bit for each segment whose highlight can show there
//   kLineHead    x how many segments, bit 31 set where a line that reaches the tile changed since the frame before; y all the chances
#ifndef NEBULA_RT_LINES_HLSLI
#define NEBULA_RT_LINES_HLSLI

#include "rt_strand_shine.hlsli"

static const uint kLineMost = 239u, kLineMasks = 239u, kLineHead = 255u;
static const uint kLineNone = 0xFFFFFFFFu;
uint2 line_texel(uint2 tile, uint n) {
    return tile * 16u + uint2(n & 15u, n >> 4u);
}

struct LampLine {
    uint first, count, slot;
    float3 colour, middle;
    float r2, reach, reach2, bound;  // `reach` from its middle, reach2 from its line
    bool met, changed;  // a mirror's ray meets its body; it is not what it was in the frame before
};
LampLine lamp_line(uint index) {
    const uint record = g_glow.x + index * 48u;
    const float4 middle = asfloat(RT_WIDE(g_drops, record)), colour = asfloat(RT_WIDE(g_drops, record + 16u));
    const uint4 words = RT_WIDE(g_drops, record + 32u);
    LampLine line_;
    line_.slot = words.x;
    line_.count = rt_strand_count(words.y);
    line_.met = (words.y & kRtStrandBare) == 0u;
    line_.changed = (words.y & kRtStrandChanged) != 0u;
    line_.first = words.z & 0xFFFFu;
    line_.bound = float(words.z >> 16u) * kRtStrandBoundStep;
    line_.colour = colour.rgb;
    line_.middle = middle.xyz;
    line_.r2 = middle.w * middle.w;
    line_.reach = colour.w;
    const float reach = max(colour.w - line_.bound, 0.0f);
    line_.reach2 = reach * reach;
    return line_;
}
// The slot whose lines light nothing of the pixel's: its own.
uint line_self(uint item, uint slot) {
    return item == 0u || (g_items.Load(g_at.x + (item - 1u) * kItemBytes + 56u) >> 25u & 1u) != 0u ? slot : 0xFFFFFFFFu;
}
RtStrandLight line_lays(LampLine line_, uint piece, float3 at, float3 n) {
    RtStrandLight lays = rt_strand_none();
    rt_strand_lay(lays, rt_segment_seen(piece, at), n, line_.r2, line_.reach2);
    return lays;
}

#endif
