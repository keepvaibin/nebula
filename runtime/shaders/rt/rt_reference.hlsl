// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The reference path tracer: the truth every preset is compared with. Per pixel of
// the scene's opaque surfaces it estimates the same signals the real-time passes make, by the same model
// (rt_reference_paths.hlsli on the surface closure), with every bounce traced instead of cached, and accumulates them while
// nothing moves:
//   V  the sun's share: a ray to a uniform point of the sun's disc (from a place within the pixel, as the sun pass);
//      a side turned from the sun 1 without a ray, as the sun pass (the Facing picture puts the facing in);
//   D  the local lights' share: one light chosen uniformly from ALL emitters of the frame, one shadow ray to a point
//      of it, weighed by the count;
//   I  the sky and bounce light, light units: the radiance arriving along a cosine ray, the whole series by path
//      tracing (rt_reference_paths.hlsli ref_irradiance), each gathered ray as the real-time gather's;
//   R  what every lit pixel's faces see, its own lobe's and its coat's: the radiance along the GGX-sampled direction (a
//      mirror's own under roughness 0.03), the same path tracing where it lands, demodulated as the reflections pass's R raw;
//      a 1 where the pixel has a lobe, 0 elsewhere. rt_reflect_out.hlsl composites the mean as it does a preset's R,
//      at every roughness.
// The walk (--diagnostics rt-paths, core/rt_walk.h kRtPathsEach) runs it once a frame: this frame's paths go into the
// frame before's means (the pair), started again where the view moved or there is no history, up to kRtPathsMost;
// rt_reference_out.hlsl turns the means into the images the real-time composite reads.
// Pass constants: g_pass.z bit 0 start again, bit 2 the host reads the dome's counts; g_pass.w the shading frame's
// first byte in t4; g_pass_value[0].x paths a pixel this frame, .y the most the means keep. g_more.y the frame (rt_seed's
// stream: each frame's paths are new ones).
// Counters 58 to 61, the paths each traced pixel's means hold after this frame (rt_glue.cpp prints them with
// --diagnostics rt-paths, so a picture's ground truth is proven by its samples): the pixels traced, those at
// kPathsProven or more, those at the most the means keep, and the fewest (as the most kept less it, a maximum).
#include "rt_shade.hlsli"
#include "rt_mirror.hlsli"
#include "rt_environment.hlsli"
#include "rt_sheets.hlsli"

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_motion : register(t11);
Texture2D<float4> g_v_before : register(t12);  // rgb V, a the samples behind every mean of the pixel
Texture2D<float4> g_d_before : register(t13);  // rgb D, a the surface's facing to the sun (n.s, both sides for a sheet)
Texture2D<float4> g_i_before : register(t14);  // rgb I, a 0 no surface, 1 a surface
Texture2D<float4> g_r_before : register(t15);  // rgb the radiance the pixel's mirror ray sees, a 1 where it mirrors
RT_FORMAT(rgba32f) RWTexture2D<float4> g_v : register(u0);
RT_FORMAT(rgba32f) RWTexture2D<float4> g_d : register(u1);
RT_FORMAT(rgba32f) RWTexture2D<float4> g_i : register(u2);
RT_FORMAT(rgba32f) RWTexture2D<float4> g_r : register(u3);

#include "rt_reference_paths.hlsli"

static const float kPathsProven = 1024.0f;  // the ground truth's floor (RT-AAA-DEFINITIVE-SPEC G-PT)

