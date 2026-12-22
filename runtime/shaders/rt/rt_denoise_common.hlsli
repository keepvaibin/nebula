// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the five passes of the unified denoiser share (rt_denoise_preblur, _temporal, _history_fix, _blur, _postblur.hlsl). They filter two
// signals of light alone, the surface's colours divided out:
//   diffuse   the lamps' light D and the sky and bounce light I in one (rt_lights.hlsl, rt_indirect.hlsl);
//   specular  what the lobe sees, R, and the lamps' highlights over what the surface mirrors (rt_reflect.hlsl, rt_lights.hlsl).
// Each with how far off what brings it stands, weighed by how much of the light it is, which sets how wide it may be blurred. The sun's
// shadow keeps its own filter: its penumbra is known (rt_sun_time.hlsl).
#ifndef NEBULA_RT_DENOISE_COMMON_HLSLI
#define NEBULA_RT_DENOISE_COMMON_HLSLI

#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_same_surface.hlsli"
#include "rt_history.hlsli"

static const float kGoldenTurn = 2.39996323f;

// A tap of a disc of `count` taps, turned by `turn`: its place within the unit disc, evenly dense (Vogel).
float2 denoise_tap(uint k, uint count, float turn) {
    const float angle = float(k) * kGoldenTurn + turn;
    return sqrt((float(k) + 0.5f) / float(count)) * float2(cos(angle), sin(angle));
}
// A turn a pixel and a frame (interleaved gradient noise, its phase moved each frame): even over any few pixels side by side.
float denoise_turn(uint2 pixel, uint frame) {
    const float2 p = float2(pixel) + 5.588238f * float(frame & 63u);
    return 6.2831853f * frac(52.9829189f * frac(dot(p, float2(0.06711056f, 0.00583715f))));
}

// The wide discs' turn: one a frame, and a quarter more for each of a square of four pixels. A turn of its own at every pixel sent each to
// other memory than the one beside it, and the blur took two and a half times as long.
float denoise_turn_wide(uint2 pixel, uint frame) {
    return 6.2831853f * (frac(0.61803399f * float(frame & 1023u)) + 0.25f * float((pixel.x & 1u) + (pixel.y & 1u) * 2u));
}

bool denoise_same_item(float4 a, float4 b) {
    return b.a != 0.0f && a.g == b.g && a.b == b.b;
}
float3 denoise_place(int2 pixel, float away) {
    return rt_eye_ray(g_ray, float2(pixel) + 0.5f) * away;
}
// How much a point `there` counts on the plane through `on` facing `normal`: none past `room`.
float denoise_plane(float3 there, float3 on, float3 normal, float room) {
    return saturate(1.0f - abs(dot(there - on, normal)) / room);
}
// The pixel a point of the eye's space is seen at.
float2 denoise_seen(float3 at) {
    return float2((at.x / max(-at.z, 1e-3f) - g_ray.y) / g_ray.x, (at.y / max(-at.z, 1e-3f) - g_ray.w) / g_ray.z);
}
void denoise_sides(float3 n, out float3 side, out float3 up) {
    side = normalize(abs(n.y) < 0.9f ? cross(n, float3(0.0f, 1.0f, 0.0f)) : cross(n, float3(1.0f, 0.0f, 0.0f)));
    up = cross(n, side);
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

// A raw signal at a pixel as the composite reads it where another denoiser follows (rt_apply.hlsl, rt_reflect_out.hlsl): a pixel the
// checkerboard left out (a under 0) by the four beside it on its surface, each of which has a ray. False: none of them has.
bool denoise_filled(Texture2D<float4> raw, Texture2D<float4> guides, int2 pixel, float4 guide, out float4 light) {
    light = raw.Load(int3(pixel, 0));
    bool there_is = light.a >= 0.0f;
    [branch] if (!there_is) {
        uint width, height;
        raw.GetDimensions(width, height);
        float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
        float n = 0.0f;
        [unroll] for (int k = 0; k < 4; ++k) {
            const int2 at = pixel + (k == 0 ? int2(-1, 0) : k == 1 ? int2(1, 0) : k == 2 ? int2(0, -1) : int2(0, 1));
            if (all(at >= 0) && all(at < int2(width, height)) && denoise_same_item(guide, guides.Load(int3(at, 0)))) {
                const float4 there = raw.Load(int3(at, 0));
                if (there.a >= 0.0f) {
                    sum += there;
                    n += 1.0f;
                }
            }
        }
        there_is = n > 0.0f;
        light = there_is ? sum / n : float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    return there_is;
}

#endif  // NEBULA_RT_DENOISE_COMMON_HLSLI
