// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the passes that make signals and guides for a denoiser share (rt_raw_hold.hlsl, rt_nrd_pack.hlsl, rt_rr_guides.hlsl, rt_reflect.hlsl): how a surface bends for the picture it
// mirrors, and which ray stands for a pixel the checkerboard left out. A signal is light alone, the surface's colours divided out:
//   diffuse   the lamps' light D and the sky and bounce light I (rt_lights.hlsl, rt_indirect.hlsl);
//   specular  what the lobe sees, R, and the lamps' highlights over what the surface mirrors (rt_reflect.hlsl, rt_lights.hlsl).
#ifndef NEBULA_RT_DENOISE_COMMON_HLSLI
#define NEBULA_RT_DENOISE_COMMON_HLSLI

#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_same_surface.hlsli"
#include "rt_history.hlsli"
#include "rt_light_words.hlsli"

bool denoise_same_item(float4 a, float4 b) {
    return b.a != 0.0f && a.g == b.g && a.b == b.b;
}
float3 denoise_place(int2 pixel, float away) {
    return rt_eye_ray(g_ray, float2(pixel) + 0.5f) * away;
}

// How much the pixel's surface bulges for its mirror image (rt_bulge_of), from its neighbours two pixels off.
float denoise_bulge(Texture2D<float4> guides, Texture2D<float4> normals, int2 pixel, float4 guide, int2 size) {
    float ways[2] = {0.0f, 0.0f};
    [unroll] for (int way = 0; way < 2; ++way) {
        const int2 by = way == 0 ? int2(2, 0) : int2(0, 2);
        const int2 a = max(pixel - by, int2(0, 0)), b = min(pixel + by, size - 1);
        const float4 at_a = guides.Load(int3(a, 0)), at_b = guides.Load(int3(b, 0));
        if (rt_same_surface_now(guide, at_a) && rt_same_surface_now(guide, at_b)) {
            ways[way] = rt_bulge(denoise_place(b, at_b.r) - denoise_place(a, at_a.r),
                                 rt_unoct(normals.Load(int3(b, 0)).rg) - rt_unoct(normals.Load(int3(a, 0)).rg));
        }
    }
    return rt_bulge_of(ways[0], ways[1]);
}

// How the pixel's surface turns over a pixel across and one down (its normal's change), from its neighbours two pixels off; none under what the stored
// normals can say (kRtTurnLeast), and none beside an edge.
void denoise_bends(Texture2D<float4> guides, Texture2D<float4> normals, int2 pixel, float4 guide, int2 size, out float3 across, out float3 down) {
    float3 ways[2] = {float3(0.0f, 0.0f, 0.0f), float3(0.0f, 0.0f, 0.0f)};
    [unroll] for (int way = 0; way < 2; ++way) {
        const int2 by = way == 0 ? int2(2, 0) : int2(0, 2);
        const int2 a = max(pixel - by, int2(0, 0)), b = min(pixel + by, size - 1);
        if (rt_same_surface_now(guide, guides.Load(int3(a, 0))) && rt_same_surface_now(guide, guides.Load(int3(b, 0)))) {
            const float3 turn = rt_unoct(normals.Load(int3(b, 0)).rg) - rt_unoct(normals.Load(int3(a, 0)).rg);
            ways[way] = dot(turn, turn) > kRtTurnLeast * kRtTurnLeast ? turn / float(max(b.x - a.x, b.y - a.y)) : ways[way];
        }
    }
    across = ways[0];
    down = ways[1];
}

// What the surface's bend adds to a flat mirror's motion (rt_image_steps): the steps to where it showed the same thing, less those a flat one would ask;
// 0 on a flat. `facing` the pixel's normal, the rest in the frame before's eye space: `faced` that normal, `on_before` its point, `seen_before` what it
// shows; `blurs` what its lobe hides (rt_lobe_tells).
float2 denoise_bent(Texture2D<float4> guides, Texture2D<float4> normals, int2 pixel, float4 guide, int2 size, float3 facing, float3 faced, float3 on_before, float3 seen_before,
                    float blurs) {
    float3 turn_across, turn_down;
    denoise_bends(guides, normals, pixel, guide, size, turn_across, turn_down);
    float2 steps = float2(0.0f, 0.0f);
    [branch] if (dot(turn_across, turn_across) + dot(turn_down, turn_down) > 0.0f) {
        const float3 ray = rt_eye_ray(g_ray, float2(pixel) + 0.5f);
        const float square = dot(ray, facing), slope = abs(square) > 1e-3f ? 1.0f / square : 0.0f;
        const float3 across = (float3(g_ray.x, 0.0f, 0.0f) - ray * (g_ray.x * facing.x * slope)) * guide.r, down = (float3(0.0f, g_ray.z, 0.0f) - ray * (g_ray.z * facing.y * slope)) * guide.r;
        const float3x3 turned = float3x3(g_before[0].xyz, g_before[1].xyz, g_before[2].xyz);
        const float3 along = mul(turned, across), under = mul(turned, down), none = float3(0.0f, 0.0f, 0.0f);
        const float2 flat = rt_image_steps(on_before, faced, along, under, none, none, seen_before, float2(0.0f, 0.0f), 0.0f);
        steps = rt_image_steps(on_before, faced, along, under, mul(turned, turn_across), mul(turned, turn_down), seen_before, flat, blurs) - flat;
    }
    return steps;
}

