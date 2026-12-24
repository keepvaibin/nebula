// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The unified denoiser's third and last pass: each signal over space, then steadied over what was shown.
//   Its own light first: a pixel past what the 3 x 3 of its own surface holds is drawn to their median (perceived, so in the dark as in the light), softly: a
//   mirror's own small bright image has neighbours like it, a speck has none.
//   Then a disc of eight taps laid in the surface's plane and turned every frame (denoise_turn_wide). Its radius is what the light allows: the diffuse's by how
//   far off its source stands, 4 pixels at a contact and 40 for a far bounce (rt_diffuse_radius); the specular's by its lobe's footprint on the image it shows,
//   under two pixels on a mirror and up to 28 on a brushed metal (rt_specular_radius); each drawn in as its noise is averaged away. A tap counts by its plane,
//   its facing (round a ring or a glove, never past a corner) and its light, luma and both chromas perceived, against the noise left there: a shadow in the
//   dark is kept as a bright one is. Every pixel is filtered, whatever its roughness.
//   Where a tap finds no surface of the pixel's own the one as far across the pixel is asked, and past the picture's edge that one alone (rt_within): along an
//   outline, at the picture's border and in its corners a disc has the taps it has in the middle.
//   A pixel new on the picture (uncovered, or its light just changed) has a frame or two of rays behind it and would show their grain. Until it has four its
//   disc is wider, up to sixteen pixels, and has sixteen taps, looked for a third as far out too, and it counts for less itself. Each counts by its roughness
//   too, by the frames behind it, and by its light against the nine's mean and what one frame strays by there (rt_noise_root): where a ray in forty brings the
//   light its first frame is black, and its neighbours' is no other. One that finds hardly any (a wire, a leaf a pixel wide) is filled by the eight beside it,
//   whatever they are, by the same weights, and counts as one of them: its own ray alone is never the picture.
//   Last a third of this frame over what was shown at the same place in the frame before, held within what the nine and the disc leave of their spread: the
//   grain of the disc's turns stands still, and nothing is dragged that this frame does not hold.
// DiffuseOut (the light on the body) and SpecularOut (what its faces see) are what the composite takes (rt_apply.hlsl); LightSeen what the next frame's rays take
// where they meet what the screen showed.
// NEBULA_RT_BLUR_LAST: the short denoiser's (rt_denoise_blur_last.hlsl), which steadies nothing: there the disc stands still.
#include "rt_denoise_common.hlsli"
#include "rt_denoise_tile.hlsli"
#include "rt_surface_groups.hlsli"

Texture2D<uint2> g_slow : register(t9);     // the two averages (rt_denoise_packed.hlsli)
Texture2D<float4> g_guide : register(t10);
Texture2D<float4> g_normals : register(t11);
Texture2D<uint> g_told : register(t12);     // denoise_told: the noise left in the two, the frames behind them, which pixels showed the surface where it and its image stood
Texture2D<uint> g_traits : register(t13);   // denoise_traits: the lobe's roughness, how wide the diffuse's disc goes, how far off the specular's image is
Texture2D<uint> g_diffuse_fast : register(t14);
Texture2D<uint> g_ages : register(t15);
#ifndef NEBULA_RT_BLUR_LAST
Texture2D<float4> g_motion : register(t16);
Texture2D<float2> g_move : register(t17);   // the specular image's move
Texture2D<uint> g_diffuse_before : register(t18);
Texture2D<uint> g_specular_before : register(t19);
#endif
RT_FORMAT(r32ui) RWTexture2D<uint> g_diffuse_out : register(u0);
RT_FORMAT(r32ui) RWTexture2D<uint> g_specular_out : register(u1);
RT_FORMAT(r32ui) RWTexture2D<uint> g_seen : register(u2);  // denoise_seen_light

