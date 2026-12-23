// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The soft glow of a stage's lighting sky (rt_sky.hlsli; the host's test compiles this text too): the light a stage whose
// drawn sky is too dim (night, space, a room) is lit by besides it, brighter above and toward its brightest part. Its
// mean over every direction is 1 to 1.1, so the sky's mean stays about the number the stage's row gives.
#ifndef NEBULA_RT_SKY_GLOW_HLSLI
#define NEBULA_RT_SKY_GLOW_HLSLI

static const float kRtGlowAbove = 0.6f, kRtGlowToward = 0.9f, kRtGlowLeast = 0.7f;

// `above`: the cosine to the world's up; `toward`: to the sky's brightest part. 1 + 0.6 above + 0.9 (max(toward, 0)^2 -
// 1/6): the last term's mean over the sphere is 0. At most 2.35, and never under kRtGlowLeast: in space the ground hangs any way
// about, and a deck that faces the world's down is no darker a place than one that faces its up.
float rt_sky_glow_shape(float above, float toward) {
    const float bright = max(toward, 0.0f);
    return max(1.0f + kRtGlowAbove * above + kRtGlowToward * (bright * bright - 1.0f / 6.0f), kRtGlowLeast);
}

// One channel of the sky along a way with the stage's second body in it: `toward` the cosine to the body's middle, `rim`
// that of its radius, `body` the body's light there. Within it the sky is at least the body's light (what the picture
// already shows of it counts), with a soft edge.
float rt_sky_body(float sky, float toward, float rim, float body) {
    return sky + max(body - sky, 0.0f) * saturate((toward - rim) * 4.0f);
}

#endif
