// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the three passes of the unified denoiser share (rt_denoise_preblur, _temporal, _blur.hlsl). They filter two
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
// A tap `by` pixels from the pixel, on the picture (rt_within).
int2 denoise_within(int2 pixel, int2 by, int2 size) {
    return int2(rt_within(pixel.x, by.x, size.x), rt_within(pixel.y, by.y, size.y));
}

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

// What a memory's three channels are rounded by at a pixel in a frame (rt_words.hlsli), each from 0 up to 1.
float3 denoise_tosses(uint2 pixel, uint frame) {
    const float toss = denoise_turn(pixel, frame) / 6.2831853f;
    return frac(float3(toss, toss + 0.3333f, toss + 0.6667f));
}

// The wide discs' turn: one a frame for the whole picture. A turn of its own at every pixel sent each to other memory than the one beside it,
// and the blur took four times as long.
float denoise_turn_wide(uint frame) {
    return 6.2831853f * frac(0.61803399f * float(frame & 1023u));
}

// The light the next frame's rays take where they meet what a pixel shows (RtRes::LightSeen; rt_shade.hlsli rt_screen_cache_before): the light as the denoiser
// shows it (`shown`, a mean of up to half a second) held to its short memory of a twelfth (`fast`) by how far that light strays from frame to frame (`ages`,
// perceived; rt_denoise_temporal.hlsl). A light that has changed stands in the short one long before the shown one has it, and read back by the rays of the next
// frame the old light went round for longer still. The two agree within what the light strays by wherever nothing changes, and there the shown one stays as it is,
// without the short one's grain. (ReBLUR's history clamp, once a pixel here and not by every ray that meets it.) kNoLight where the pixel has no memory.
uint denoise_seen_light(float3 shown, uint fast, uint ages, float3 toss) {
    const float3 lately = denoise_light(fast);
    const float room = rt_unperceived(age_spread(ages, 0u), rt_ycocg_luma(lately));
    return fast == kNoLight ? kNoLight : denoise_tossed(clamp(shown, lately - room, lately + room), toss);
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

// The raw signals as a composite reads them where another denoiser follows (rt_apply.hlsl): a pixel's own ray as it is, and
// nothing else is asked. A pixel the checkerboard left out (a under 0) takes one ray whole of the twelve pixels within two of it that have one, drawn anew at
// every pixel and frame by a filter a pixel wide (Pharr, Wronski, Salvi, Fajardo, "Filtering After Shading With Stochastic Texture Filtering", 2024): grain, which
// that denoiser is made for. The mean of the four beside it made a cross of every bright ray, which it kept for a thing of the scene; and the ray of one side for
// the whole picture moved half of its pixels by one the same way, which it followed: a comb in polished metal, and an image half a pixel off after a turn.
// Only its own surface's count, by item, facing and plane: by the item alone a body's round back, its strap and the arm before it were one; and where none is
// its own, the likest of its item.
// False: no pixel about it has a ray. a: how far off what brings the light stands. `lobes`: a 0 there is a face whose lobe no ray was cast
// for (R), and is no light to take; else it is a light of none. `sparks`: a ray over twice white and alone among the 5 x 5 about it on its surface is held
// to them (rt_lone_left), which only a pixel with such a ray asks for; false on a mirror, whose small bright things are what it shows.
bool denoise_raw(Texture2D<float4> raw, Texture2D<float4> guides, int2 pixel, float4 guide, int2 size, bool lobes, bool sparks, out float4 light) {
    int2 from = pixel;
    light = raw.Load(int3(pixel, 0));
    bool found = light.a >= 0.0f;
    [branch] if (!found) {
        const float3 normal = rt_unpack_normal(guide.a), place = denoise_place(pixel, guide.r);
        const float room = 0.003f * guide.r + 1.0f;
        uint seed = rt_hash(uint(pixel.x) + uint(pixel.y) * 8192u + g_more.y * 9781u);
        float shares = 0.0f, likest = -1.0e9f;
        [loop] for (int k = 0; k < 25; ++k) {
            const int2 by = int2(k % 5 - 2, k / 5 - 2), at = pixel + by;
            if (((by.x + by.y) & 1) == 0 || any(at < 0) || any(at >= size)) {
                continue;
            }
            const float4 theirs = guides.Load(int3(at, 0)), there = raw.Load(int3(at, 0));
            if (!denoise_same_item(guide, theirs) || there.a < 0.0f || (lobes && there.a == 0.0f)) {
                continue;
            }
            const float facing = dot(rt_unpack_normal(theirs.a), normal), off = abs(dot(denoise_place(at, theirs.r) - place, normal)) / room;
            const float share = facing >= kRtSameFacing && off < 1.0f ? exp(-0.5f * float(dot(by, by))) : 0.0f;
            shares += share;
            seed = rt_hash(seed);
            const bool takes = share > 0.0f ? float(seed >> 8u) * shares < share * 16777216.0f : shares == 0.0f && facing - off > likest;
            likest = max(likest, facing - off);
            if (takes) {
                light = there;
                from = at;
                found = true;
            }
        }
    }
    const float bright = rt_ycocg_luma(max(light.rgb, 0.0f));
    [branch] if (found && sparks && bright > kRtLoneWhite) {
        const float3 normal = rt_unpack_normal(guide.a);
        float others = 0.0f, first = 0.0f, square = 0.0f, count = 0.0f;
        [loop] for (int k = 0; k < 25; ++k) {
            const int2 at = pixel + int2(k % 5 - 2, k / 5 - 2);
            if (all(at == from) || any(at < 0) || any(at >= size)) {
                continue;
            }
            const float4 theirs = guides.Load(int3(at, 0)), there = raw.Load(int3(at, 0));
            if (denoise_same_item(guide, theirs) && dot(rt_unpack_normal(theirs.a), normal) >= kRtSameFacing && there.a >= 0.0f) {
                const float luma = rt_ycocg_luma(max(there.rgb, 0.0f)), seen = rt_perceived(luma);
                others += luma;
                first += seen;
                square += seen * seen;
                count += 1.0f;
            }
        }
        light.rgb *= rt_lone_left(bright, others / max(count, 1.0f), first, square, count) / bright;
    }
    return found;
}

#endif  // NEBULA_RT_DENOISE_COMMON_HLSLI