static const uint kTaps = 8u, kTapsYoung = 16u;
static const float kAnyLight = 1.0e3f;  // the noise of a pixel with nothing behind it: whatever light its surface has is its own
static const float kFarthest = 64.0f;     // pixels: no disc is wider
static const float kSteadyFrames = 3.0f, kSteadyRoom = 1.25f;
static const uint kLooks = 2u, kLooksYoung = 4u;  // the places a tap is looked for at: its own, across the pixel; a young one's a third as far out both ways
static const float kFound = 0.5f;                 // what a young pixel's taps count for together, under which it has hardly any
static const float kLeastAlike = 0.1f, kLeastAgrees = 0.01f;  // how little a stand-in may count for by its surface's plane, facing or roughness, and by its light
// How far a young pixel's disc goes at the least, pixels: sixteen with nothing behind it, eight when it is nearly done.
float young_reach(float frames) {
    return 2.0f * lerp(8.0f, 4.0f, saturate(frames / kRtYoungFrames));
}

// The median of nine by Paeth's network of nineteen exchanges.
void sort2(inout float a, inout float b) {
    const float least = min(a, b);
    b = max(a, b);
    a = least;
}
float median9(float v[9]) {
    sort2(v[1], v[2]); sort2(v[4], v[5]); sort2(v[7], v[8]);
    sort2(v[0], v[1]); sort2(v[3], v[4]); sort2(v[6], v[7]);
    sort2(v[1], v[2]); sort2(v[4], v[5]); sort2(v[7], v[8]);
    v[3] = max(v[0], v[3]); v[5] = min(v[5], v[8]); sort2(v[4], v[7]);
    v[6] = max(v[3], v[6]); v[4] = max(v[1], v[4]); v[2] = min(v[2], v[5]);
    v[4] = min(v[4], v[7]); sort2(v[4], v[2]); v[4] = max(v[6], v[4]);
    return min(v[4], v[2]);
}

// The pixel's surface.
struct Surface {
    int2 pixel;
    float4 guide;
    float3 normal, place;
    float rough, wide;  // its lobe's roughness, and a pixel's size there
};
// One signal at the pixel: what the nine of its surface say, and what its disc gathers.
struct Signal {
    float3 light;       // the pixel's own, its speck drawn in
    float3 mean, wide;  // the nine's mean and spread, as light
    float3 like;        // what a tap's light is held against, perceived
    float own;          // what the pixel's own light counts for
    float frames, left, radius, across;
    bool young;
    float3 sum;
    float weight, square;  // the taps' weights and those squared
};
void tap_add(inout Signal s, float3 light, float w) {
    s.sum += light * w;
    s.weight += w;
    s.square += w * w;
}

// How much of a signal a pixel (`theirs` its guide) may share by its surface: its plane within `room`, its facing and its roughness, each no less than `least`. The
// roughness is the lobe's, and a young pixel's taps go by it in both signals.
float alike(uint signal, bool young, Surface on, int2 at, float4 theirs, float room, float least) {
    const float facing = dot(rt_unpack_normal(theirs.a), on.normal);
    float w = max(denoise_plane(denoise_place(at, theirs.r), on.place, on.normal, room), least);
    w *= max(signal == 0u ? rt_diffuse_facing(facing) : rt_specular_facing(facing, on.rough), least);
    [branch] if (w > 0.0f && (signal == 1u || young)) {
        w *= max(rt_lobes_alike(on.rough, traits_rough(g_traits.Load(int3(at, 0)))), least);
    }
    return w;
}
// And by its light, against the noise left in the two, with as many frames behind it as make it old.
float agrees(uint signal, Signal s, int2 at, float3 light) {
    const uint tells = g_told.Load(int3(at, 0));
    const float behind = told_frames(tells, signal);
    const float strays = told_left(tells, signal) * (s.young ? rt_noise_root(behind, signal == 0u ? kRtHeldDiffuse : kRtHeldSpecular, rt_history_scale()) : 1.0f);
    return rt_light_weight(rt_apart(rt_perceive(light), s.like), max(s.left, strays), s.like.x) * min(behind / kRtYoungFrames, 1.0f);
}
// The eight beside a young pixel that found hardly a tap.
void stand_in(uint signal, inout Signal s, Surface on, int middle) {
    const float alone = 1.0f - saturate(s.weight / kFound);
    [branch] if (alone > 0.0f) {
        float stood = 0.0f, count = 0.0f;
        [loop] for (int k = 0; k < 9; ++k) {
            const int near = middle + (k / 3 - 1) * kTileSide + k % 3 - 1;
            const uint2 theirs = s_light[near];
            if (k == 4 || s_facing[near] == 0u || theirs[signal] == kNoLight) {
                continue;
            }
            const int2 at = on.pixel + int2(k % 3 - 1, k / 3 - 1);
            const float3 light = denoise_light(theirs[signal]);
            const float w = alone * alike(signal, true, on, at, g_guide.Load(int3(at, 0)), 0.01f * on.guide.r + 1.0f, kLeastAlike) * max(agrees(signal, s, at, light), kLeastAgrees);
            tap_add(s, light, w);
            stood += w;
            count += 1.0f;
        }
        s.own = count > 0.0f ? lerp(s.own, min(s.own, stood / count), alone) : s.own;
    }
}

