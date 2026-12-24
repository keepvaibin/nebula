// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the unified denoiser makes of the rays about a pixel, in both its forms (rt_denoise_preblur.hlsl gathers them by a turned disc, rt_denoise_short.hlsl out of its
// group's tile): the two signals, D + I and R + S, each with where it comes from by how much of it each is (rt_fused_hit); where the specular's image stood a
// frame ago; and how many frames it may be held.
// Needs rt_denoise_common.hlsli, rt_lobe.hlsli and rt_rr_motion.hlsli before it, and of the shader that includes it the images by the names used here.
#ifndef NEBULA_RT_DENOISE_RAYS_HLSLI
#define NEBULA_RT_DENOISE_RAYS_HLSLI

// The rays about a pixel, its own among them.
struct Rays {
    Sum d, i, r, s;               // the lamps' light, the bounce's, what the lobe sees, the lamps' highlights
    float2 bodies;                // of the mirrors' rays: how the bodies move that they met and that move by themselves, summed,
    float met, changing, asked;   // how many met one, how many a thing that changes by itself, how many there are
};
bool rays_lit(Rays g, bool lamps) {
    return g.i.weight > 0.0f && (g.d.weight > 0.0f || !lamps);
}
// The two signals; kNoLight where no ray says.
uint2 rays_light(Rays g, bool lamps) {
    const float3 seen = max(sum_mean(g.r).rgb, 0.0f), shine = g.s.weight > 0.0f ? max(sum_mean(g.s).rgb, 0.0f) : float3(0.0f, 0.0f, 0.0f);
    return uint2(rays_lit(g, lamps) ? denoise_packed(max(sum_mean(g.d).rgb, 0.0f) + sum_mean(g.i).rgb) : kNoLight, g.r.weight > 0.0f ? denoise_packed(seen + shine) : kNoLight);
}

// What the mirrors' ray of the pixel `at`, one of those about the pixel, met (rt_reflect.hlsl ReflectHitInfo), counted as much as the ray is.
void rays_met(inout Rays g, int2 at, float lobe) {
    const float4 info = g_hit_info.Load(int3(at, 0));
    const float body = rt_met_moves(info.z) && info.w > 0.0f ? lobe : 0.0f;
    g.bodies += info.xy * body;
    g.met += body;
    g.changing += rt_met_changes(info.z) ? lobe : 0.0f;
    g.asked += lobe;
}

