// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The short denoiser's first pass of two (rt_walk.h rt_short_denoiser: Low), the unified denoiser's first and second in one: this frame's rays made two signals, and
// each of the two averaged over time. rt_denoise_blur_last.hlsl follows.
//   The raw samples are read once for the group, its pixels and two around, and each pixel's two signals are made of the nine about it that show its surface: by
//   item, plane, facing and, for the specular, as far as its lobe's roughness reaches; a pixel that the checkerboards left out takes those of them that were cast.
//   Every ray counts whole, as in the long form's first pass; what a lone one far over the others may do is the memory's to say (rt_followed).
//   All that is made of the rays is rt_denoise_rays.hlsli's, all that is kept over time rt_denoise_time.hlsli's, both the long form's own code.
// The two signals and the specular image's move stay in the group: no image holds them. 5.9 KB a group.
// Pass constants: g_pass.w bit 0 the lamps ran, bit 1 the bounce light, bit 2 the reflections, bit 3 the frame before's memories are there; g_pass.y:
// rt_surface_groups.hlsli.
#define NEBULA_RT_DENOISE_SHORT 1
#include "rt_denoise_common.hlsli"
#include "rt_denoise_tile.hlsli"
#include "rt_lobe.hlsli"
#include "rt_rr_motion.hlsli"  // rr_mirror_share
#include "rt_surface_groups.hlsli"

Texture2D<float4> g_lamps : register(t9);        // rgb D, a how wide its shadows are (-1: no ray)
Texture2D<float4> g_bounce : register(t10);      // rgb I, a the sample's way (-1: no ray)
Texture2D<float4> g_mirror : register(t11);      // rgb R, a the ray's length (0: not traced; -1: no ray this frame)
Texture2D<float4> g_shine : register(t12);       // rgb the lamps' highlights over what the surface mirrors, a the lamp's distance
Texture2D<float4> g_guide : register(t13);
Texture2D<float4> g_material : register(t14);
Texture2D<float4> g_normals : register(t15);
Texture2D<float4> g_hit_info : register(t16);    // rt_reflect.hlsl ReflectHitInfo
Texture2D<float4> g_motion : register(t17);
Texture2D<float4> g_guide_before : register(t18);
Texture2D<uint> g_traits_before : register(t19);  // how far off the specular's image stood
Texture2D<float4> g_normals_before : register(t20);
Texture2D<uint2> g_slow_before : register(t37);
Texture2D<uint> g_diffuse_fast_before : register(t38);
Texture2D<uint> g_specular_fast_before : register(t39);
Texture2D<uint> g_diffuse_shown_before : register(t40);  // what the frame before showed of the two (rt_denoise_blur.hlsl)
Texture2D<uint> g_specular_shown_before : register(t41);
Texture2D<uint> g_ages_before : register(t42);           // denoise_age
RT_FORMAT(rg32ui) RWTexture2D<uint2> g_slow : register(u0);
RT_FORMAT(r32ui) RWTexture2D<uint> g_diffuse_fast : register(u1);
RT_FORMAT(r32ui) RWTexture2D<uint> g_specular_fast : register(u2);
RT_FORMAT(r32ui) RWTexture2D<uint> g_ages : register(u3);
RT_FORMAT(r32ui) RWTexture2D<uint> g_told : register(u4);    // denoise_told
RT_FORMAT(r32ui) RWTexture2D<uint> g_traits : register(u5);  // denoise_traits

// Each pixel's four raw signals, a word each: the lamps' light, the bounce's, what the lobe sees, the lamps' highlights; kNoLight no ray this frame, kNoLobe no
// lobe that is traced. When the two signals are made of them: the frame before's averages (rt_denoise_time.hlsli).
groupshared uint4 s_averages[kTileSide * kTileSide];
// How far off what brings each of the four stands, a byte each (rt_far_code). Then, of the group's 64 pixels, how far the specular's image moved (halves).
groupshared uint s_aside[kTileSide * kTileSide];
// A pixel round the group: its image's move is that of the group's pixel beside it.
float2 image_move_round(int2 pixel, int2 at) {
    const int2 beside = clamp(at, 0, kTileGroup - 1);
    const uint move = s_aside[beside.y * kTileGroup + beside.x];
    return f16tof32(uint2(move, move >> 16u));
}
#include "rt_denoise_rays.hlsli"
#include "rt_denoise_time.hlsli"

static const float kStandIn = 1e-4f;  // the weight of a pixel that faces another way: next to nothing beside one that does not