// The nine about the pixel in the tile, those of its own surface (`there`, a bit each) that have a light. Where one has none or is another surface the mean of the
// others stands in: as copies of the pixel a speck beside an edge was its own neighbour, and passed.
Signal signal_of(uint signal, int middle, uint there) {
    Signal s = (Signal)0;
    const float3 own = denoise_light(s_light[middle][signal]);
    float3 near[9], others = float3(0.0f, 0.0f, 0.0f), square = others;
    float lumas[9], count = 0.0f, first = 0.0f, squares = 0.0f;  // of the perceived lumas
    uint have = s_light[middle][signal] != kNoLight ? 16u : 0u;
    [unroll] for (int k = 0; k < 9; ++k) {
        const uint light = s_light[middle + (k / 3 - 1) * kTileSide + k % 3 - 1][signal];
        const bool counts = (there >> uint(k) & 1u) != 0u && light != kNoLight;
        have |= counts ? 1u << uint(k) : 0u;
        near[k] = counts ? denoise_light(light) : own;
        others += counts ? near[k] : float3(0.0f, 0.0f, 0.0f);
        count += counts ? 1.0f : 0.0f;
    }
    others = count > 0.5f ? others / count : own;
    [unroll] for (int n = 0; n < 9; ++n) {
        const float3 light = (have >> uint(n) & 1u) != 0u ? near[n] : others;
        lumas[n] = rt_perceived(rt_ycocg_luma(light));
        s.mean += light / 9.0f;
        square += light * light / 9.0f;
        first += lumas[n];
        squares += lumas[n] * lumas[n];
    }
    s.wide = sqrt(max(square - s.mean * s.mean, 0.0f));
    const float has = lumas[4], middle_ = median9(lumas);
    // The others' spread: the pixel's own share of it taken out, or a speck would make its own room.
    const float rest = (first - has) / 8.0f, strays = sqrt(max((squares - has * has) / 8.0f - rest * rest, 0.0f));
    const float room = 2.0f * strays + 0.06f * middle_ + 1e-3f;
    s.light = own;
    if (abs(has - middle_) > room) {
        const float3 hue = has > middle_ ? own : s.mean;
        s.light = hue * ((exp2(middle_ + clamp(has - middle_, -room, room)) - 1.0f) / max(rt_ycocg_luma(hue), 1e-6f));
    }
    return s;
}

