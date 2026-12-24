// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The clear layer's checkerboard (core/rt_walk.cpp, clear_checker): with WATER, GLASS AND CRYSTALS at Low or Medium, the
// light through water, glass, ice, bubbles and crystals (rt_transmit.hlsl, rt_clear.hlsl) is traced at half the pixels
// a frame, on a grid half the picture's width, and the other half the next frame; its filter over time
// (rt_clear_time.hlsl) fills each pixel left out from this frame's four neighbours that were traced and the frame before.
// g_pass.y: 0 every pixel (High, Ultra, the path-traced reference); 1 or 2 the checkerboard's phase this frame.
#ifndef RT_CHECKER_HLSLI
#define RT_CHECKER_HLSLI

// The pixel a thread traces: its own, or on the half-width grid every second pixel of its row, the rows alternating
// and the whole board alternating frame by frame. A pixel (x, y) is traced where x + y + phase is even.
uint3 rt_checker_pixel(uint3 thread) {
    if (g_pass.y == 0u) {
        return thread;
    }
    return uint3(thread.x * 2u + ((thread.y + g_pass.y) & 1u), thread.y, thread.z);
}

// Whether this frame's checkerboard left the pixel out (its clear colour not written: never read there).
bool rt_checker_skipped(uint2 pixel) {
    return g_pass.y != 0u && ((pixel.x + pixel.y + g_pass.y) & 1u) != 0u;
}

// Two normals of one face: within about 26 degrees (a cut stone's facets meet at more; a wave's slope turns less from
// one pixel to the next).
static const float kFacetAgree = 0.90f;
// Two pixels of the clear layer's guide (r the eye distance, g b the item, a the packed normal, 0 where none) on one
// surface: the same item at the same distance give or take 2 %, its normals agreeing (kFacetAgree): rt_clear_time.hlsl's
// rule for its fill, its neighbours and its history. By item and distance alone a crystal's facets were one surface,
// each facet's mirror smeared over its neighbour's across the edge.
bool rt_checker_same_surface(float4 guide, float4 other) {
    return other.a != 0.0f && other.g == guide.g && other.b == guide.b && abs(other.r - guide.r) < 0.02f * guide.r + 1.0f &&
           dot(rt_unpack_normal(guide.a), rt_unpack_normal(other.a)) >= kFacetAgree;
}

// A pixel the checkerboard leaves out that no traced pixel of its surface stands beside (left, right, up or down: the
// board's other colour): its fill (rt_clear_time.hlsl) would have nothing of its own, so the tracing passes trace it
// as well, by the thread whose pixel stands beside it in its row (rt_checker_partner). A one-pixel sliver of a surface
// (Beach Bowl's shore, where stacked sheets of water meet: its sides another sheet's or the sand's) was otherwise left
// uncovered, the unshaded pixel under it showing black in a dotted line (RTAAA-042).
bool rt_checker_lone(int2 pixel, Texture2D<float4> guide_map, uint width, uint height) {
    if (!rt_checker_skipped(uint2(pixel))) {
        return false;
    }
    const float4 guide = guide_map.Load(int3(pixel, 0));
    if (guide.a == 0.0f) {
        return false;
    }
    const int2 sides[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
    for (int i = 0; i < 4; ++i) {
        const int2 at = pixel + sides[i];
        if (at.x < 0 || at.y < 0 || at.x >= int(width) || at.y >= int(height)) {
            continue;
        }
        // One that something drawn stands in front of shows nothing of the surface to fill from.
        const float4 other = guide_map.Load(int3(at, 0));
        if (rt_checker_same_surface(guide, other) && !rt_clear_hidden(at, other.r)) {
            return false;
        }
    }
    return true;
}

// The pixel the checkerboard leaves out beside a traced one in its row (each thread's pair: x and x ^ 1).
uint3 rt_checker_partner(uint3 pixel) {
    return uint3(pixel.x ^ 1u, pixel.y, pixel.z);
}

// How many pixels a traced one stands for (the census of items counts the whole picture's).
uint rt_checker_weight() {
    return g_pass.y != 0u ? 2u : 1u;
}

#endif