void count_paths(float total) {
    rt_count(58u);
    rt_count_sum(59u, total >= kPathsProven ? 1u : 0u);
    rt_count_sum(60u, total >= g_pass_value[0].y ? 1u : 0u);
    const uint most_short = WaveActiveMax(uint(max(g_pass_value[0].y - total, 0.0f)));
    if (WaveIsFirstLane()) {
        InterlockedMax(g_counters[61], most_short);
    }
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    // The counts only while the host reads them (g_pass.z bit 2): a hold past its measuring walks keeps the means. Before any thread leaves:
    // on NVIDIA's Direct3D 12 driver (621.47) this part, a ray search some threads skip, hung the card where part of a wave had left at the
    // picture's edge (a side of 985, 1281 or 721 pixels; 1280, 1288 and 540 ran).
    const bool counting = (g_pass.z & 4u) != 0u;
    if (counting && all(id.xy < uint2(64u, 64u))) {
        rt_shade_begin(g_pass.w);
        rt_count_dome_directions(id.xy);  // the dome's mean, as the indirect pass counts it
    }
    uint width, height;
    g_v.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const int3 here = int3(pixel, 0);
    const float4 guide = g_guide.Load(here);
    const uint item = g_item_map.Load(here).x;
    if (guide.a == 0.0f || item == 0u) {
        g_v[id.xy] = float4(1.0f, 1.0f, 1.0f, 0.0f);
        g_d[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        g_i[id.xy] = float4(1.0f, 1.0f, 1.0f, 0.0f);
        g_r[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    rt_shade_begin(g_pass.w);
    const RtSurface s = rt_surface(pixel, guide, g_normals.Load(here), g_motion.Load(here).w);
    const uint at = g_at.x + (item - 1u) * kItemBytes;
    const uint item_flags = g_items.Load(at + 4u);
    const uint look = g_items.Load(at + 44u);
    float4 v_mean = g_v_before.Load(here), d_mean = g_d_before.Load(here), i_mean = g_i_before.Load(here), r_mean = g_r_before.Load(here);
    const float count = (g_pass.z & 1u) != 0u ? 0.0f : v_mean.a;
    const bool lit = (item_flags & kItemLit) != 0u;  // the sun's mask (rt_sun_mask)
    const bool thin = rt_item_thin(at, item_flags);  // lit from both sides, by its record as the sun pass has it (kSurfaceTwoSided)
    const float turned = dot(s.smooth_, rt_sun_about(s.smooth_));
    const float facing = thin ? abs(turned) : turned;
    // The light past the edge of the shade on a body it wanders in, asked as rt_sun.hlsl asks it (1 without a ray, it lit skin in shadow).
    const uint named = g_items.Load(at + 72u);
    const uint scatter = (named & kRtRecordFlag) != 0u ? g_items.Load((named & ~kRtRecordFlag) * 64u + kRtRecordScatter) : 0u;
    const bool edge = facing <= 0.0f && facing > -kPbrWrapMost && rt_record_scatters(scatter);
    if (count >= g_pass_value[0].y) {
        // Converged: the means stay.
        count_paths(count);
        g_v[id.xy] = rt_finite(v_mean);
        g_d[id.xy] = rt_finite(d_mean);
        g_i[id.xy] = rt_finite(i_mean);
        g_r[id.xy] = rt_finite(r_mean);
        return;
    }
    uint seed = rt_seed(id.xy, g_more.y, 17u);
    // What the pixel's lobe sees (R), as the reflections pass's R raw, for every class that takes light;
    // rt_reflect_out.hlsl composites the mean.
    const uint class_ = look & 255u;
    // A lit painted one mirrors; one under a clear coat too (rt_surface.hlsl: a painted row with a shine), its coat's lobe.
    const bool shows_itself = (g_items.Load(at + 60u) & kLookShowsItself) != 0u;
    const bool coat = class_ == kClassPainted && shows_itself && (g_items.Load(at + 92u) >> 16u & 255u) != 0u;
    const bool mirrors = (class_ != kClassEmissive && !shows_itself) || coat;
    const float rough = class_ == kClassWater ? 0.0f : float(look >> 16u & 255u) / 255.0f;
    const float3 look_along = normalize(s.at);
    const float3 mirror_n = dot(s.smooth_, look_along) < 0.0f ? s.smooth_ : s.normal;

    // What the pixel is made of, as a ray from the eye meets it: the composite multiplies R back by what its faces mirror of
    // even light (rt_reflect_out.hlsl) and I by what its body and its far side send back of it (rt_apply.hlsl).
    PbrSurface made = shade_surface_of(shade_material(float3(0.5f, 0.5f, 0.5f), rough, 0.0f, kShadeIorDefault, float3(0.0f, 0.0f, 0.0f), kShadeBehindOpaque));
    const RtLook eye = rt_look(float3(0.0f, 0.0f, 0.0f), normalize(rt_eye_ray(g_ray, float2(id.xy) + 0.5f)), kRefReach, abs(g_ray.x), kClearFaces, false);
    if (eye.hit && eye.h.item + 1u == item) {
        made = rt_hit_surface(eye.h, false);
    }
    const PbrLook on_mirror = rt_item_look(g_at.x + (max(item, 1u) - 1u) * kItemBytes, made, -dot(mirror_n, look_along), 0.0f, kRtFlat);
    const PbrLook on_body = rt_item_look(g_at.x + (max(item, 1u) - 1u) * kItemBytes, made, -dot(s.smooth_, look_along), 0.0f, kRtFlat);
    const float3 mirror_albedo = max(pbr_mirrors(on_mirror), float3(1e-4f, 1e-4f, 1e-4f));
    const float behind = rt_lum(on_body.behind), front = rt_lum(on_body.diffuse + on_body.sheen);
    const float through = behind > 0.0f ? behind / (behind + front) : 0.0f;  // the share of I's paths that leave the far side
    const uint paths = max(uint(g_pass_value[0].x), 1u);
    float3 v_sum = float3(0.0f, 0.0f, 0.0f), d_sum = v_sum, i_sum = v_sum, r_sum = v_sum;
    for (uint p = 0u; p < paths; ++p) {
        // V: from a place within the pixel, toward a uniform point of the sun's disc.
        float3 v = float3(1.0f, 1.0f, 1.0f);
        if (rt_sun_traced()) {
            if (facing > 0.0f || edge) {
                // As rt_sun.hlsl: a place within the pixel, on the pixel's own triangle.
                const float3 through_pixel = rt_eye_ray(g_ray, float2(id.xy) + rt_random2(seed));
                const float slant = dot(s.normal, through_pixel);
                float3 within_pixel = float3(0.0f, 0.0f, 0.0f);
                if (abs(slant) > 1e-4f && item != 0u) {
                    const float3 moved = through_pixel * (dot(s.normal, s.at) / slant) - s.at;
                    const float most = abs(g_ray.x) * s.away;
                    const float size = length(moved);
                    const float3 step_ = size > most ? moved * (most / size) : moved;
                    const uint own_triangle = g_item_map.Load(here).y;
                    within_pixel = rt_on_triangle(item - 1u, own_triangle, s.at + step_, 0.02f)          ? step_
                                   : rt_on_triangle(item - 1u, own_triangle, s.at + 0.5f * step_, 0.02f) ? 0.5f * step_
                                                                                                       : float3(0.0f, 0.0f, 0.0f);
                }
                const float3 from = (edge ? s.origin + rt_wander_lift(s.smooth_, rt_sun_about(s.smooth_), -turned, rt_record_wander(scatter))
                                     : turned >= 0.0f ? rt_origin_toward(s, rt_sun_about(s.smooth_)) : s.at - s.normal * s.skin) + within_pixel;
                // As rt_sun.hlsl's ray: the pixel's own model passed over where the ray leaves it (a clump's whole), and a
                // character's own body within its skin (g_ray_own_slot). Without them a character's sleeve or cap edge
                // shadowed itself in the reference where the real time's sun lights it (C7). A leaf card's ray starts kCardClear out,
                // and a thin sheet takes what the sheets over it let by (rt_sheets.hlsli: the nearest first, so not any hit).
                const float clear = thin && (item_flags & kItemAlphaTested) != 0u ? kCardClear : 0.0f;
                const uint own = (item - 1u) | ((g_items.Load(at + 56u) >> 26u) != 0u || clear > 0.0f ? kOwnWhole : 0u);
                const float2 on_disc = rt_random2(seed);
                const float3 toward = rt_body_wide(g_sun.w) ? rt_sun_ray_about(s.smooth_, on_disc) : rt_within(rt_sun_about(s.smooth_), g_sun.w, on_disc);
                const float3 start = from + toward * clear;
                g_ray_own_slot = (item_flags & kItemSetCharacter) != 0u ? g_items.Load(at) : 0xFFFFFFFFu;
                g_ray_own_reach = kCharacterSkin;
                uint met;
                const float occluder = occluder_at_but(start, toward, kRtFarAway, rt_sun_mask(lit), !thin, own, met);
                const float share = occluder < 0.0f ? 1.0f : thin ? through_sheets(start, toward, occluder, met, own) : 0.0f;
                g_ray_own_slot = 0xFFFFFFFFu;
                v = float3(share, share, share);
            }
        }
        v_sum += v;
        // D: every local light, by one chosen uniformly, on a plain white body; its highlight to R.
        RefLit lamp = ref_lamp(made, on_body, s.at, s.origin, s.smooth_, -look_along, ref_self(pixel, s.slot), seed);
        d_sum += lamp.light;
        // I: the sky and what bounces; of a thin sheet, its far side's too, as much of each as it sends to the eye.
        if (through > 0.0f) {
            const bool far_side = rt_random(seed) < through;
            const float3 all = max(on_body.diffuse + on_body.sheen + on_body.behind, float3(1e-4f, 1e-4f, 1e-4f));
            const float3 share = far_side ? on_body.behind / through : (on_body.diffuse + on_body.sheen) / (1.0f - through);
            i_sum += ref_irradiance(s, far_side ? -s.smooth_ : s.smooth_, seed) * share / all;
        } else {
            i_sum += ref_irradiance(s, s.smooth_, seed);
        }
        // R, over what the faces mirror: a way of the mirror's lobe or the coat's, and the lamps' highlights.
        if (mirrors) {
            float lobe;
            float3 share;
            mirror_choose(made, on_mirror, rt_random(seed), lobe, share);
            const float3 dir0 = lobe < 0.03f ? reflect(look_along, mirror_n) : rt_ggx_way_random(mirror_n, -look_along, s.normal, lobe * lobe, kRefLobeDraws, seed);
            const float3 dir = dot(dir0, s.normal) <= 0.0f ? reflect(dir0, s.normal) : dir0;
            r_sum += share * ref_path(s.at + mirror_n * s.skin, dir, lobe, false, 1.0f - shade_lamp_share(true, lobe), seed) +
                     lamp.mirrors / mirror_albedo;
        }
    }
    const float total = count + float(paths);
    const float before = count / total, now = 1.0f / total;
    count_paths(total);
    g_v[id.xy] = rt_finite(float4(v_mean.rgb * before + v_sum * now, total));
    g_d[id.xy] = rt_finite(float4(d_mean.rgb * before + d_sum * now, facing));
    g_i[id.xy] = rt_finite(float4(i_mean.rgb * before + i_sum * now, 1.0f));
    g_r[id.xy] = rt_finite(float4(r_mean.rgb * before + r_sum * now, mirrors ? 1.0f : 0.0f));
}