struct First {
    uint2 light;   // the two signals
    uint traits;   // denoise_traits
    float2 move;   // the specular image's move, pixels
};
// `smooth_as` the lobe's roughness, `rough` with the surface's bend within the pixel in it; whether the lobe is a `traced` one, and whether the `mirrors`' and
// the `lamps`' rays ran.
First rays_first(int2 pixel, int2 size, float4 guide, float3 normal, float3 place, float smooth_as, float rough, bool traced, bool mirrors, bool lamps, Rays g) {
    const int3 here = int3(pixel, 0);
    const float changed = g.changing / max(g.asked, 1e-6f);
    // The few rays about the pixel not of one mind: those of its surface in a wider square vote too, so that neighbours follow the same picture. By a few
    // rays alone each went another way from frame to frame: grain on the Observatory's gold rings.
    const int apart = int(2.5f * smoothstep(0.03f, 0.3f, rough) + 0.5f);
    [branch] if (g.met > 0.0f && g.met < g.asked && apart > 0) {
        [loop] for (int v = 0; v < 25; ++v) {
            const int3 there = int3(denoise_within(pixel, int2(v % 5 - 2, v / 5 - 2) * apart, size), 0);
            const float4 theirs = g_guide.Load(there);
            const float lobe = denoise_same_item(guide, theirs) && g_mirror.Load(there).a > 0.0f ? rt_specular_facing(dot(rt_unpack_normal(theirs.a), normal), rough) : 0.0f;
            rays_met(g, there.xy, lobe);
        }
    }
    const bool have_r = g.r.weight > 0.0f, have_s = g.s.weight > 0.0f, lit = rays_lit(g, lamps);
    const float4 all_d = sum_mean(g.d), all_i = sum_mean(g.i), all_r = sum_mean(g.r), all_s = sum_mean(g.s);
    const float far_d = rt_fused_hit(rt_ycocg_luma(max(all_d.rgb, 0.0f)), max(all_d.a, 0.0f), rt_ycocg_luma(all_i.rgb), max(all_i.a, 0.0f));
    // The specular, and its image's way: this frame's rays' toward what the image's was.
    const float3 seen = max(all_r.rgb, 0.0f);
    const float3 shine = have_s ? max(all_s.rgb, 0.0f) : float3(0.0f, 0.0f, 0.0f);
    float hit = clamp(rt_fused_hit(rt_ycocg_luma(max(seen, 0.0f)), max(all_r.a, 1.0f), rt_ycocg_luma(shine), max(all_s.a, 1.0f)), 1.0f, kFar);
    const float4 motion = g_motion.Load(here);
    const float2 centre = float2(pixel) + 0.5f;
    const float3 look = normalize(place), smooth_ = rt_unoct(g_normals.Load(here).rg);
    const bool faces = dot(smooth_, look) < 0.0f;
    const float3 facing = faces ? smooth_ : normal;
    float3 faced = rt_normal_before(facing);
    bool moves = false;
    float other = 0.0f;
    if (motion.z > 0.0f && g_kept.z != 0u) {
        const int2 was = int2(floor(centre + motion.xy));
        moves = rt_surface_moves(pixel, guide.r, motion);
        if (moves && faces) {
            faced = rt_faced_then(g_guide_before, g_normals_before, centre + motion.xy, size, guide, motion.z, faced);
        }
        if (all(was >= 0) && all(was < size)) {
            const float4 before = g_guide_before.Load(int3(was, 0));
            if (denoise_same_item(guide, before) && abs(before.r - motion.z) < 0.02f * motion.z + 1.0f) {
                const float held = (g_pass.w & 8u) != 0u ? traits_hit(g_traits_before.Load(int3(was, 0))) : 0.0f;
                if (held > 0.0f && rough >= 0.03f) {
                    other = have_r ? rt_other_image(rough, hit, held) : 0.0f;
                    hit = have_r ? 1.0f / lerp(1.0f / held, 1.0f / hit, max(0.15f, other)) : held;
                }
            }
        }
    }
    float2 move = motion.xy;
    const float rate = rt_history_scale();
    const float whole_memory = rt_lasts(kRtSlowFrames, rate);
    float most = whole_memory;
    // A lobe that is not traced shows bounce light, the surface's own, which goes with it, and the lamps' highlights, which slide with the eye as an image
    // does: their part of the light says how far. Held where the metal stood, they lay beside themselves all over Cannon Fleet's decks after a turn.
    const bool mirrored = traced || !mirrors;
    const float shines = rt_ycocg_luma(shine), slides = mirrored ? 1.0f : shines / max(shines + rt_ycocg_luma(seen), 1e-6f);
    [branch] if (motion.z > 0.0f && slides > 0.02f) {
        const float share = rr_mirror_share(smooth_as);
        const float3x4 to_before = float3x4(g_before[0], g_before[1], g_before[2]);
        const float3 on_before = rt_eye_ray(g_ray_before, centre + motion.xy) * motion.z;
        // The image's own place, as in a flat mirror: still where the world moves with the eye alone, else across the surface where it stood then.
        const float3 seen_before = mul(to_before, float4(place + reflect(look, facing) * hit, 1.0f));
        const float3 image_before = moves ? rt_mirrored(seen_before, on_before, faced, 0.0f) : mul(to_before, float4(place + look * hit, 1.0f));
        float2 whole = motion.xy;
        if (image_before.z < -1e-3f) {
            whole = float2((image_before.x / -image_before.z - g_ray_before.y) / g_ray_before.x,
                           (image_before.y / -image_before.z - g_ray_before.w) / g_ray_before.z) - centre;
        }
        whole += denoise_bent(g_guide, g_normals, pixel, guide, size, facing, faced, on_before, seen_before, rt_lobe_tells(smooth_as, hit, most));
        // A body that moves by itself, where most of the rays about the pixel met one: its own move (a mirror's one ray is all there is to it). One or
        // the other: at the mean of the two moves stood the image of neither.
        whole = g.met > 0.5f * g.asked ? g.bodies / g.met : whole;
        move = mirrored ? lerp(motion.xy, whole, share) : motion.xy;
        const float held = rt_frames_sliding(rt_lasts(lerp(10.0f, kRtSlowFrames, smoothstep(0.0f, 0.12f, rough)), rate), distance(whole, motion.xy), smooth_as, rate);
        most = lerp(most, lerp(held, min(held, kRtFreshFrames), other), slides);
    } else if (motion.z <= 0.0f) {
        most = 0.0f;
    }
    // What changes by itself is held for a few frames: what the rays met, and the pixel's own thing, whose turning normals turn all of its light.
    const bool own_changes = rt_lobe_changes(pixel);
    most = rt_frames_changing(most, own_changes ? 1.0f : changed, rate);
    const float wide = rt_diffuse_share(!lit ? 0.0f : far_d > 0.0f ? far_d : max(all_i.a, 1.0f), abs(g_ray.x) * guide.r);
    First first;
    first.light = rays_light(g, lamps);
    first.traits = denoise_traits(have_r ? hit : 0.0f, rough, wide, own_changes, most / whole_memory);
    first.move = rt_finite(clamp(move, -30000.0f, 30000.0f));
    return first;
}

#endif  // NEBULA_RT_DENOISE_RAYS_HLSLI
