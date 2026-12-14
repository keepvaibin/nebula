// SPDX-License-Identifier: GPL-3.0-only
// A mirrored look followed over the picture's own depths, one text for ssr_trace.hlsl, enhanced_shade.hlsl and C++
// (galaxy/render/pbr/enhanced_pbr.h). It takes the widest steps the levels of depth allow (each level holds the nearest
// distance of the four below it: Uludag 2014), settles where it meets a surface by halving, and says how far what it
// found may be believed: less toward the picture's edge, toward its reach and for a rough surface, and not at all where it
// met the side of a thing that the picture does not show (pbr_ssr_shown). The rest of the mirror's light is the surroundings' (pbr_mirror_light): the two shares are one.
//
// `Field` is the picture's depths: `float near_(int x, int y, uint level)`, the nearest distance from the eye along its
// look in a texel; a level's texels are 2^level of the first's.
#ifndef NEBULA_PBR_SSR_CORE_HLSLI
#define NEBULA_PBR_SSR_CORE_HLSLI

#include "enhanced_frame.hlsli"
#include "surface_closure.hlsli"

static const uint kPbrSsrTurns = 64u;     // reads before a look is given up
static const uint kPbrSsrHalvings = 5u;
static const float kPbrSsrClear = 1.001f; // a look along a floor is no deeper than it by this much: it has not met it
static const float kPbrSsrEdge = 0.1f;    // of the picture: where a find begins to count for less

struct PbrFound {
    float2 pixel;     // on the first level
    float share;      // 0 to 1: how far it is believed
    float length_;    // units from the surface
    float distance_;  // from the eye, along its look
    uint reads;
};

// How far a surface's roughness lets a find count.
inline float pbr_ssr_rough(float rough, float from, float gone) {
    const float x = saturate((gone - rough) / max(gone - from, 1e-4f));
    return x * x * (3.0f - 2.0f * x);
}

// The picture shows what faces the eye: a look meets that side where it goes against the face there, and otherwise the far
// side of a thing, whose light is not in the picture.
inline float pbr_ssr_shown(float3 face, float3 way) {
    return saturate(-dot(face, way) * 12.0f);
}

