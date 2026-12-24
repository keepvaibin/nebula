// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Lights and numbers in a few bits, for the images and the groups' memory of the filters (rt_denoise_packed.hlsli, rt_tile.hlsli). Plain words of 32 bits: every
// back end writes and reads those (R32_UINT), where a shared exponent of the hardware's is read alone and 11 bits a channel band.
// What is averaged over many frames, each frame's result kept in such a word, is rounded by a toss (`toss`, from 0 up to 1): up as often as the number lies near its
// next step. To the nearest (a toss of a half) a memory of thirty frames would stop short of a light it nears by less than half a step a frame, and stand there.
// C++ compiles this file too (rt_reuse_tests.cpp).
#ifndef NEBULA_RT_WORDS_HLSLI
#define NEBULA_RT_WORDS_HLSLI

// A light (0 or more) in 32 bits: nine bits a channel and one exponent for the three, its brightest channel right to one part in 512. Each channel is rounded up
// from its `toss` short of the next step.
uint rt_pack_light_by(float3 light, float3 toss) {
    const float r = clamp(light.x, 0.0f, 65408.0f), g = clamp(light.y, 0.0f, 65408.0f), b = clamp(light.z, 0.0f, 65408.0f);
    const float most = max(r, max(g, b));
    uint e = asuint(most) >> 23u;
    e = e > 111u ? e - 111u : 0u;  // from 2^-16 up
    float scale = asfloat((151u - e) << 23u);
    if (uint(most * scale + max(toss.x, max(toss.y, toss.z))) > 511u) {  // rounded up to the next power of two
        e += 1u;
        scale *= 0.5f;
    }
    return uint(r * scale + toss.x) | (uint(g * scale + toss.y) << 9u) | (uint(b * scale + toss.z) << 18u) | (e << 27u);
}
uint rt_pack_light(float3 light) {
    return rt_pack_light_by(light, float3(0.5f, 0.5f, 0.5f));
}
float3 rt_light_of(uint packed) {
    return float3(float(packed & 511u), float((packed >> 9u) & 511u), float((packed >> 18u) & 511u)) * asfloat((103u + (packed >> 27u)) << 23u);
}

// A deviation (perceived, up to 8) in the codes 0 to `last`: none, then even steps of its logarithm from 2^-13 up.
static const float kRtStrayLow = 13.0f, kRtStrayOctaves = 16.0f;
uint rt_stray_code(float stray, float last, float toss) {
    const float at = 1.0f + (log2(max(stray, 1e-9f)) + kRtStrayLow) * ((last - 1.0f) / kRtStrayOctaves);
    return uint(clamp(floor(at + toss), 0.0f, last));
}
float rt_stray_of(uint code, float last) {
    return code == 0u ? 0.0f : exp2((float(code) - 1.0f) * (kRtStrayOctaves / (last - 1.0f)) - kRtStrayLow);
}

// A memory's frames in eight bits: quarters of one up to 32, then twos up to 286 (half a second at 570 pictures a second).
uint rt_frames_code(float frames, float toss) {
    const float at = frames < 32.0f ? 4.0f * frames : 112.0f + 0.5f * frames;
    return uint(clamp(floor(at + toss), 0.0f, 255.0f));
}
float rt_frames_of(uint code) {
    return code < 128u ? 0.25f * float(code) : 2.0f * float(code) - 224.0f;
}
// The whole ones in three bits: 0 to 3 as they are, then which doubling from 4 they are in (4, 8, 16, 32 and more), read back as its middle.
uint rt_doublings_code(float frames) {
    return frames < 4.0f ? uint(max(frames, 0.0f)) : frames < 8.0f ? 4u : frames < 16.0f ? 5u : frames < 32.0f ? 6u : 7u;
}
float rt_doublings_of(uint code) {
    return code < 4u ? float(code) : 1.375f * float(1u << (code - 2u));
}

// How far off a thing stands in eight bits: sixteen codes an octave from 1 up to 62 757, right to 2.2 %.
uint rt_far_code(float away) {
    return uint(clamp(16.0f * log2(max(away, 1.0f)) + 0.5f, 0.0f, 255.0f));
}
float rt_far_of(uint code) {
    return exp2(float(code) / 16.0f);
}

// A number from 0 to 1 in the codes 0 to `last`, the steps finer toward 0 (its root's are even).
uint rt_root_code(float share, float last) {
    return uint(sqrt(saturate(share)) * last + 0.5f);
}
float rt_root_of(uint code, float last) {
    const float root = float(code) / last;
    return root * root;
}

#endif  // NEBULA_RT_WORDS_HLSLI
