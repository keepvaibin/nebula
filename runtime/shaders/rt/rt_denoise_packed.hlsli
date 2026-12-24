// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the unified denoiser's passes hand each other, packed (rt_denoise_*.hlsl; the reactive mask and the signals' views read it too).
// A light is one word (rt_tile.hlsli: nine bits a channel and an exponent), the two signals a texel: x the diffuse, y the specular. kNoLight, white
// as bright as the word goes, stands where a pixel has none: no sample this frame, or nothing remembered. What is averaged over many
// frames is rounded by a toss: to the nearest, a memory of thirty frames would stop short of a light it nears by less than half a step a frame.
#ifndef NEBULA_RT_DENOISE_PACKED_HLSLI
#define NEBULA_RT_DENOISE_PACKED_HLSLI

#include "rt_same_surface.hlsli"  // rt_tile.hlsli asks for it
#include "rt_tile.hlsli"

static const uint kNoLight = 0xFFFFFFFFu;
static const float kPackedMost = 6.0e4f;  // under what kNoLight reads as
uint denoise_packed(float3 light) {
    return rt_pack_light(min(rt_finite(light), kPackedMost));
}
uint denoise_tossed(float3 light, float3 toss) {
    return rt_pack_light_by(min(rt_finite(light), kPackedMost), toss);
}
float3 denoise_light(uint packed) {
    return packed == kNoLight ? float3(0.0f, 0.0f, 0.0f) : rt_light_of(packed);
}

// A signal's short memory as it is kept (RtRes::DiffuseFast, SpecularFast): x its fast average, one pixel's own; y how many frames stand behind the signal's
// memories and how far its light strays from frame to frame (RtMemory's spread, perceived), two half floats.
uint2 denoise_short(uint light, float frames, float spread) {
    return uint2(light, rt_halves(rt_finite(frames), rt_finite(spread)));
}
float short_frames(uint2 kept) {
    return f16tof32(kept.y & 0xFFFFu);
}
float short_spread(uint2 kept) {
    return f16tof32(kept.y >> 16u);
}

// What the pass over time tells the ones after it, of both signals (RtRes::DenoiseNoise): x the noise left in each, perceived, two half floats; y the whole
// frames behind them, a byte each, the frame before's pixels that showed the pixel's surface about where it stood and about where its image did
// (rt_footprint's four bits each, from bit 16), and how far the light of the two that changed more went (rt_light_went, a byte from bit 24).
uint2 denoise_told(float left_d, float left_s, float frames_d, float frames_s, uint stood, uint seen, float went) {
    const uint ages = uint(clamp(frames_d, 0.0f, 255.0f)) | uint(clamp(frames_s, 0.0f, 255.0f)) << 8u;
    return uint2(rt_halves(rt_finite(left_d), rt_finite(left_s)), ages | (stood & 15u) << 16u | (seen & 15u) << 20u | uint(255.0f * saturate(went) + 0.5f) << 24u);
}
float2 told_left(uint2 told) {
    return f16tof32(uint2(told.x, told.x >> 16u));
}
float2 told_frames(uint2 told) {
    return float2(float(told.y & 255u), float(told.y >> 8u & 255u));
}
uint told_stood(uint2 told) {
    return told.y >> 16u & 15u;
}
uint told_seen(uint2 told) {
    return told.y >> 20u & 15u;
}
float told_went(uint2 told) {
    return float(told.y >> 24u) / 255.0f;
}

#endif  // NEBULA_RT_DENOISE_PACKED_HLSLI