#ifndef NEBULA_RT_BLUR_LAST
// A signal over what was shown of it about where it `stood`, by the pixels the pass over time found to show it there (`taken`, rt_footprint's; none where there
// is no frame before): as light, not perceived, where the few bright of the nine stand nearer to the rest, and what was shown was drawn to the dark side.
float3 steadied(Texture2D<uint> image, float2 stood, uint taken, Signal s, float3 light) {
    const float2 at = stood - 0.5f, corner = floor(at), part = at - corner;
    float3 shown = float3(0.0f, 0.0f, 0.0f);
    float weight = 0.0f;
    [unroll] for (int tap = 0; tap < 4; ++tap) {
        [branch] if ((taken >> uint(tap) & 1u) != 0u) {
            const int2 offset = int2(tap & 1, tap >> 1);
            const float w = (offset.x != 0 ? part.x : 1.0f - part.x) * (offset.y != 0 ? part.y : 1.0f - part.y);
            shown += denoise_light(image.Load(int3(int2(corner) + offset, 0))) * w;
            weight += w;
        }
    }
    // One frame behind it is half of what may stay, not none: a mirror whose image slides holds one, and its picture was there the frame before.
    const float keep = weight > 0.5f ? min(1.0f - 1.0f / rt_lasts(kSteadyFrames, rt_history_scale()), 1.0f - 1.0f / (s.frames + 1.0f)) : 0.0f;
    // The spread a disc leaves of the nine's: whole where it took no tap, and the nine's mean then stands for its own.
    const float leaves = sqrt(s.square) / max(s.weight, 1e-6f);
    const float3 mean = lerp(light, s.mean, leaves * leaves), wide = kSteadyRoom * leaves * s.wide + 0.01f * mean + 5e-4f;
    return lerp(light, clamp(shown / max(weight, 1e-6f), mean - wide, mean + wide), keep);
}
#endif

