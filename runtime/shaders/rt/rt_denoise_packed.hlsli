// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the unified denoiser's passes hand each other and the next frame, in words of 32 bits (rt_denoise_*.hlsl; the composite, the rays that meet what the
// screen showed, the reactive mask and the signals' views read them too). One word a light (rt_words.hlsli rt_pack_light_by); where an image holds both signals its
// texel is two words, x the diffuse, y the specular. kNoLight, white as bright as the word goes, stands where a pixel has none: no sample this frame, or nothing
// remembered; kNoLobe where a raw signal has none by its surface: no ray was cast for its faces (rt_raw_hold.hlsl). What a memory is made of again each frame is rounded by a toss (rt_words.hlsli says why).
// C++ compiles this file too (rt_reuse_tests.cpp): a memory of thirty frames kept in these words, near black and near white.
#ifndef NEBULA_RT_DENOISE_PACKED_HLSLI
#define NEBULA_RT_DENOISE_PACKED_HLSLI

#include "rt_safe.hlsli"
#include "rt_words.hlsli"

static const uint kNoLight = 0xFFFFFFFFu, kNoLobe = 0xFFFFFFFEu;
static const float kPackedMost = 6.0e4f;  // under what the two read as: every word of a light is under both
uint denoise_tossed(float3 light, float3 toss) {
    return rt_pack_light_by(min(rt_finite(light), float3(kPackedMost, kPackedMost, kPackedMost)), toss);
}
uint denoise_packed(float3 light) {
    return denoise_tossed(light, float3(0.5f, 0.5f, 0.5f));
}
float3 denoise_light(uint packed) {
    return packed >= kNoLobe ? float3(0.0f, 0.0f, 0.0f) : rt_light_of(packed);
}

// Whether the denoiser leaves a group of 8 x 8 pixels as it is in frame `now` (rt_surface_groups.hlsli): `shown` the last frame in which it showed a surface, `told` that
// the denoiser ran in the two frames before. The two after `shown` it still works at the group, whose pixels it writes empty in one image of each pair and then in the other.
static const uint kRtGroupEmptied = 2u;
bool rt_group_left(uint now, uint shown, bool told) {
    return told && now - shown > kRtGroupEmptied;
}

// What the first pass tells of a pixel (RtRes::SignalsHit): `hit` how far off the specular's image stands, a half float (0: no specular sample); `rough` the
// lobe's roughness, finer toward a mirror's; `wide` how wide the diffuse's disc may go (rt_diffuse_share); whether the pixel's own thing `changes` by itself; and
// `most`, the share of a whole memory's frames the specular may hold, finer toward none.
uint denoise_traits(float hit, float rough, float wide, bool changes, float most) {
    return (f32tof16(clamp(rt_finite(hit), 0.0f, kHalfMost)) & 0x7FFFu) | (rt_root_code(rt_finite(rough), 127.0f) << 15u) | (uint(15.0f * saturate(rt_finite(wide)) + 0.5f) << 22u) |
           ((changes ? 1u : 0u) << 26u) | (rt_root_code(rt_finite(most), 31.0f) << 27u);
}
// The word of a pixel that takes no traced light (rt_takes_none, or none is there). An image as near as its hit is no pixel's, so that no other pixel has the word.
static const uint kTraitsNone = 1u | 127u << 15u;
float traits_hit(uint traits) {
    return f16tof32(traits & 0x7FFFu);
}
float traits_rough(uint traits) {
    return rt_root_of((traits >> 15u) & 127u, 127.0f);
}
float traits_wide(uint traits) {
    return float((traits >> 22u) & 15u) / 15.0f;
}
bool traits_changes(uint traits) {
    return ((traits >> 26u) & 1u) != 0u;
}
float traits_most(uint traits) {
    return rt_root_of(traits >> 27u, 31.0f);
}

// How old the two memories are and how far their lights stray from frame to frame (RtRes::SignalsAge), kept from frame to frame: a signal's sixteen bits, its
// frames (rt_frames_code) and its spread (rt_stray_code) in a byte each, the diffuse's low.
uint denoise_age(float frames, float spread, float toss) {
    return rt_frames_code(rt_finite(frames), toss) | (rt_stray_code(rt_finite(spread), 255.0f, toss) << 8u);
}
float age_frames(uint ages, uint signal) {
    return rt_frames_of((ages >> (16u * signal)) & 255u);
}
float age_spread(uint ages, uint signal) {
    return rt_stray_of((ages >> (16u * signal + 8u)) & 255u, 255.0f);
}

// What the pass over time tells the ones after it, of both signals (RtRes::DenoiseNoise): the noise left in each, perceived (seven bits each, from bit 0); the frame
// before's pixels that showed the pixel's surface about where it stood and about where its image did (rt_footprint's four bits each, from bit 14); how far the light
// of the two that changed more went (rt_light_went, four bits from bit 22); and the frames behind them (rt_doublings_code, from bit 26).
uint denoise_told(float left_d, float left_s, float frames_d, float frames_s, uint stood, uint seen, float went) {
    return rt_stray_code(rt_finite(left_d), 127.0f, 0.5f) | (rt_stray_code(rt_finite(left_s), 127.0f, 0.5f) << 7u) | ((stood & 15u) << 14u) | ((seen & 15u) << 18u) |
           (uint(15.0f * saturate(went) + 0.5f) << 22u) | (rt_doublings_code(frames_d) << 26u) | (rt_doublings_code(frames_s) << 29u);
}
float told_left(uint told, uint signal) {
    return rt_stray_of((told >> (7u * signal)) & 127u, 127.0f);
}
float told_frames(uint told, uint signal) {
    return rt_doublings_of((told >> (26u + 3u * signal)) & 7u);
}
uint told_stood(uint told) {
    return (told >> 14u) & 15u;
}
uint told_seen(uint told) {
    return (told >> 18u) & 15u;
}
float told_went(uint told) {
    return float((told >> 22u) & 15u) / 15.0f;
}

#endif  // NEBULA_RT_DENOISE_PACKED_HLSLI
