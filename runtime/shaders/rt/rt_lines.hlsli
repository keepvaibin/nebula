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
//   from 0        a segment each: x its place in the list, from bit 16 its line; y the tile's chance to draw it, added up to it (a float's bits)
//   kLinePatches  kLinePatch a quarter: its middle and room, its normal, how far that turns; the six points; a bit for each segment that is near, then for each
//                 whose highlight can show
//   kLineHead     x how many segments; y all the chances
#ifndef NEBULA_RT_LINES_HLSLI
#define NEBULA_RT_LINES_HLSLI

#include "rt_strand_shine.hlsli"
#include "rt_line_fit.hlsli"

static const uint kLineMost = 192u, kLineWords = kLineMost / 32u, kLinePatches = 192u, kLinePatch = 15u, kLineHead = 255u;
static const uint kLineNone = 0xFFFFFFFFu;
uint2 line_texel(uint2 tile, uint n) {
    return tile * 16u + uint2(n & 15u, n >> 4u);
}
// A patch: `at` its middle, `n` its normal, `room` and `turn` how far its places and its normals lie from them.
struct LinePatch {
    float3 at, n;
    float room, turn;
};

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

// The most a segment lays on any face within `room` of where it is seen from, over its line's light.
float line_faced(RtSeen seen, float r2, float room) {
    const float nearest = max(seen.s - seen.half_, min(seen.s + seen.half_, 0.0f)), clear_ = max(sqrt(dot(seen.foot, seen.foot) + nearest * nearest) - room, 0.0f);
    return seen.share * r2 / (clear_ * clear_ + r2);
}
// A bound on its highlight, over what the surface mirrors (line_gloss): the lobe about `mirror` at the segment's place nearest to that way (`spread`: the way
// is any within so much of it), as wide (`sharp` to `dull`, GGX's alphas) as makes it brightest. A segment under kLineShows of what the lines show is left out.
static const float kLineShows = 0.0005f;
float line_shines(RtSeen seen, float3 mirror, float spread, float sharp, float dull, float faced, float room, float r) {
    const float u0 = seen.s - seen.half_, u1 = seen.s + seen.half_, along = dot(mirror, seen.way), up = dot(mirror, seen.foot);
    const float3 to = seen.foot + seen.way * (up > 0.0f ? max(u0, min(u1, dot(seen.foot, seen.foot) * along / up)) : (along > 0.0f ? u1 : u0));
    const float far_ = max(length(to), 1.0f);
    const float off = 0.5f * max(length(to / far_ - mirror) - spread - (room + seen.stray + r) / far_, 0.0f);  // of the half vector
    const float a = clamp(off, sharp, dull), lobe = a / (a * a + off * off);
    return faced * lobe * lobe;
}
float line_gloss(float mirrors, float body, float facing) {
    return mirrors / (4.0f * max(facing, 0.1f) * max(body, 0.02f));
}

#endif
