// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// How a lamp's light falls off (rt_common.hlsli emitter_light; the host's test compiles this text too): one over the
// distance squared, the source's own size added so that a point on it stays finite, with a soft end at the reach, the
// window of Karis, "Real Shading in Unreal Engine 4" (SIGGRAPH 2013): saturate(1 - (d / reach)^4)^2. At half its reach
// a lamp keeps 88 % of its true light (the window on d^2 kept 56 %: small dim pools with dark between them).
#ifndef NEBULA_RT_FALLOFF_HLSLI
#define NEBULA_RT_FALLOFF_HLSLI

// The soft end: `far2` the distance squared, `reach2` the reach squared (never 0).
float rt_reach_window(float far2, float reach2) {
    const float x = far2 / reach2;
    const float inside = saturate(1.0f - x * x);
    return inside * inside;
}
// The share of the colour a lamp's emitter carries (rt_emitters.cpp finish: its light at its source's radius) at `far2`
// from it: r^2 / (d^2 + r^2), 0 for a light of no size (as everywhere for it).
float rt_lamp_falloff(float far2, float near2, float reach2) {
    return near2 > 0.0f ? near2 / (far2 + near2) * rt_reach_window(far2, reach2) : 0.0f;
}

// A hot body's three bytes on the plain route are its light, linear (rt_record.h rt_hot_emission_bytes): its strength is
// the most of them, 0 where the game has faded its glow to black, and its hue them over rt_hot_over of it, never over 0.
float rt_hot_peak(float r, float g, float b) {
    const float most = max(r, max(g, b));
    return most > 0.002f ? most : 0.0f;
}
float rt_hot_over(float peak) {
    return max(peak, 1e-4f);
}

#endif
