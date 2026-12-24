// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The glowing lines (rt_strand.hlsli: the list's first g_grid.w emitters) on the screen. No tile lists them and no reservoir holds one: what each lays and
// shows at a pixel is added whole, in closed form, so nothing of a ring's light is a matter of chance but its shadow. Three passes:
//   rt_lines.hlsl       a tile of 16 x 16 pixels: the segments that light it, as finely as any place in it needs them (the walk of the lines' trees, once for
//                       256 pixels). For each quarter of it, a patch of 8 x 8: the light of all segments far off at six points (rt_line_fit.hlsli), which
//                       segments are near, and which can show their highlight there;
//   rt_line_light.hlsl  a pixel: the patch's light, the near segments' and the highlights;
//   rt_lights.hlsl      the shadow ray, to one segment drawn by what it shows.
// A tile's 256 texels of RtRes::LineTiles:
//   from 0        a segment each: x its place in the list, from bit 16 its line; y the tile's chance to draw it, added up to it, of kLineChances; from bit 20
//                 the row of the line's tree its highlight is summed from, 3 bits a quarter
//   kLinePatches  kLinePatch a quarter: its middle and room, its normal, how far that turns; the six points; a bit for each segment that is near, then for each
//                 whose highlight can show
//   kLineHead     x how many segments
#ifndef NEBULA_RT_LINES_HLSLI
#define NEBULA_RT_LINES_HLSLI

#include "rt_strand_shine.hlsli"
#include "rt_line_fit.hlsli"
#include "rt_same_surface.hlsli"

static const uint kLineMost = 192u, kLineWords = kLineMost / 32u, kLinePatches = 192u, kLinePatch = 15u, kLineHead = 255u;
static const uint kLineNone = 0xFFFFFFFFu, kLineChances = 0xFFFFFu;
uint2 line_texel(uint2 tile, uint n) {
    return tile * 16u + uint2(n & 15u, n >> 4u);
}
// A patch: `at` its middle, `n` its normal, `room` and `turn` how far its places and its normals lie from them.
struct LinePatch {
    float3 at, n;
    float room, turn;
};

// The lamps' checkerboard (g_pass.y 1, rt_walk.h rt_half_lamps): whether a pixel is left out this frame. Never one whose highlights are sharp, nor one
// with no lit pixel of its own face beside it for the denoiser to fill it from (a sliver a pixel wide would blink).
// s_lamps_frame: the number its blue noise goes by, of the frames it is lit on.
static uint s_lamps_frame = 0u;
bool lamps_left_out(int2 pixel, Texture2D<float4> guides, int2 size, float4 material, uint item) {
    const bool half_ = g_pass.y != 0u && (rt_part(kPartLights) < 2u || !mirror_lit(uint(material.b * 255.0f + 0.5f)) || mirror_wide(material.r, item));
    s_lamps_frame = half_ ? g_more.y >> 1u : g_more.y;
    if (!half_ || ((uint(pixel.x + pixel.y) + g_more.y) & 1u) == 0u) {
        return false;
    }
    const float4 guide = guides.Load(int3(pixel, 0));
    static const int2 sides[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
    bool lone = guide.a != 0.0f;
    [unroll] for (uint k = 0u; k < 4u; ++k) {
        const int2 at = pixel + sides[k];
        lone = lone && !(all(at >= 0) && all(at < size) && rt_same_surface_now(guide, guides.Load(int3(at, 0))));
    }
    if (lone) {
        s_lamps_frame = g_more.y;
    }
    return !lone;
}

struct LampLine {
    uint first, count, slot;
    float3 colour, middle;
    float r2, reach, reach2, bound;  // `reach` from its middle, reach2 from its line
    bool met;  // a mirror's ray meets its body
};
LampLine lamp_line(uint index) {
    const uint record = g_glow.x + index * 48u;
    const float4 middle = asfloat(RT_WIDE(g_drops, record)), colour = asfloat(RT_WIDE(g_drops, record + 16u));
    const uint4 words = RT_WIDE(g_drops, record + 32u);
    LampLine line_;
    line_.slot = words.x;
    line_.count = rt_strand_count(words.y);
    line_.met = (words.y & kRtStrandBare) == 0u;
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
// The light a segment adds to a white face, through the water on its way; a its brightness over how far off it is.
float4 line_adds(LampLine line_, uint piece, float3 at, float3 n) {
    const RtStrandLight lays = line_lays(line_, piece, at, n);
    const float way = max(length(lays.to), 1.0f);
    return float4(line_.colour * lays.share * ((g_more.z & 4096u) != 0u ? rt_water_absorb(way) : float3(1.0f, 1.0f, 1.0f)), dot(line_.colour, kLuminance) * lays.share / way);
}

#endif
