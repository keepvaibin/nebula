// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The unified denoiser's first pass: this frame's rays made two clean signals before any history sees them.
//   Both signals over one small turned disc of the pixel's own surface, 3.5 pixels wide: the specular as much of it as its lobe
//   covers (rt_first_reach), none on a mirror. The pixels a checkerboard left out (the levels the walk halves) take the four beside them first, so they are
//   whole here. Where a tap finds another surface another is asked, as far across the pixel (for one beside it the disc's), and past the picture's edge that alone
//   (rt_within): an outline's pixel, the border's and a corner's have seven taps as the middle's have. Every ray counts whole: a lone one far over the others is
//   held once, by what the history knows (rt_followed).
//   The lamps' light and the bounce's become one (D + I), the lobe's and the lamps' highlights one (R + S), each with where it comes from
//   by how much of it each is (rt_fused_hit). A face whose lobe is not traced (too rough, too dim) takes the bounce light as its lobe's:
//   what a lobe that wide sees.
//   Where the specular's image stood a frame ago: a traced hit on a moving body by that body's own move (ReflectHitInfo), else by its
//   distance, held over time so one ray that meets a near rim does not send its pixel elsewhere; toward the surface's own move as the lobe
//   widens (rr_mirror_share). One place, smooth in all it is made of.
//   And how many frames the specular may be held: fewer where the image slides, and kRtChangingFrames where what it shows changes by itself.
//   Of this the disc is this file's, what is made of the rays it gathers rt_denoise_rays.hlsli's: the short form's too (rt_denoise_short.hlsl).
//   All that the next passes ask of a pixel beside its light is one word (rt_denoise_packed.hlsli denoise_traits), kept a frame for the distance held.
// Pass constants: g_pass.w bit 0 the lamps ran (t9, their highlights t12), bit 1 the bounce light (t10), bit 2 the reflections (t11,
// t16), bit 3 the frame before's word is this image's own (t19). g_pass.y: rt_surface_groups.hlsli.
#include "rt_denoise_common.hlsli"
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
RT_FORMAT(rg32ui) RWTexture2D<uint2> g_signals : register(u0);     // x D + I, y R + S (rt_denoise_packed.hlsli)
RT_FORMAT(r32ui) RWTexture2D<uint> g_traits : register(u1);        // denoise_traits
RT_FORMAT(rg16f) RWTexture2D<float2> g_move : register(u2);        // the specular image's move, pixels
#include "rt_denoise_rays.hlsli"

static const uint kTaps = 7u;  // the pixel and six about it
static const float kStandIn = 1e-4f;  // the weight of a tap that faces another way: next to nothing beside one that does not

