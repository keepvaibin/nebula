// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What a filter's group keeps of the pixels under its taps, packed. A group of 16 x 16 reads each pixel once for all its threads
// where a thread of its own would read 25; but a processor runs only as many groups at a time as its shared memory holds, so what a
// group keeps is as small as the images it came from: halves two to a word, a light in one word with a shared exponent (its
// brightest channel right to one part in a thousand), the packed normal as the guide has it. A filter keeps at most 7.2 KB, the
// reflections' 9.2 (rt_shader_rules_tests.cpp a_groups_memory_is_small).
#ifndef NEBULA_RT_TILE_HLSLI
#define NEBULA_RT_TILE_HLSLI

uint rt_halves(float x, float y) {
    return f32tof16(x) | f32tof16(y) << 16u;
}
uint2 rt_halves4(float4 v) {
    return uint2(rt_halves(v.x, v.y), rt_halves(v.z, v.w));
}
float2 rt_whole2(uint v) {
    return f16tof32(uint2(v, v >> 16u));  // (f16tof32 reads the low sixteen bits)
}
float4 rt_whole4(uint2 v) {
    return f16tof32(uint4(v.x, v.x >> 16u, v.y, v.y >> 16u));
}

// A light (0 or more) in 32 bits: nine bits a channel and one exponent for the three, each to the nearest.
uint rt_pack_light(float3 light) {
    const float3 v = clamp(light, 0.0f, 65408.0f);
    const float most = max(v.r, max(v.g, v.b));
    int e = max(int(asuint(most) >> 23u) - 127, -16) + 16;
    float scale = asfloat(uint(127 + 24 - e) << 23u);
    if (uint(most * scale + 0.5f) > 511u) {  // rounded up to the next power of two
        e += 1;
        scale *= 0.5f;
    }
    const uint3 m = uint3(v * scale + 0.5f);
    return m.r | m.g << 9u | m.b << 18u | uint(e) << 27u;
}
float3 rt_light_of(uint packed) {
    return float3(uint3(packed, packed >> 9u, packed >> 18u) & 511u) * asfloat((127u + (packed >> 27u) - 24u) << 23u);
}

// A direction (its octahedral halves, -1 to 1) in 24 bits and a share (0 to 1) in the eight over them.
uint rt_pack_face(float2 oct_, float share) {
    const uint2 o = uint2(saturate(oct_ * 0.5f + 0.5f) * 4094.0f + 0.5f);  // an even count of steps: 0 is one of them
    return o.x | o.y << 12u | uint(saturate(share) * 255.0f + 0.5f) << 24u;
}
float3 rt_face_of(uint packed) {
    return rt_unoct(float2(float(packed & 4095u), float(packed >> 12u & 4095u)) / 4094.0f * 2.0f - 1.0f);
}
float rt_share_of(uint packed) {
    return float(packed >> 24u) / 255.0f;
}

// Whether a tap's packed normal (its sixteen bits) faces as the pixel's (`own`, `normal` the same one whole): rt_same_surface_now's
// rule. Most taps lie on the pixel's own flat face and have its very bits.
bool rt_tile_faces(uint bits, uint own, float3 normal) {
    return bits == own || dot(rt_unpack_normal(f16tof32(bits)), normal) >= kRtSameFacing;
}

#endif  // NEBULA_RT_TILE_HLSLI