// A pixel of a surface: both signals over one turned disc.
void blur_pixel(uint2 id, int middle, int2 size) {
    const int2 pixel = int2(id);
    const int3 here = int3(pixel, 0);
    const float4 guide = g_guide.Load(here);
    const uint told = g_told.Load(here), traits = g_traits.Load(here);
    Surface on;
    on.pixel = pixel;
    on.guide = guide;
    on.normal = rt_unpack_normal(guide.a);
    on.place = denoise_place(pixel, guide.r);
    on.rough = traits_rough(traits);
    on.wide = abs(g_ray.x) * guide.r;
    uint there = 0u;
    [unroll] for (int n = 0; n < 9; ++n) {
        there |= n != 4 && tile_same(middle, on.normal, middle + (n / 3 - 1) * kTileSide + n % 3 - 1) ? 1u << uint(n) : 0u;
    }
    float3 side, up;
    denoise_sides(rt_unoct(g_normals.Load(here).rg), side, up);
    const float curve = denoise_lay(g_guide, pixel, guide, size, on.normal, on.wide, side, up);
    Signal both[2];
    [unroll] for (uint made = 0u; made < 2u; ++made) {
        Signal s = signal_of(made, middle, there);
        s.frames = told_frames(told, made);
        s.young = s.frames < kRtYoungFrames;  // (an exact mirror's image too: its way is no chance, the light of what it meets is)
        s.like = rt_perceive(s.young ? s.mean : s.light);
        s.left = s.frames < 0.5f ? kAnyLight : told_left(told, made);
        // Whole from noise of a twenty-fifth of the light on.
        const float noise = 25.0f * s.left / (s.like.x + 0.002f);
        s.radius = made == 0u ? rt_diffuse_radius(traits_wide(traits), 0.25f + noise) : rt_specular_radius(on.rough, guide.r, traits_hit(traits), abs(g_ray.x), noise);
        s.radius = s.young ? max(s.radius, max(young_reach(s.frames) * (made == 0u ? 1.0f : smoothstep(0.0f, 0.25f, on.rough)), 1.5f)) : s.radius;
        s.across = rt_across_bend(s.radius * on.wide, curve, made == 0u ? 0.4f : 0.02f + 0.75f * on.rough * on.rough, on.wide);
        s.own = s_light[middle][made] == kNoLight ? 0.0f : s.young ? (0.25f + s.frames) / kRtYoungFrames : 1.0f;
        both[made] = s;
    }
#ifdef NEBULA_RT_BLUR_LAST
    const float turn = denoise_turn_wide(2u);
#else
    const float turn = denoise_turn_wide(g_more.y + 2u);
#endif
    const uint taps = both[0].young || both[1].young ? kTapsYoung : kTaps;
    [loop] for (uint k = 0u; k < taps; ++k) {
        [unroll] for (uint signal = 0u; signal < 2u; ++signal) {
            const uint count = both[signal].young ? kTapsYoung : kTaps;
            const float radius = both[signal].radius;
            if (radius < 0.5f || k >= count) {
                continue;
            }
            const float2 disc = denoise_tap(k, count, turn);
            const float3 aim = on.place + side * (disc.x * radius * on.wide) + up * (disc.y * both[signal].across);
            const int2 by = int2(floor(clamp(denoise_seen(aim) - float2(pixel), -kFarthest, kFarthest)));
            // The plane's room grows with the reach, or a curve's own bend would end it.
            const float room = 0.002f * guide.r + 0.5f + 0.35f * radius * on.wide;
            int2 at = pixel;
            float w = 0.0f;
            [loop] for (uint look = 0u; look < (both[signal].young ? kLooksYoung : kLooks) && w <= 0.0f; ++look) {
                const int2 to = (look < 2u ? by : by / 3) * ((look & 1u) != 0u ? -1 : 1);
                at = denoise_within(pixel, to, size);
                [branch] if (any(at != pixel)) {
                    const float4 theirs = g_guide.Load(int3(at, 0));
                    w = denoise_same_item(guide, theirs) ? alike(signal, both[signal].young, on, at, theirs, room, 0.0f) : 0.0f;
                }
            }
            [branch] if (w > 0.0f) {
                const float3 light = denoise_light(g_slow.Load(int3(at, 0))[signal]);
                tap_add(both[signal], light, w * (1.0f - 0.6f * float(k) / float(count)) * agrees(signal, both[signal], at, light));  // the outer taps for less
            }
        }
    }
    [unroll] for (uint whole = 0u; whole < 2u; ++whole) {
        [branch] if (both[whole].young) {
            stand_in(whole, both[whole], on, middle);
        }
        tap_add(both[whole], both[whole].light, both[whole].own);
    }
    float3 lit = both[0].sum / max(both[0].weight, 1e-6f), mirrored = both[1].sum / max(both[1].weight, 1e-6f);
#ifndef NEBULA_RT_BLUR_LAST
    const float2 centre = float2(pixel) + 0.5f;
    lit = steadied(g_diffuse_before, rt_on_pixels(centre + g_motion.Load(here).xy), told_stood(told), both[0], lit);
    mirrored = steadied(g_specular_before, rt_on_pixels(centre + g_move.Load(here)), told_seen(told), both[1], mirrored);
#endif
    const float3 tosses = denoise_tosses(id, g_more.y);
    g_diffuse_out[id] = denoise_tossed(lit, tosses);
    g_specular_out[id] = denoise_tossed(mirrored, frac(tosses + 0.5f));
    g_seen[id] = denoise_seen_light(lit, g_diffuse_fast.Load(here), g_ages.Load(here), tosses);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_diffuse_out.GetDimensions(width, height);
    const bool live = surface_group(group.xy);
    [branch] if (live) {
        tile_read(group.xy, flat, int2(width, height), g_guide, g_slow);
    }
    GroupMemoryBarrierWithGroupSync();
    [branch] if (live && id.x < width && id.y < height) {
        const int middle = tile_at(int2(local.xy));
        if (g_traits.Load(int3(id.xy, 0)) != kTraitsNone) {
            blur_pixel(id.xy, middle, int2(width, height));
        } else {
            g_diffuse_out[id.xy] = kNoLight;
            g_specular_out[id.xy] = kNoLight;
            g_seen[id.xy] = kNoLight;
        }
    }
}