// A pixel of a surface: its two signals made.
void gather_pixel(uint2 id, int2 size) {
    const int2 pixel = int2(id);
    const int3 here = int3(pixel, 0);
    const float4 guide = g_guide.Load(here);
    const bool lamps = (g_pass.w & 1u) != 0u, bounce = (g_pass.w & 2u) != 0u, mirrors = (g_pass.w & 4u) != 0u;
    const float smooth_as = rt_lobe_rough(pixel, g_material.Load(here).r);
    const float rough = rt_curved_rough(smooth_as, denoise_turns(g_guide, pixel, guide, size));  // what the filters go by
    const float3 normal = rt_unpack_normal(guide.a), place = denoise_place(pixel, guide.r);
    const float turn = denoise_turn(id, g_more.y);
    const float room = 0.003f * guide.r + 1.0f;
    const float3 sky = max(g_sky_light.rgb, 0.0f);
    // A pixel with no ray this frame reads the four beside it, each of which has one.
    const float4 own_d = lamps ? g_lamps.Load(here) : float4(0.0f, 0.0f, 0.0f, 0.0f);
    const float4 own_i = bounce ? g_bounce.Load(here) : float4(sky, kFar);
    const float4 own_r = mirrors ? g_mirror.Load(here) : float4(0.0f, 0.0f, 0.0f, 0.0f);
    const bool fill_diffuse = own_d.a < 0.0f || own_i.a < 0.0f;
    const bool traced = own_r.a != 0.0f;  // its lobe is a traced one
    const bool fill_specular = own_r.a < 0.0f || (!traced && own_i.a < 0.0f);
    const float reach = rt_first_reach(rough, guide.r, max(own_r.a, 0.0f), abs(g_ray.x));
    Rays g = (Rays)0;
    bool alone = true;  // no tap faces as the pixel does
    // One disc for both signals: the specular takes the taps its lobe reaches. (k 0: the pixel's own, the diffuse's taken below.)
    const bool fill = fill_diffuse || fill_specular;
    [loop] for (uint k = 0u; k < kTaps; ++k) {
        const float2 disc = k == 0u ? float2(0.0f, 0.0f) : denoise_tap(k - 1u, kTaps - 1u, turn) * kRtFirstReach;
        const int2 beside = k == 1u ? int2(-1, 0) : k == 2u ? int2(1, 0) : k == 3u ? int2(0, -1) : int2(0, 1);
        const int2 wide = int2(floor(disc + 0.5f));
        bool direct = fill && k >= 1u && k <= 4u && all(pixel + beside >= 0) && all(pixel + beside < size);
        int2 at = direct ? pixel + beside : denoise_within(pixel, wide, size);
        float4 theirs = guide;
        [branch] if (k != 0u) {
            theirs = g_guide.Load(int3(at, 0));
            [branch] if (!rt_same_surface_now(guide, theirs)) {
                const int2 other = denoise_within(pixel, direct ? wide : -wide, size);
                const float4 shows = g_guide.Load(int3(other, 0));
                if (rt_same_surface_now(guide, shows) || !denoise_same_item(guide, theirs)) {  // (its own item's other side before another's)
                    at = other;
                    theirs = shows;
                    direct = false;
                }
            }
            if (all(at == pixel) || !denoise_same_item(guide, theirs)) {
                continue;
            }
        }
        const int3 there = int3(at, 0);
        float w = 1.0f, lobe = 1.0f;
        [branch] if (k != 0u) {
            const float facing = dot(rt_unpack_normal(theirs.a), normal);
            w = denoise_plane(denoise_place(at, theirs.r), place, normal, room);
            lobe = w * (direct && fill_specular ? rt_specular_facing(facing, max(rough, 0.1f)) : length(disc) <= reach + 0.25f ? rt_specular_facing(facing, rough) : 0.0f);
            w *= facing >= kRtSameFacing ? 1.0f : 0.0f;
            alone = alone && w <= 0.0f;
            w = max(w, kStandIn);
        }
        const float4 around = bounce && k != 0u ? g_bounce.Load(there) : own_i;
        [branch] if (k != 0u) {
            if (lamps) {
                const float4 lamp = g_lamps.Load(there);
                if (lamp.a >= 0.0f) {
                    sum_add(g.d, lamp.rgb, lamp.a, w);
                }
            }
            if (around.a >= 0.0f) {
                sum_add(g.i, around.rgb, around.a, w);
            }
        }
        [branch] if (lobe > 0.0f) {
            const float4 mirror = k == 0u || !mirrors ? own_r : g_mirror.Load(there);
            if (traced && mirror.a > 0.0f) {
                sum_add(g.r, mirror.rgb, mirror.a, lobe);
                rays_met(g, at, lobe);
            } else if (!traced && mirror.a == 0.0f && around.a >= 0.0f) {
                sum_add(g.r, around.rgb, around.a, lobe);
            }
        }
        // The lamps' highlights (a -1: left out this frame; such a pixel takes its item's, whatever they face, before none).
        const float shown = own_d.a < 0.0f ? max(lobe, kStandIn) : lobe;
        [branch] if (lamps && shown > 0.0f) {
            const float4 shine = g_shine.Load(there);
            sum_add(g.s, shine.rgb, shine.a > 0.0f ? shine.a : kFar, shine.a >= 0.0f ? shown : 0.0f);
        }
    }
    // The pixel's own: whole, or where it is alone (a finger, a blade of grass a pixel wide) one among its item's taps, whatever they face. By itself
    // it had one ray's light, and none on the frames the checkerboard leaves it out: black and coloured specks.
    const float own = alone ? kStandIn : 1.0f;
    if (own_d.a >= 0.0f) {
        sum_add(g.d, own_d.rgb, own_d.a, own);
    }
    if (own_i.a >= 0.0f) {
        sum_add(g.i, own_i.rgb, own_i.a, own);
    }
    const First first = rays_first(pixel, size, guide, normal, place, smooth_as, rough, traced, mirrors, lamps, g);
    g_signals[id] = first.light;
    g_traits[id] = first.traits;
    g_move[id] = first.move;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID) {
    uint width, height;
    g_signals.GetDimensions(width, height);
    [branch] if (surface_group(group.xy) && id.x < width && id.y < height) {
        if (g_guide.Load(int3(id.xy, 0)).a != 0.0f && !rt_takes_none(g_material.Load(int3(id.xy, 0)).b)) {
            gather_pixel(id.xy, int2(width, height));
        } else {
            g_signals[id.xy] = uint2(kNoLight, kNoLight);
            g_traits[id.xy] = kTraitsNone;
            g_move[id.xy] = float2(0.0f, 0.0f);
        }
    }
}
