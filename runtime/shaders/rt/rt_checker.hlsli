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

// How many pixels a traced one stands for (the census of items counts the whole picture's).
uint rt_checker_weight() {
    return g_pass.y != 0u ? 2u : 1u;
}

#endif
