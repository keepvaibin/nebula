// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What a filter's group keeps of the pixels under its taps, packed. A group of 16 x 16 reads each pixel once for all its threads
// where a thread of its own would read 25; but a processor runs only as many groups at a time as its shared memory holds, so what a
// group keeps is as small as the images it came from: halves two to a word, a light in one word with a shared exponent (its
// brightest channel right to one part in 512: rt_words.hlsli), the packed normal as the guide has it. A filter keeps at most 7.2 KB
// (rt_shader_rules_tests.cpp a_groups_memory_is_small).
#ifndef NEBULA_RT_TILE_HLSLI
#define NEBULA_RT_TILE_HLSLI

#include "rt_words.hlsli"

uint rt_halves(float x, float y) {
    return f32tof16(x) | f32tof16(y) << 16u;
}
uint2 rt_halves4(float4 v) {
    return uint2(rt_halves(v.x, v.y), rt_halves(v.z, v.w));
}
float4 rt_whole4(uint2 v) {
    return f16tof32(uint4(v.x, v.x >> 16u, v.y, v.y >> 16u));
}

// Whether a tap's packed normal (its sixteen bits) faces as the pixel's (`own`, `normal` the same one whole): rt_same_surface_now's
// rule. Most taps lie on the pixel's own flat face and have its very bits.
bool rt_tile_faces(uint bits, uint own, float3 normal) {
    return bits == own || dot(rt_unpack_normal(f16tof32(bits)), normal) >= kRtSameFacing;
}

#endif  // NEBULA_RT_TILE_HLSLI
