// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the six passes of the unified denoiser share (rt_denoise_preblur, _gradient, _confidence, _temporal, _blur, _postblur.hlsl). They filter two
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
#include "rt_denoise_packed.hlsli"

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

// The wide discs' turn: one a frame for the whole picture. A turn of its own at every pixel sent each to other memory than the one beside it,
// and the blur took four times as long.
float denoise_turn_wide(uint frame) {
    return 6.2831853f * frac(0.61803399f * float(frame & 1023u));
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

// How a wide disc is laid where the surface bends: `side` the way it turns least, `up` across, the way its normal goes. Returns how fast it turns
// that way (radians a unit of length; 0: flat, and the two are as they were). A round disc of eight taps all but never meets a bevel three pixels
// wide: each of its pixels kept its own ray's grain, however old its history.
float denoise_lay(Texture2D<float4> guides, int2 pixel, float4 guide, int2 size, float3 normal, float wide, inout float3 side, inout float3 up) {
    float3 most = float3(0.0f, 0.0f, 0.0f), way_there = most;
    [unroll] for (int way = 0; way < 2; ++way) {
        const int2 by = way == 0 ? int2(2, 0) : int2(0, 2);
        int2 a = max(pixel - by, int2(0, 0)), b = min(pixel + by, size - 1);
        float4 at_a = guides.Load(int3(a, 0)), at_b = guides.Load(int3(b, 0));
        if (!denoise_same_item(guide, at_a)) {
            a = pixel;
            at_a = guide;
        }
        if (!denoise_same_item(guide, at_b)) {
            b = pixel;
            at_b = guide;
        }
        const float3 turned = rt_unpack_normal(at_b.a) - rt_unpack_normal(at_a.a);
        if (dot(turned, turned) > dot(most, most)) {
            most = turned;
            way_there = denoise_place(b, at_b.r) - denoise_place(a, at_a.r);
        }
    }
    const float3 across = most - normal * dot(normal, most);
    const float turn = length(across);
    const bool bent = turn > 0.02f;
    if (bent) {
        up = across / turn;
        side = cross(normal, up);
    }
    return bent ? turn / max(abs(dot(way_there, up)), wide) : 0.0f;
}

// A signal's taps, summed as they come, each whole: a tap held to what the others bring is light lost, for the ray that finds a
// small bright thing is as much too bright as it is seldom.
static const float kFar = 60000.0f;
struct Sum {
    float3 light;
    float weight, near;  // `near` by nearness: how far off what brings the light stands
};
void sum_add(inout Sum t, float3 light, float hit, float w) {
    t.light += light * w;
    t.weight += w;
    t.near += w / max(hit, 1.0f);
}
// The taps' mean; a how far off. a -1: no ray.
float4 sum_mean(Sum t) {
    return t.weight > 0.0f ? float4(t.light / t.weight, min(t.weight / max(t.near, 1e-6f), kFar)) : float4(0.0f, 0.0f, 0.0f, -1.0f);
}

// The raw signals as a composite reads them where another denoiser follows (rt_apply.hlsl, rt_reflect_out.hlsl), made ready as the built-in
// one's first pass makes its own (rt_denoise_preblur.hlsl): a pixel's own ray as it is, and a pixel the checkerboard left out (a under 0)
// takes the four beside it on its surface, each of which has a ray. By the item alone a body's round back, its strap and the arm before it
// were one surface, and the fill crossed them.
struct RawAbout {
    float w[9];   // how much each of the 3 x 3 counts, row by row; the middle's is 1
    int nearest;  // the likest of the four beside the pixel on its item, whatever it faces; 4: none is
};
RawAbout denoise_raw_about(Texture2D<float4> guides, int2 pixel, float4 guide, int2 size) {
    RawAbout r;
    r.nearest = 4;
    float likest = -1.0e9f;
    const float3 normal = rt_unpack_normal(guide.a), place = denoise_place(pixel, guide.r);
    const float room = 0.003f * guide.r + 1.0f;
    [unroll] for (int k = 0; k < 9; ++k) {
        const int2 at = pixel + int2(k % 3 - 1, k / 3 - 1);
        r.w[k] = k == 4 ? 1.0f : 0.0f;
        if (k == 4 || any(at < 0) || any(at >= size)) {
            continue;
        }
        const float4 theirs = guides.Load(int3(at, 0));
        if (!denoise_same_item(guide, theirs)) {
            continue;
        }
        const float facing = dot(rt_unpack_normal(theirs.a), normal), off = abs(dot(denoise_place(at, theirs.r) - place, normal)) / room;
        r.w[k] = facing >= kRtSameFacing ? saturate(1.0f - off) : 0.0f;
        const float like = facing - off;
        if ((k & 1) != 0 && like > likest) {
            likest = like;
            r.nearest = k;
        }
    }
    return r;
}
// The pixel alone, the four beside it only where it has no ray of its own.
RawAbout denoise_raw_alone(RawAbout about) {
    RawAbout r = about;
    [unroll] for (int k = 0; k < 9; ++k) {
        r.w[k] = k == 4 ? 1.0f : 0.0f;
    }
    return r;
}
// False: no pixel about it has a ray. a: how far off what brings the light stands. `lobes`: a 0 there is a face whose lobe no ray was cast
// for (R), and only its like count beside it; else it is a light of none, which counts as the others do.
bool denoise_raw(Texture2D<float4> raw, RawAbout about, int2 pixel, bool lobes, out float4 light) {
    light = raw.Load(int3(pixel, 0));
    const bool own = light.a >= 0.0f, traced = light.a != 0.0f;
    Sum all = (Sum)0;
    float4 likest = float4(0.0f, 0.0f, 0.0f, -1.0f);
    [unroll] for (int k = 0; k < 9; ++k) {
        if (k != 4 && (about.w[k] > 0.0f || k == about.nearest)) {
            const float4 there = raw.Load(int3(pixel + int2(k % 3 - 1, k / 3 - 1), 0));
            if (there.a >= 0.0f && (!lobes || (there.a != 0.0f) == traced)) {
                if (about.w[k] > 0.0f) {
                    sum_add(all, there.rgb, there.a, about.w[k]);
                }
                likest = k == about.nearest ? there : likest;
            }
        }
    }
    bool found = own;
    if (!own && all.weight > 0.0f) {
        light = sum_mean(all);
        found = true;
    } else if (!own) {
        light = likest;
        found = likest.a >= 0.0f;
    }
    return found;
}

#endif  // NEBULA_RT_DENOISE_COMMON_HLSLI
