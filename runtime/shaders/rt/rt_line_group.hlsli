// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the two passes over the glowing lines' pixels share (rt_line_light.hlsl: what the lines lay; rt_line_shine.hlsl: what they show), and how they go about it.
// A group is two tiles side by side. Its threads read the tiles' words, list the pixels that are worked out at all (rt_lines.hlsli line_own), and take them from the
// list one after the other, a thread the whole of a pixel: no thread waits for another's part of one, and what a pixel is made of never leaves its thread.
#ifndef NEBULA_RT_LINE_GROUP_HLSLI
#define NEBULA_RT_LINE_GROUP_HLSLI

#include "rt_common.hlsli"
#include "rt_mirror.hlsli"
#include "rt_lines.hlsli"

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_material : register(t11);
Texture2D<uint2> g_line_tiles : register(t13);

uint2 line_word(uint2 tile, uint n) {
    return g_line_tiles.Load(int3(line_texel(tile, n), 0));
}

// ---- What a group shares: its two tiles' words as they lie (rt_lines.hlsli); of each of its eight quarters the pixels to work out, side by side from
// kLineThreads times its number on, a pixel's place in the quarter and from bit 6 what is asked of it; and how many those are, 8 bits a quarter.
static const uint kLineThreads = 64u, kLineQuarters = 8u;
static const uint kLineAskLight = 1u, kLineAskSharp = 2u;
groupshared uint2 s_word[2u * kLineMost], s_patch[kLineQuarters * kLinePatch];
groupshared uint s_asked[kLineQuarters * kLineThreads], s_many[2];
uint2 line_place(uint2 corner, uint quarter, uint n) {
    return corner + uint2((quarter >> 2u) * 16u + (quarter & 1u) * 8u + (n & 7u), (quarter >> 1u & 1u) * 8u + (n >> 3u));
}
uint line_listed(uint quarter) {
    return s_many[quarter >> 2u] >> ((quarter & 3u) * 8u) & 255u;
}

// What of a pixel is worked out this frame: its light and its wide highlight (kLineAskLight), its sharp one (kLineAskSharp). `head` its tile's. The pixels that
// others take from always are; one that has too little about it to take from is, where the lamps' pass has it this frame. Where its quarter is even no picture is
// read to know, but for a pixel whose four lie in another quarter.
uint line_asked(int2 pixel, uint head, int2 size) {
    if (any(pixel >= size)) {
        return 0u;
    }
    const uint quarter = line_quarter_of(pixel), rates = head >> (quarter * 4u) & 15u;
    const uint has = (line_marked(head, kLineThere, quarter) ? kLineAskLight : 0u) | (line_marked(head, kLineFine, quarter) ? kLineAskSharp : 0u);
    const uint fours = ((rates & 3u) == 2u ? kLineAskLight : 0u) | (rates >> 2u == 2u ? kLineAskSharp : 0u), pairs = ((rates & 3u) == 1u ? kLineAskLight : 0u) | (rates >> 2u == 1u ? kLineAskSharp : 0u);
    const LineGrid grid = line_grid(pixel, g_pass.y != 0u);
    const bool given = all(grid.part == 0.0f), even = line_marked(head, kLineEven, quarter);
    uint asked = has & ((line_stands(pixel) ? fours : 0u) | (given ? ~fours : 0u)), alone = given ? 0u : has & ~fours;
    if (even && line_beside(grid, pixel) >= kLineEnough) {
        alone &= ~pairs;
    }
    [branch] if (alone != 0u) {
        const float4 guide = g_guide.Load(int3(pixel, 0));
        [branch] if (guide.a != 0.0f && !lamps_left_out(pixel, g_guide, size, guide)) {
            const float4 material = g_material.Load(int3(pixel, 0));
            const uint item = g_item_map.Load(int3(pixel, 0)).x;
            const LineFour four = line_four(pixel, head, g_line_tiles, g_guide, g_material, size, guide, material);
            int2 from[4];
            float share[4];
            asked |= line_own(four, pixel, 0u, from, share) ? alone & kLineAskLight : 0u;
            asked |= line_own(four, pixel, 1u, from, share) && line_sharp(material, item) ? alone & kLineAskSharp : 0u;
        }
    }
    return asked;
}

// ---- A pixel as its lines see it.
struct LineOn {
    float3 at, n;
    uint self;         // the slot whose lines light nothing there
    uint patch_;       // its patch's words in s_patch
    uint words, many;  // its tile's segments in s_word
};
// The set bits of a patch's mask, one after the other.
struct LineTake {
    uint mask, next, bits, left;
};
LineTake line_take(uint mask) {
    LineTake take;
    take.mask = mask;
    take.next = take.bits = take.left = 0u;
    [unroll] for (uint w = 0u; w < kLineWords / 2u; ++w) {
        take.left += countbits(s_patch[mask + w].x) + countbits(s_patch[mask + w].y);
    }
    return take;
}
uint line_next(inout LineTake take) {  // (while take.left is not 0)
    [loop] while (take.bits == 0u && take.next < kLineWords) {
        const uint2 pair = s_patch[take.mask + (take.next >> 1u)];
        take.bits = (take.next & 1u) != 0u ? pair.y : pair.x;
        ++take.next;
    }
    const uint at = (take.next - 1u) * 32u + firstbitlow(take.bits);
    take.bits &= take.bits - 1u;
    --take.left;
    return min(at, kLineMost - 1u);
}