uint ray_word(float4 ray) {
    return ray.a < 0.0f ? kNoLight : denoise_packed(max(ray.rgb, 0.0f));
}
float4 ray_of(uint word, uint away) {
    return float4(denoise_light(word), word == kNoLight ? -1.0f : word == kNoLobe ? 0.0f : rt_far_of(away & 255u));
}
// A signal whose rays did not run this frame: no lamp's light, the open sky's mean for the bounce, no lobe.
float4 lamps_at(int3 at) {
    return (g_pass.w & 1u) != 0u ? g_lamps.Load(at) : float4(0.0f, 0.0f, 0.0f, 0.0f);
}
float4 bounce_at(int3 at) {
    return (g_pass.w & 2u) != 0u ? g_bounce.Load(at) : float4(max(g_sky_light.rgb, 0.0f), kFar);
}
float4 mirror_at(int3 at) {
    return (g_pass.w & 4u) != 0u ? g_mirror.Load(at) : float4(0.0f, 0.0f, 0.0f, 0.0f);
}
float4 shine_at(int3 at) {
    const float4 shine = (g_pass.w & 1u) != 0u ? g_shine.Load(at) : float4(0.0f, 0.0f, 0.0f, -1.0f);
    return float4(shine.rgb, shine.a == 0.0f ? kFar : shine.a);
}
void rays_read(uint2 group, uint flat, int2 size) {
    [loop] for (int e = int(flat); e < kTileSide * kTileSide; e += kTileGroup * kTileGroup) {
        const int3 at = int3(int2(group) * kTileGroup - 2 + int2(e % kTileSide, e / kTileSide), 0);
        const bool there = all(at.xy >= 0) && all(at.xy < size);
        const float4 guide = there ? g_guide.Load(at) : float4(0.0f, 0.0f, 0.0f, 0.0f);
        uint4 rays = uint4(kNoLight, kNoLight, kNoLight, kNoLight);
        uint away = 0u;
        const bool takes = guide.a != 0.0f && !rt_takes_none(g_material.Load(at).b);
        [branch] if (takes) {
            const float4 lamp = lamps_at(at), bounce = bounce_at(at), mirror = mirror_at(at), shine = shine_at(at);
            rays = uint4(ray_word(lamp), ray_word(bounce), mirror.a == 0.0f ? kNoLobe : ray_word(mirror), ray_word(shine));
            away = rt_far_code(lamp.a) | rt_far_code(bounce.a) << 8u | rt_far_code(mirror.a) << 16u | rt_far_code(shine.a) << 24u;
        }
        s_slot[e] = rt_halves(guide.g, guide.b);
        s_facing[e] = takes ? rt_halves(guide.a, guide.r) : 0u;
        s_averages[e] = rays;
        s_aside[e] = away;
    }
}

