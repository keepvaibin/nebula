// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The falls' feet (audit 03 section 6). The sheets themselves are the tracer's (rt_waves.hlsli, from the falls' table).
//
//   ribbon_plunge    the plunge line: one oscillating splash per base sample into the ripple grids (and the wake grid
//                    where the water lands faster than 300 units/s), so the pool below churns where the fall hits it.
//
// Bindings: b0 the constants; u0 the splashes.
#include "water_common.hlsli"

struct RibbonConstants {
    float2 plunge_from;      // the line it falls to, on the ripple window's plane
    float2 plunge_to;
    float plunge_radius;     // half the base thickness
    float plunge_frequency;  // radians/s
    float plunge_strength;   // units a point adds in a game step
    uint plunge_samples;
    uint splash_first;       // where its records start in g_splashes
    uint3 pad;
};
ConstantBuffer<RibbonConstants> g_ribbon : register(b0);

RWStructuredBuffer<Splash> g_splashes : register(u0);

// A small hash for the plunge points' phases (stable per sample, so the pool's pattern does not jump).
float hash11(uint x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return float(x) / 4294967296.0f;
}

[numthreads(64, 1, 1)]
void ribbon_plunge(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_ribbon.plunge_samples) {
        return;
    }
    const float u = (float(id.x) + 0.5f) / float(g_ribbon.plunge_samples);
    Splash s;
    s.xz = lerp(g_ribbon.plunge_from, g_ribbon.plunge_to, u);
    s.radius = g_ribbon.plunge_radius;
    s.strength = g_ribbon.plunge_strength;
    // A whole number of turns in the waves' loop, as every wave has: its clock starts over without a jump.
    const float turn = 2.0f * kWaterPi / kWaveLoopSeconds;
    s.frequency = turn * round(g_ribbon.plunge_frequency * (0.8f + 0.4f * hash11(id.x * 2u + 1u)) / turn);
    s.phase = 2.0f * kWaterPi * hash11(id.x * 2u);
    s.kind = kSplashPlunge;
    s.pad = 0u;
    g_splashes[g_ribbon.splash_first + id.x] = s;
}
