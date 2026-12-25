// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A light in one plain word of 32 bits: every back end writes and reads those (R32_UINT), where a shared exponent of the hardware's is read alone and 11 bits a
// channel band.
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

#endif  // NEBULA_RT_WORDS_HLSLI