// The group's words and its lists of the pixels that ask for any of `wanted`; what they add up to, and how many segments either tile has.
uint line_gather(uint2 group, uint flat, uint wanted, out uint2 corner, out uint2 many) {
    const uint2 tile = group * uint2(2u, 1u);
    corner = group * uint2(32u, 16u);
    uint2 size;
    g_guide.GetDimensions(size.x, size.y);
    const uint2 one = line_word(tile, kLineHead), other = corner.x + 16u < size.x ? line_word(tile + uint2(1u, 0u), kLineHead) : uint2(0u, 0u);
    many = min(uint2(one.x, other.x), kLineMost);
    if (flat < 2u) {
        s_many[flat] = 0u;
    }
    [unroll] for (uint t = 0u; t < 2u; ++t) {
        [loop] for (uint n = flat; n < many[t]; n += kLineThreads) {
            s_word[t * kLineMost + n] = line_word(tile + uint2(t, 0u), n);
        }
        [loop] for (uint w = flat; w < (many[t] != 0u ? 4u * kLinePatch : 0u); w += kLineThreads) {
            s_patch[t * 4u * kLinePatch + w] = line_word(tile + uint2(t, 0u), kLinePatches + w);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    // Which pixels: a thread looks at one of each quarter. A wave asks for its places in the lists at once.
    uint asked = 0u;
    uint2 mine = uint2(0u, 0u);
    [loop] for (uint q = 0u; q < kLineQuarters; ++q) {
        const bool first_tile = q < 4u;
        [branch] if ((first_tile ? many.x : many.y) != 0u) {
            const uint here = line_asked(int2(line_place(corner, q, flat)), first_tile ? one.y : other.y, int2(size)) & wanted, counts = here != 0u ? 1u << ((q & 3u) * 8u) : 0u;
            asked |= here << (q * 2u);
            mine += uint2(first_tile ? counts : 0u, first_tile ? 0u : counts);
        }
    }
    const uint2 ahead = WavePrefixSum(mine), sum = WaveActiveSum(mine);
    uint2 slots = uint2(0u, 0u);
    if (WaveIsFirstLane() && (sum.x | sum.y) != 0u) {
        InterlockedAdd(s_many[0], sum.x, slots.x);
        InterlockedAdd(s_many[1], sum.y, slots.y);
    }
    slots = WaveReadLaneFirst(slots) + ahead;
    [loop] while (asked != 0u) {
        const uint q = firstbitlow(asked) >> 1u, slot = (q < 4u ? slots.x : slots.y) >> ((q & 3u) * 8u) & 255u;
        s_asked[q * kLineThreads + min(slot, kLineThreads - 1u)] = flat | (asked >> (q * 2u) & 3u) << 6u;
        asked &= ~(3u << (q * 2u));
    }
    GroupMemoryBarrierWithGroupSync();
    uint all_ = 0u;
    [unroll] for (uint a = 0u; a < kLineQuarters; ++a) {
        all_ += line_listed(a);
    }
    return all_;
}
// The `k`th of those pixels, the quarters one after the other, so that threads side by side take the same segments. A thread asks for its own with k rising.
struct LineTurn {
    uint quarter, first, here;
};
LineTurn line_turn() {
    LineTurn turn;
    turn.quarter = turn.first = 0u;
    turn.here = line_listed(0u);
    return turn;
}
uint line_nth(inout LineTurn turn, uint k) {
    [loop] while (turn.quarter + 1u < kLineQuarters && k - turn.first >= turn.here) {
        turn.first += turn.here;
        ++turn.quarter;
        turn.here = line_listed(turn.quarter);
    }
    return s_asked[turn.quarter * kLineThreads + min(k - turn.first, kLineThreads - 1u)];
}
LineOn line_on(RtSurface s, uint item, uint quarter, uint2 many) {
    LineOn on;
    on.at = s.at;
    on.n = s.smooth_;
    on.self = line_self(item, s.slot);
    on.patch_ = quarter * kLinePatch;
    on.words = (quarter >> 2u) * kLineMost;
    on.many = quarter < 4u ? many.x : many.y;
    return on;
}
void line_eye(float4 material) {  // (a picture half under water: which side of the surface this pixel is seen from)
    [branch] if (rt_eye_halves()) {
        rt_eye_side((uint(material.b * 255.0f + 0.5f) & kSurfaceUnder) != 0u);
    }
}
uint line_seed(int2 pixel) {
    return uint(pixel.x) + uint(pixel.y) * 8192u + g_more.y * 9781u;
}

#endif