// How far the surface turns within the pixel, radians: along the way it turns most, by the side it turns least on (a flat face's last pixel
// before its edge is flat). By the guide alone: with the bulge in one, held through a pass's taps, the pass took a tenth of a millisecond more.
float denoise_turns(Texture2D<float4> guides, int2 pixel, float4 guide, int2 size) {
    const float3 normal = rt_unpack_normal(guide.a);
    float most = 0.0f;
    [unroll] for (int way = 0; way < 2; ++way) {
        const int2 by = way == 0 ? int2(2, 0) : int2(0, 2);
        const float4 at_a = guides.Load(int3(max(pixel - by, int2(0, 0)), 0)), at_b = guides.Load(int3(min(pixel + by, size - 1), 0));
        const float3 a = rt_unpack_normal(at_a.a) - normal, b = rt_unpack_normal(at_b.a) - normal;
        most = max(most, denoise_same_item(guide, at_a) && denoise_same_item(guide, at_b) ? min(dot(a, a), dot(b, b)) : 0.0f);
    }
    return 0.5f * sqrt(most);
}

// The raw signals as a composite reads them where another denoiser follows (rt_apply.hlsl): a pixel's own ray as it is, its lone bright ones held already where
// they were cast (rt_raw_hold.hlsl). A pixel the checkerboard left out takes one ray whole of the twelve pixels within two of it that the board traced, drawn anew at
// every pixel and frame by a filter a pixel wide (Pharr, Wronski, Salvi, Fajardo, "Filtering After Shading With Stochastic Texture Filtering", 2024): grain, which
// that denoiser is made for. The mean of the four beside it made a cross of every bright ray, which it kept for a thing of the scene; and the ray of one side for
// the whole picture moved half of its pixels by one the same way, which it followed: a comb in polished metal, and an image half a pixel off after a turn.
// Only its own surface's count, by item, facing and plane: by the item alone a body's round back, its strap and the arm before it were one; and where none is
// its own, the likest of its item.
// The twelve are every other of the 5 x 5 (k 1, 3 .. 23): `have` a bit each, those with a ray. False: none of them has one that may be taken.
int2 denoise_beside(int k) {
    return int2(k % 5 - 2, k / 5 - 2);
}
bool denoise_raw_from(uint have, Texture2D<float4> guides, int2 pixel, float4 guide, out int2 from) {
    const float3 normal = rt_unpack_normal(guide.a), place = denoise_place(pixel, guide.r);
    const float room = 0.003f * guide.r + 1.0f;
    uint seed = rt_hash(uint(pixel.x) + uint(pixel.y) * 8192u + g_more.y * 9781u);
    float shares = 0.0f, likest = -1.0e9f;
    bool found = false;
    from = pixel;
    [loop] for (int k = 1; k < 25; k += 2) {
        if ((have >> uint(k) & 1u) == 0u) {
            continue;
        }
        const int2 by = denoise_beside(k), at = pixel + by;
        const float4 theirs = guides.Load(int3(at, 0));
        if (!denoise_same_item(guide, theirs)) {
            continue;
        }
        const float facing = dot(rt_unpack_normal(theirs.a), normal), off = abs(dot(denoise_place(at, theirs.r) - place, normal)) / room;
        const float share = facing >= kRtSameFacing && off < 1.0f ? exp(-0.5f * float(dot(by, by))) : 0.0f;
        shares += share;
        seed = rt_hash(seed);
        const bool takes = share > 0.0f ? float(seed >> 8u) * shares < share * 16777216.0f : shares == 0.0f && facing - off > likest;
        likest = max(likest, facing - off);
        from = takes ? at : from;
        found = found || takes;
    }
    return found;
}
// A held signal's word at a pixel: a light, or kNoLight or kNoLobe where it has none.
uint denoise_raw(Texture2D<uint> held, Texture2D<float4> guides, int2 pixel, float4 guide, int2 size) {
    uint word = held.Load(int3(pixel, 0));
    [branch] if (word == kNoLight) {
        uint have = 0u;
        [loop] for (int k = 1; k < 25; k += 2) {
            const int2 at = pixel + denoise_beside(k);
            const uint theirs = all(at >= 0) && all(at < size) ? held.Load(int3(at, 0)) : kNoLight;
            have |= theirs < kNoLobe ? 1u << uint(k) : 0u;
        }
        int2 from;
        [branch] if (denoise_raw_from(have, guides, pixel, guide, from)) {
            word = held.Load(int3(from, 0));
        }
    }
    return word;
}

#endif  // NEBULA_RT_DENOISE_COMMON_HLSLI
