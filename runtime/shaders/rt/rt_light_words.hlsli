// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// One light in a word of 32 bits (rt_words.hlsli rt_pack_light_by), as the raw signals another denoiser takes, the light on what the screen showed and the traced
// picture's two images are kept. kNoLight, white as bright as the word goes, stands where a pixel has none: no ray this frame, or nothing there; kNoLobe where a raw
// signal has none by its surface: no ray was cast for its faces (rt_raw_hold.hlsl).
#ifndef NEBULA_RT_LIGHT_WORDS_HLSLI
#define NEBULA_RT_LIGHT_WORDS_HLSLI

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

#endif  // NEBULA_RT_LIGHT_WORDS_HLSLI
