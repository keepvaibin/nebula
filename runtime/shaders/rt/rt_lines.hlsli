// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The glowing lines (rt_strand.hlsli: the list's first g_grid.w emitters) on the screen. No tile lists them and no reservoir holds one: what each lays and
// shows at a pixel is added whole, in closed form, so nothing of a ring's light is a matter of chance but its shadow. Three passes:
//   rt_lines.hlsl       a tile of 16 x 16 pixels: the segments that light it, as finely as any place in it needs them (the walk of the lines' trees, once for
//                       256 pixels). For each quarter of it, a patch of 8 x 8: the light of all segments far off at six points (rt_line_fit.hlsli), which
//                       segments are near, and which can show their highlight there, in a wide lobe and in a sharp one;
//   rt_line_light.hlsl  a pixel: the patch's light, the near segments' and the highlights. A face's wide lobe and its sharp one (a clear coat's, a polished
//                       metal's) are apart: the wide one takes many segments and hardly turns from pixel to pixel, the sharp one few;
//   rt_lights.hlsl      the shadow ray, to one segment drawn by what it shows.
// A tile's 256 texels of RtRes::LineTiles:
//   from 0        a segment each: x its place in the list, from bit 16 its line; y the tile's chance to draw it, added up to it, of kLineChances; and the
//                 rows of the line's tree its highlights are summed from, 3 bits a quarter: a wide one's from y's bit 20 (line_wide_row), a sharp one's
//                 from x's bit 25 and on from y's bit 15 (line_sharp_row)
//   kLinePatches  kLinePatch a quarter: its middle and room, its normal, how far that turns and what the lines lay there; the six points; a bit for each
//                 segment that is near, for each whose highlight can show in a wide lobe, and for each in a sharp one
//   kLineHead     x how many segments; y how densely each quarter is worked out, 4 bits a quarter (rt_lines.hlsl line_rates, line_own), and from bits kLineEven,
//                 kLineFine and kLineThere on a bit a quarter for what its pixels are (rt_lines.hlsl line_marks)
#ifndef NEBULA_RT_LINES_HLSLI
#define NEBULA_RT_LINES_HLSLI

#include "rt_strand_shine.hlsli"
#include "rt_line_fit.hlsli"
#include "rt_same_surface.hlsli"

static const uint kLineMost = 176u, kLineWords = 6u, kLinePatches = kLineMost, kLinePatch = 18u, kLineHead = 255u;
static const uint kLineNone = 0xFFFFFFFFu, kLineChances = 0x7FFFu;
uint line_of(uint word) {
    return word >> 16u & 511u;
}
uint line_wide_row(uint2 word, uint quarter) {
    return word.y >> (20u + quarter * 3u) & 7u;
}
uint line_sharp_row(uint2 word, uint quarter) {
    return (word.x >> 25u | (word.y >> 15u & 31u) << 7u) >> (quarter * 3u) & 7u;
}
uint2 line_pack(float4 v) {
    return uint2(f32tof16(v.x) | f32tof16(v.y) << 16u, f32tof16(v.z) | f32tof16(v.w) << 16u);
}
float4 line_unpack(uint2 word) {
    return float4(f16tof32(word.x & 0xFFFFu), f16tof32(word.x >> 16u), f16tof32(word.y & 0xFFFFu), f16tof32(word.y >> 16u));
}
// A sum of light in halves, `a` its brightness over how far off it is: kept as how far, the other may be too small for a half.
uint2 line_part(float4 sum) {
    return line_pack(float4(min(sum.rgb, 65000.0f), sum.a > 0.0f ? clamp(dot(sum.rgb, kLuminance) / sum.a, 1e-3f, 65000.0f) : 65000.0f));
}
float4 line_parted(uint2 part) {
    const float4 sum = line_unpack(part);
    return float4(sum.rgb, dot(sum.rgb, kLuminance) / sum.a);
}
uint2 line_texel(uint2 tile, uint n) {
    return tile * 16u + uint2(n & 15u, n >> 4u);
}
// A patch: `at` its middle, `n` its normal, `room` and `turn` how far its places and its normals lie from them.
struct LinePatch {
    float3 at, n;
    float room, turn;
};