// From `at` along `way` (unit, the eye's space), over `across` by `down` texels of the first level, `levels` of them;
// `ray` a texel's look, `deep` how thick what is met is, of its distance; `reach` units.
template <typename Field>
inline PbrFound pbr_ssr_march(Field field, float4 ray, uint across, uint down, uint levels, float3 at, float3 way, float reach, float deep) {
    PbrFound r;
    r.pixel = float2(0.0f, 0.0f);
    r.share = 0.0f;
    r.length_ = 0.0f;
    r.distance_ = 0.0f;
    r.reads = 0u;
    // The look's end, held in front of the eye.
    const float first = -at.z;
    const float least = max(first * 0.05f, 1.0f);
    const float len = way.z > 0.0f ? min(reach, (first - least) / max(way.z, 1e-6f)) : reach;
    const float3 end = at + way * max(len, 0.0f);
    const float last = max(-end.z, 1e-3f);
    const float2 a = pbr_pixel(ray, at);
    const float2 b = pbr_pixel(ray, end);
    const float2 run = b - a;
    const float longest = max(abs(run.x), abs(run.y));
    const float wide = float(across);
    const float tall = float(down);
    if (first > least && len > 0.0f && longest > 1.0f) {
        const float over0 = 1.0f / first;
        const float over1 = 1.0f / last;
        const float step_x = run.x >= 0.0f ? 1.0f : 0.0f;
        const float step_y = run.y >= 0.0f ? 1.0f : 0.0f;
        const float by_x = abs(run.x) > 1e-6f ? 1.0f / run.x : 0.0f;
        const float by_y = abs(run.y) > 1e-6f ? 1.0f / run.y : 0.0f;
        const float nudge = 0.01f / longest;
        // It starts a texel and a half off, or it would meet its own surface.
        float t = 1.5f / longest;
        uint level = 0u;
        bool going = true;
        bool met = false;
        float t_in = t;
        float t_out = t;
        for (uint k = 0u; k < kPbrSsrTurns && going; ++k) {
            const float x = a.x + run.x * t;
            const float y = a.y + run.y * t;
            if (t >= 1.0f || x < 0.0f || y < 0.0f || x >= wide || y >= tall) {
                going = false;
            } else {
                const float size = float(1u << level);
                const float cx = floor(x / size);
                const float cy = floor(y / size);
                const float tx = by_x != 0.0f ? ((cx + step_x) * size - a.x) * by_x : 2.0f;
                const float ty = by_y != 0.0f ? ((cy + step_y) * size - a.y) * by_y : 2.0f;
                const float out_ = min(max(min(tx, ty) + nudge, t + nudge), 1.0f);
                const float nearest = field.near_(int(cx), int(cy), level) * kPbrSsrClear;
                ++r.reads;
                // The look's own distance over the texel; 1 / distance runs evenly over the picture.
                const float here = 1.0f / lerp(over0, over1, t);
                const float there = 1.0f / lerp(over0, over1, out_);
                const float farthest = max(here, there);
                if (farthest < nearest) {
                    t = out_;
                    level = min(level + 1u, levels - 1u);
                } else if (level > 0u) {
                    --level;
                } else if (min(here, there) <= nearest * (1.0f + deep)) {
                    met = true;
                    going = false;
                    t_in = t;
                    t_out = out_;
                } else {
                    t = out_;  // it goes on behind what stands here
                }
            }
        }
        if (met) {
            // Halved to where the look goes under the depths.
            for (uint j = 0u; j < kPbrSsrHalvings; ++j) {
                const float mid = 0.5f * (t_in + t_out);
                const float x = clamp(a.x + run.x * mid, 0.0f, wide - 1.0f);
                const float y = clamp(a.y + run.y * mid, 0.0f, tall - 1.0f);
                const bool under = 1.0f / lerp(over0, over1, mid) >= field.near_(int(x), int(y), 0u) * kPbrSsrClear;
                t_out = under ? mid : t_out;
                t_in = under ? t_in : mid;
            }
            const float hit = 1.0f / lerp(over0, over1, t_out);
            r.pixel = float2(clamp(a.x + run.x * t_out, 0.0f, wide), clamp(a.y + run.y * t_out, 0.0f, tall));
            r.distance_ = hit;
            r.length_ = saturate(t_out * over1 * hit) * len;
            const float ex = min(r.pixel.x, wide - r.pixel.x) / (wide * kPbrSsrEdge);
            const float ey = min(r.pixel.y, tall - r.pixel.y) / (tall * kPbrSsrEdge);
            const float edge = saturate(ex) * saturate(ey);
            const float spent = saturate((1.0f - t_out) * 5.0f);
            r.share = edge * spent;
        }
    }
    return r;
}

// The level of the picture whose texel is as wide as a rough mirror's cone is where it ends: `unit_` the texels a unit
// covers at a distance of one.
inline float pbr_cone_level(float length_, float rough, float distance_, float unit_) {
    const float width = 2.0f * length_ * rough * rough;
    return max(log2(max(width * unit_ / max(distance_, 1e-3f), 1.0f)), 0.0f);
}

// The mirror's light: what was found for its share, the surroundings for the rest. Never more than the larger of the two.
inline float3 pbr_mirror_light(float3 found, float share, float3 surroundings) {
    return lerp(surroundings, found, saturate(share));
}
// What surrounds a place along a way: the sky for as much of it as is open there, the baked light for the rest.
inline float3 pbr_surroundings(float3 sky, float3 baked, float open_) {
    return lerp(baked, sky, saturate(open_));
}
// How much of the sky along a way is open to a place, by what the baked light says comes from there over what the open
// would give: a cave mirrors its walls and not the sky outside.
inline float pbr_sky_open(float3 baked, float3 of_the_open) {
    const float has = pbr_luminance(baked);
    const float most = pbr_luminance(of_the_open);
    return most > 1e-6f ? saturate(has / most) : 0.0f;
}

#endif
