// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The look of the melt and its crust (kThickLava, kThickLavaCrust of rt_thick.hlsli), read from the picture the cook made of
// the game's own (crates/nebula-import/src/cook/lava_picture.rs): rgb the light the place gives, alpha how high its crust
// stands, 1 the plates and low the melt in the cracks. Crust is dark rock that takes the scene's light and a dull mirror;
// melt gives its own. One text for the shaders and C++ (thick_lava_tests.cpp).
#ifndef NEBULA_RT_THICK_LAVA_HLSLI
#define NEBULA_RT_THICK_LAVA_HLSLI

#include "rt_thick.hlsli"

// The light a texel of 1 stands for, over the light the surface's row sets (lava_picture.rs LIGHT_MOST).
static const float kLavaLightMost = 1.0f;
// Fresh basalt, its glassy skin whole, and the melt where it lies open: a liquid's own even face. Albedos linear.
static const float3 kLavaCrustColour = float3(0.040f, 0.036f, 0.034f);
static const float3 kLavaMeltColour = float3(0.020f, 0.016f, 0.014f);
static const float kLavaCrustRough = 0.62f, kLavaMeltRough = 0.34f;

// Whether a record's height word names lava, whose colour map holds light and height.
inline bool thick_is_lava(uint word) {
    return thick_kind(word) >= kThickLava;
}

// How far the melt lies open where the crust stands `height` high: closed on the darkest plates alone, and its shore is a
// slope, not an edge.
inline float lava_open(float height) {
    const float t = saturate((0.95f - height) / 0.4f);
    return t * t * (3.0f - 2.0f * t);
}

// What a surface is there: colour and emission linear, the emission in the scene's units.
struct LavaLook {
    float3 colour;
    float3 emission;
    float rough;
};
// Its look at a place of height `l.height`, the slopes its footprint no longer shows in its roughness. `light`: what its row
// sets; `given`: that light times the picture's rgb, as the maps are read (rt_paint_at).
inline LavaLook lava_look(ThickLook l, float3 light, float3 given) {
    LavaLook s;
    const float3 kept = max(light, float3(1e-6f, 1e-6f, 1e-6f));
    // The row says how much light, the picture its colour.
    s.emission = given / kept * (kLavaLightMost * dot(light, float3(0.2126f, 0.7152f, 0.0722f)));
    const float open = lava_open(l.height);
    s.colour = lerp(kLavaCrustColour, kLavaMeltColour, open);
    const float own = lerp(kLavaCrustRough, kLavaMeltRough, open);
    s.rough = sqrt(sqrt(saturate(own * own * own * own + l.slope_lost)));
    return s;
}

#endif