// Whether a pixel shows highlights; whether one of its lobes is sharp.
bool line_mirrors(float4 material) {
    return rt_part(kPartLights) >= 2u && mirror_lit(uint(material.b * 255.0f + 0.5f));
}
bool line_sharp(float4 material, uint item) {
    return line_mirrors(material) && !mirror_wide(material.r, item);
}
// The lamps' checkerboard (g_pass.y 1 half the pixels, rt_walk.h rt_half_lamps; 2 one in four, rt_quarter_lamps: one of each 2 x 2, and each pixel has one of
// them beside it): whether a pixel is left out this frame. Never, at Ultra, one whose highlights are sharp, nor one with no pixel of its own face beside it for
// the denoiser to fill it from (a sliver a pixel wide would blink).
// s_lamps_frame: the number its blue noise goes by, of the frames it is lit on.
static uint s_lamps_frame = 0u;
// The pixel of a block of 2 x 2 whose turn it is where one in four is worked out: x + 2 y is one of four numbers all over the picture, the bounce's of two frames
// on (rt_indirect_ray.hlsli gi_pixel), so that a pixel has one of the two every other frame.
uint2 lamps_turn(uint2 block) {
    static const uint kTurns[4] = {1u, 3u, 0u, 2u};
    const uint turn = kTurns[g_more.y & 3u];
    return uint2(turn & 1u, (turn >> 1u ^ block.x) & 1u);
}
bool lamps_left_out(int2 pixel, Texture2D<float4> guides, int2 size, float4 guide, float4 material, uint item) {
    const bool half_ = g_pass.y != 0u && (!rt_part_ultra(kPartLights) || !line_mirrors(material) || mirror_wide(material.r, item));
    const bool quarter = g_pass.y == 2u;
    s_lamps_frame = half_ ? g_more.y >> (quarter ? 2u : 1u) : g_more.y;
    if (!half_ || (quarter ? all(uint2(pixel & 1) == lamps_turn(uint2(pixel) >> 1u)) : ((uint(pixel.x + pixel.y) + g_more.y) & 1u) == 0u)) {
        return false;
    }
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
uint line_level() {  // kLineSmooth's: 0 at Ultra, 1 at High
    return rt_part_ultra(kPartLights) ? 0u : rt_part(kPartLights) >= 3u ? 1u : 2u;
}

// The lines' light is an integral, without noise, and mostly runs straight over a few pixels of one face; so it is worked out at some pixels and taken by the
// others from the four about them (`from`, by `share`). How densely, the tile says for each patch (rt_lines.hlsl line_rates), for the light with the wide
// highlight (`lobe` 0) and for the sharp one (1) apart: 2 four pixels of the 8 x 8, where nothing in it bends more than an eye can tell; 1 one of each 2 x 2,
// where that holds between those; 0 every one. One of a 2 x 2 is taken by those that face as it does and are as rough. True: the pixel is worked out itself.
// On the lamps' checkerboard, which leaves out half the pixels, half of those ones are left out too: one of every second 2 x 2 (rt_line_fit.hlsli
// line_grid). Which pixels these are never changes.
static const float kLineAlike = 0.996f, kLineAsRough = 0.05f;  // 5 degrees, a third of what the denoiser takes for one face
// Of the head's y, a bit a quarter: its pixels are all alike, as line_four would find them; one of them has a sharp lobe; there is a surface at any of them.
static const uint kLineEven = 16u, kLineFine = 20u, kLineThere = 24u;
uint line_quarter_of(int2 pixel) {
    return (uint(pixel.x) >> 3u & 1u) + (uint(pixel.y) >> 3u & 1u) * 2u;
}
bool line_marked(uint head, uint mark, uint quarter) {
    return (head >> (mark + quarter) & 1u) != 0u;
}
uint2 line_head(Texture2D<uint2> tiles, int2 pixel) {
    return tiles.Load(int3(line_texel(uint2(pixel) >> 4u, kLineHead), 0));
}
// The four pixels of the grid about one (rt_line_fit.hlsli line_grid), and which of them it takes from: read once for both kinds of light.
struct LineFour {
    LineGrid grid;
    uint rates;   // its quarter's: bits 0-1 for the light with the wide highlight, 2-3 for the sharp one
    uint2 takes;  // for either, a bit for each of the four that is worked out, faces as it does and is as rough
};
LineFour line_four(int2 pixel, uint head, Texture2D<uint2> tiles, Texture2D<float4> guides, Texture2D<float4> materials, int2 size, float4 guide, float4 material) {
    const uint quarter = line_quarter_of(pixel);
    LineFour four;
    four.grid = line_grid(pixel, g_pass.y != 0u);
    four.rates = head >> (quarter * 4u) & 15u;
    four.takes = uint2(0u, 0u);
    [branch] if (((four.rates & 3u) == 1u || (four.rates >> 2u == 1u && line_marked(head, kLineFine, quarter))) && any(four.grid.part != 0.0f)) {
        const bool even = line_marked(head, kLineEven, quarter);
        const float3 n = rt_unpack_normal(guide.a);
        [unroll] for (uint k = 0u; k < 4u; ++k) {
            const int2 from = line_from(four.grid, k);
            const bool there = all(from >= 0) && all(from < size) && line_share(four.grid, k) > 0.0f, beside = there && all((from >> 3) == (pixel >> 3));
            bool alike = beside && even;
            [branch] if (there && !alike) {
                const float4 theirs = guides.Load(int3(from, 0)), made = materials.Load(int3(from, 0));
                alike = theirs.a != 0.0f && theirs.g == guide.g && theirs.b == guide.b && dot(rt_unpack_normal(theirs.a), n) >= kLineAlike &&
                        abs(theirs.r - guide.r) < 0.02f * guide.r + 1.0f && abs(made.r - material.r) < kLineAsRough && (made.r >= kHalfRough) == (material.r >= kHalfRough) &&
                        line_mirrors(made) == line_mirrors(material);
            }
            uint rates = 5u;  // (one of its own quarter: the light that asks for it is worked out as here)
            [branch] if (alike && !beside) {
                rates = (all((from >> 4) == (pixel >> 4)) ? head : line_head(tiles, from).y) >> (line_quarter_of(from) * 4u) & 15u;
            }
            four.takes |= alike ? uint2((rates & 3u) != 2u ? 1u << k : 0u, rates >> 2u != 2u ? 1u << k : 0u) : uint2(0u, 0u);
        }
    }
    return four;
}
bool line_own(LineFour four, int2 pixel, uint lobe, out int2 from[4], out float share[4]) {
    const uint rate = four.rates >> (lobe * 2u) & 3u;
    [branch] if (rate == 2u) {
        const int2 at = pixel & 7;
        const float2 t = float2(at - 1) / 5.0f;
        [unroll] for (uint c = 0u; c < 4u; ++c) {
            const int2 side = int2(c & 1u, c >> 1u);
            const float2 near_ = lerp(1.0f - t, t, float2(side));
            from[c] = pixel - at + 1 + side * 5;
            share[c] = near_.x * near_.y;
        }
        return line_stands(pixel);
    }
    const uint takes = lobe == 0u ? four.takes.x : four.takes.y;
    float all_ = 0.0f;
    [unroll] for (uint k = 0u; k < 4u; ++k) {
        from[k] = line_from(four.grid, k);
        share[k] = (takes >> k & 1u) != 0u ? line_share(four.grid, k) : 0.0f;
        all_ += share[k];
    }
    [unroll] for (uint j = 0u; j < 4u; ++j) {
        share[j] /= max(all_, 1e-6f);
    }
    return rate == 0u || all(four.grid.part == 0.0f) || all_ < kLineEnough;
}

struct LampLine {
    uint first, count, slot;
    float3 colour, middle;
    float r2, reach, reach2, bound;  // `reach` from its middle, reach2 from its line
    bool met;  // a mirror's ray meets its body
};
// (A number that names no line has no segments: whatever an image holds, no walk over one runs on.)
LampLine lamp_line(uint index) {
    const uint record = g_glow.x + index * 48u;
    const float4 middle = asfloat(RT_WIDE(g_drops, record)), colour = asfloat(RT_WIDE(g_drops, record + 16u));
    const uint4 words = RT_WIDE(g_drops, record + 32u);
    LampLine line_;
    line_.slot = words.x;
    line_.count = index < min(g_grid.w, 512u) ? rt_strand_count(words.y) : 0u;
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
RtStrandLight line_lays(LampLine line_, RtSeen seen, float3 n) {
    RtStrandLight lays = rt_strand_none();
    rt_strand_lay(lays, seen, n, line_.r2, line_.reach2);
    return lays;
}
// The light a segment adds to a white face, through the water on its way; a its brightness over how far off it is.
float4 line_adds(LampLine line_, RtSeen seen, float3 n) {
    const RtStrandLight lays = line_lays(line_, seen, n);
    const float way = max(length(lays.to), 1.0f);
    return float4(line_.colour * lays.share * ((g_more.z & 4096u) != 0u ? rt_water_absorb(way) : float3(1.0f, 1.0f, 1.0f)), dot(line_.colour, kLuminance) * lays.share / way);
}

// The segment of line `index` a highlight's shadow ray goes to: one by what it lays there, as for its light, so a line has one shadow.
uint line_shade(uint index, float3 at, float3 n, uint seed) {
    const LampLine line_ = lamp_line(index);
    RtStrandWalk walk = rt_strand_walk(line_.first, line_.count, n, kRtStrandDull, kRtStrandRayFine);
    uint pick = kLineNone;
    float sum = 0.0f;
    [loop] while (walk.piece < line_.count) {
        const RtSeen seen = rt_strand_next(walk, at, line_.r2, line_.reach2);
        RtStrandLight lays = rt_strand_none();
        rt_strand_lay(lays, seen, n, line_.r2, line_.reach2);
        sum += lays.share;
        seed = rt_hash(seed);
        if (rt_unit(seed) * sum < lays.share) {
            pick = walk.at | index << 16u;
        }
    }
    return pick;
}

#endif