// What is made of the rays about a pixel of a surface, `middle` its place in the tile. `own`: a pixel of the group, else one round it, whose light alone is asked.
First rays_about(int2 pixel, int middle, int2 size, bool own) {
    const int3 here = int3(pixel, 0);
    const float4 guide = g_guide.Load(here);
    const bool lamps = (g_pass.w & 1u) != 0u, mirrors = (g_pass.w & 4u) != 0u;
    const float smooth_as = rt_lobe_rough(pixel, g_material.Load(here).r);
    const float rough = rt_curved_rough(smooth_as, denoise_turns(g_guide, pixel, guide, size));  // what the filters go by
    const float3 normal = rt_unpack_normal(guide.a), place = denoise_place(pixel, guide.r);
    const float room = 0.003f * guide.r + 1.0f;
    const uint4 word = s_averages[middle];
    const uint far = s_aside[middle];
    // (Its own as the images have them: a mirror's image is looked for by its one ray's length.)
    const float4 own_d = own ? lamps_at(here) : ray_of(word.x, far), own_i = own ? bounce_at(here) : ray_of(word.y, far >> 8u);
    const float4 own_r = own ? mirror_at(here) : ray_of(word.z, far >> 16u), own_s = own ? shine_at(here) : ray_of(word.w, far >> 24u);
    const bool traced = own_r.a != 0.0f;  // its lobe is a traced one
    const bool fill_specular = own_r.a < 0.0f || (!traced && own_i.a < 0.0f);
    const float reach = rt_first_reach(rough, guide.r, max(own_r.a, 0.0f), abs(g_ray.x));
    Rays g = (Rays)0;
    bool alone = true;  // none of the eight faces as the pixel does
    [loop] for (int k = 0; k < 9; ++k) {
        const int2 by = int2(k % 3 - 1, k / 3 - 1);
        const int at = middle + by.y * kTileSide + by.x;
        const uint theirs = s_facing[at];
        if (k == 4 || theirs == 0u || s_slot[at] != s_slot[middle]) {
            continue;
        }
        const float facing = ((theirs ^ s_facing[middle]) & 0xFFFFu) == 0u ? 1.0f : dot(rt_unpack_normal(f16tof32(theirs & 0xFFFFu)), normal);
        const float plane = denoise_plane(denoise_place(pixel + by, f16tof32(theirs >> 16u)), place, normal, room);
        const float lobe = plane * (fill_specular ? rt_specular_facing(facing, max(rough, 0.1f)) : length(float2(by)) <= reach + 0.25f ? rt_specular_facing(facing, rough) : 0.0f);
        const float faces = facing >= kRtSameFacing ? plane : 0.0f, w = max(faces, kStandIn);
        alone = alone && faces <= 0.0f;
        const uint4 rays = s_averages[at];
        const uint away = s_aside[at];
        if (lamps && rays.x < kNoLobe) {
            sum_add(g.d, rt_light_of(rays.x), rt_far_of(away & 255u), w);
        }
        if (rays.y < kNoLobe) {
            sum_add(g.i, rt_light_of(rays.y), rt_far_of(away >> 8u & 255u), w);
        }
        if (lobe > 0.0f && traced && rays.z < kNoLobe) {
            sum_add(g.r, rt_light_of(rays.z), rt_far_of(away >> 16u & 255u), lobe);
            [branch] if (own) {
                rays_met(g, pixel + by, lobe);
            }
        } else if (lobe > 0.0f && !traced && rays.z == kNoLobe && rays.y < kNoLobe) {
            sum_add(g.r, rt_light_of(rays.y), rt_far_of(away >> 8u & 255u), lobe);
        }
        // The lamps' highlights (a pixel with no ray takes its item's, whatever they face, before none).
        const float shown = own_d.a < 0.0f ? max(lobe, kStandIn) : lobe;
        if (shown > 0.0f && rays.w < kNoLobe) {
            sum_add(g.s, rt_light_of(rays.w), rt_far_of(away >> 24u), shown);
        }
    }
    // The pixel's own: whole, or where it is alone (a finger, a blade of grass a pixel wide) one among its item's.
    const float share = alone ? kStandIn : 1.0f;
    if (own_d.a >= 0.0f) {
        sum_add(g.d, own_d.rgb, own_d.a, share);
    }
    if (own_i.a >= 0.0f) {
        sum_add(g.i, own_i.rgb, own_i.a, share);
    }
    if (own_r.a > 0.0f) {
        sum_add(g.r, own_r.rgb, own_r.a, 1.0f);
        [branch] if (own) {
            rays_met(g, pixel, 1.0f);
        }
    } else if (!traced && own_i.a >= 0.0f) {
        sum_add(g.r, own_i.rgb, own_i.a, 1.0f);
    }
    if (own_s.a >= 0.0f) {
        sum_add(g.s, own_s.rgb, own_s.a, 1.0f);
    }
    First first;
    first.light = uint2(kNoLight, kNoLight);
    first.traits = 0u;
    first.move = float2(0.0f, 0.0f);
    [branch] if (own) {
        first = rays_first(pixel, size, guide, normal, place, smooth_as, rough, traced, mirrors, lamps, g);
    } else {
        first.light = rays_light(g, lamps);
    }
    return first;
}
void light_put(int lit, uint2 light) {
    s_light[lit] = light;
    s_eye[lit] = eye_of(light);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_slow.GetDimensions(width, height);
    const int2 size = int2(width, height), pixel = int2(id.xy);
    const int2 round_ = ring_at(int(min(flat, uint(kRing - 1))));  // one of the pixels round the group, the first kRing threads' second
    const int middle = tile_at(int2(local.xy));
    const bool live = surface_group(group.xy), kept = (g_pass.w & 8u) != 0u && g_kept.z != 0u, rounds = live && int(flat) < kRing;
    [branch] if (live) {
        rays_read(group.xy, flat, size);
    }
    GroupMemoryBarrierWithGroupSync();
    const bool inside = live && all(pixel < size), shows = live && s_facing[middle] != 0u;
    First first;
    first.light = uint2(kNoLight, kNoLight);
    first.traits = kTraitsNone;
    first.move = float2(0.0f, 0.0f);
    [branch] if (shows) {
        first = rays_about(pixel, middle, size, true);
    }
    [branch] if (live) {
        light_put(lit_at(int2(local.xy)), first.light);
    }
    [branch] if (rounds) {
        uint2 light = uint2(kNoLight, kNoLight);
        [branch] if (s_facing[tile_at(round_)] != 0u) {
            light = rays_about(int2(group.xy) * kTileGroup + round_, tile_at(round_), size, false).light;
        }
        light_put(lit_at(round_), light);
    }
    GroupMemoryBarrierWithGroupSync();  // the rays are read: their place takes the averages
    const float4 guide = inside ? g_guide.Load(int3(pixel, 0)) : float4(0.0f, 0.0f, 0.0f, 0.0f);
    Before was = (Before)0;
    [branch] if (kept && shows) {
        was = before_of(pixel, guide, size, first.move);
    }
    [branch] if (live) {
        s_averages[middle] = averages_own(was);
        s_aside[flat] = rt_halves(first.move.x, first.move.y);
    }
    GroupMemoryBarrierWithGroupSync();
    [branch] if (rounds) {
        uint4 averages = uint4(kNoLight, kNoLight, kNoLight, kNoLight);
        [branch] if (kept) {
            averages = averages_round(int2(group.xy) * kTileGroup + round_, round_, size);
        }
        s_averages[tile_at(round_)] = averages;
    }
    GroupMemoryBarrierWithGroupSync();
    [branch] if (shows) {
        keep_pixel(pixel, guide, middle, lit_at(int2(local.xy)), first.traits, was);
        g_traits[pixel] = first.traits;
    } else if (inside) {
        keep_nothing(pixel);
        g_traits[pixel] = first.traits;
    }
}
