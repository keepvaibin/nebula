// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The look of the melt and its crust (kThickLava, kThickLavaCrust of rt_thick.hlsli), read from the picture the cook made of
// the game's own (crates/nebula-import/src/cook/lava_picture.rs): rgb the light the place gives, alpha how high its crust
// stands, 1 the plates and low the melt in the cracks. Crust is dark rock that takes the scene's light and a dull mirror;
// melt gives its own. One text for the shaders and C++ (thick_lava_tests.cpp).
#ifndef NEBULA_RT_THICK_LAVA_HLSLI
#define NEBULA_RT_THICK_LAVA_HLSLI

#include "rt_thick.hlsli"

// The light a texel of 1 stands for, over the stage's white (lava_picture.rs SHOWN): a lava is as bright as the game draws it
// in every stage, however dark the stage is. What it gives to other things is bounded apart (rt_shade.hlsli rt_sea_given).
static const float kLavaShown = 3.0f;
// Fresh basalt, its glassy skin whole, and the melt where it lies open: a liquid's own even face. Albedos linear; the melt's
// is nearly none, or the sun lays a pale veil over the red with a hard edge where a shadow begins.
static const float3 kLavaCrustColour = float3(0.028f, 0.021f, 0.018f);
static const float3 kLavaMeltColour = float3(0.006f, 0.002f, 0.001f);
static const float kLavaCrustRough = 0.70f, kLavaMeltRough = 0.26f;
// The sun's share on it. Real melt outshines the sun's light on it; the game's lavas give 8 to 60 cd/m2, so that they are red
// and light the stone beside them softly, and the sun is taken down with them.
static const float kLavaSun = 0.1f;

// How much more a lava gives to what lies `far_` units from it than to what is far off, by the length of the ray that meets it:
// rock within a few metres is warm, and where it dips in it is hot (the melt heats it; a camera sees the rim glow). No light at
// a distance: a cave's stone keeps its own colour.
static const float kLavaShoreWarm = 3.0f, kLavaShoreWide = 200.0f;  // units
static const float kLavaRimHot = 16.0f, kLavaRimWide = 50.0f;
inline float lava_shore(float far_) {
    const float d = max(far_, 0.0f);
    return 1.0f + kLavaShoreWarm * exp(-d / kLavaShoreWide) + kLavaRimHot * exp(-d / kLavaRimWide);
}

// What it mirrors, by the same rule: a melt's own light outshines the sky's on it, and here its light is taken down to the game's
// red, so what lies on it is taken down too. Whole, the pale sky (a mirror rises to 1 at a flat look) was a milky veil over
// every lava seen along its surface, and a grid of pale specks over one seen through a bubble.
static const float kLavaMirror = 0.05f;
template <typename Look>
inline Look lava_outshines(Look o) {
    o.mirror = o.mirror * kLavaMirror;
    o.mirror_f0 = o.mirror_f0 * kLavaMirror;
    o.mirror_f90 = o.mirror_f90 * kLavaMirror;
    return o;
}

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
    s.emission = given / kept * kLavaShown;
    const float open = lava_open(l.height);
    s.colour = lerp(kLavaCrustColour, kLavaMeltColour, open);
    const float own = lerp(kLavaCrustRough, kLavaMeltRough, saturate(2.0f * open));  // dull on the plates alone
    s.rough = sqrt(sqrt(saturate(own * own * own * own + l.slope_lost)));
    return s;
}

#endif
