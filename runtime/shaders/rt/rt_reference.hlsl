// SPDX-License-Identifier: GPL-3.0-only
// The reference path tracer: the truth every preset is compared with. Per pixel of
// the scene's opaque surfaces it estimates the same signals the real-time passes make, by the same model
// (rt_reference_paths.hlsli on shade_core.hlsli), with every bounce traced instead of cached, and accumulates them while
// nothing moves:
//   V  the sun's share: a ray to a uniform point of the sun's disc (from a place within the pixel, as the sun pass);
//      a side turned from the sun 1 without a ray, as the sun pass (the Facing picture puts the facing in);
//   D  the local lights' share: one light chosen uniformly from ALL emitters of the frame, one shadow ray to a point
//      of it, weighed by the count;
//   I  the sky and bounce light, light units: the radiance arriving along a cosine ray, the whole series by path
//      tracing (rt_reference_paths.hlsli ref_irradiance), each gathered ray as the real-time gather's;
//   R  what every lit pixel's specular lobe sees: the radiance along the GGX-sampled direction (a mirror's own under
//      roughness 0.03; water's 0), the same path tracing where it lands, demodulated as the reflections pass's R raw;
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
    uint width, height;
    g_v.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    // The counts only while the host reads them (g_pass.z bit 2): a hold past its measuring walks keeps the means.
    const bool counting = (g_pass.z & 4u) != 0u;
    if (counting && all(id.xy < uint2(64u, 64u))) {
        rt_shade_begin(g_pass.w);
        rt_count_dome_directions(id.xy);  // the dome's mean, as the indirect pass counts it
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
    const bool thin = rt_item_leaf(item_flags);  // lit from both sides: a leaf alone (rt_frame.hlsli)
    const float turned = dot(s.smooth_, g_sun.xyz);
    const float facing = thin ? abs(turned) : turned;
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

    // Its painted reflection as the reflections pass takes it (rt_reflect.hlsl), at High's traced roughness: past it,
    // where the surface has one, its map alone; under it, where the mirror's path meets nothing before an opaque
    // surface, the sky or its map, whichever is brighter. By the sky alone Bonefin's orange star frame, a metal whose
    // look is its painted reflection, mirrored the dark water as dark green metal (RTQA-029). Demodulated as R is: its
    // light over the pixel's mirror albedo, its material as a ray from the eye meets it.
    float3 painted = float3(0.0f, 0.0f, 0.0f);
    bool map_alone = false;
    const float painted_share = float(g_items.Load(at + 48u) >> 24u) / 255.0f;
    // The pixel's material as a ray from the eye meets it, for its painted reflection and for the lamps' highlights on
    // its lobe (rt_lights.hlsl writes the real time's; rt_reflect_out.hlsl adds them to R over the mirror's albedo).
    // Without them a lamp the scene holds no body of (a particle effect's, a game lamp) put no highlight on a polished
    // floor at all, and the real time's floor under the spiked Topman read 1.33x the reference by just those (RTQA-031).
    bool glinting = false;
    ShadeMaterial pm = (ShadeMaterial)0;
    ShadeLobes glint_lobes = (ShadeLobes)0;
    float3 mirror_albedo = float3(1.0f, 1.0f, 1.0f);
    if (mirrors) {
        const float3 eye_dir = normalize(rt_eye_ray(g_ray, float2(id.xy) + 0.5f));
        const RtLook eye = rt_look(float3(0.0f, 0.0f, 0.0f), eye_dir, kRefReach, abs(g_ray.x), kClearFaces, false);
        if (eye.hit && eye.h.item + 1u == item) {
            pm = rt_hit_material(eye.h, false);
            // Over the albedo rt_reflect_out.hlsl multiplies R back by: the pixel's material as the surface images give
            // it (mirror_material: its class, roughness, metal and art, item word 15), not the hit's, whose lobe the
            // painted light then came back scaled by (Surfing's shaded walls 2.1x the real time's, C-RTP).
            const ShadeMaterial out_m = mirror_material(class_ & 15u, rough, pm.metal, eye.h.base, g_items.Load(at + 60u));
            const ShadeLobes pl = shade_lobes(out_m, max(-dot(mirror_n, look_along), kShadeNvLeast));
            mirror_albedo = pl.mirror;
            glint_lobes = shade_lobes(pm, max(-dot(s.smooth_, look_along), kShadeNvLeast));
            glinting = !shade_matte(pm);
            float3 painted_seen;
            if (painted_share > 0.0f && environment_seen(here, s.smooth_, rough, eye.h.vertex, painted_seen)) {
                painted = painted_seen * rt_painted_light(at, painted_share, saturate(pm.metal), pl.mirror);  // the real time's weight
                map_alone = rough > kTracedRoughHigh;
            }
            // A bare conductor's mirror path that meets nothing sees at least the real time's floor (rt_bare_metal_floor),
            // where the art paints no reflection of its own (the real time's rule, rt_reflect.hlsl; RTAAA-037, C7).
            // A map with no share carries that floor as the art lays it out (rt_bare_metal_floor_painted, RTAAA-054).
            float3 art_painted;
            const bool map_seen = environment_seen(here, s.smooth_, rough, eye.h.vertex, art_painted);
            if (pm.metal >= kRtBareMetal && !(painted_share > 0.0f && map_seen)) {
                painted = max(painted, map_seen ? rt_bare_metal_floor_painted(at, art_painted) : rt_bare_metal_floor());
            }
        }
    }
    const uint paths = max(uint(g_pass_value[0].x), 1u);
    float3 v_sum = float3(0.0f, 0.0f, 0.0f), d_sum = v_sum, i_sum = v_sum, r_sum = v_sum;
    RefEyeSum r_eyes = (RefEyeSum)0;  // the surfaces the mirror's paths show, for their floors
    for (uint p = 0u; p < paths; ++p) {
        // V: from a place within the pixel, toward a uniform point of the sun's disc.
        float3 v = float3(1.0f, 1.0f, 1.0f);
        if (rt_sun_traced()) {
            if (facing > 0.0f) {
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
                const float3 from = (turned >= 0.0f ? s.origin : s.at - s.normal * s.skin) + within_pixel;
                // As rt_sun.hlsl's ray: the pixel's own model passed over where the ray leaves it (a clump's whole), and a
                // character's own body within its skin (g_ray_own_slot). Without them a character's sleeve or cap edge
                // shadowed itself in the reference where the real time's sun lights it (C7).
                const bool clump = (g_items.Load(at + 56u) >> 26u) != 0u;
                g_ray_own_slot = (item_flags & kItemSetCharacter) != 0u ? g_items.Load(at) : 0xFFFFFFFFu;
                g_ray_own_reach = kCharacterSkin;
                uint met;
                const float occluder = occluder_at_but(from, rt_within(g_sun.xyz, g_sun.w, rt_random2(seed)), kRtFarAway, rt_sun_mask(lit),
                                                       true, (item - 1u) | (clump ? kOwnWhole : 0u), met);
                g_ray_own_slot = 0xFFFFFFFFu;
                v = occluder >= 0.0f ? float3(0.0f, 0.0f, 0.0f) : float3(1.0f, 1.0f, 1.0f);
            }
        }
        v_sum += v;
        // D: every local light, by one chosen uniformly; its highlight to R, over the mirror's albedo as the real time's.
        float3 glint;
        d_sum += ref_light_glint(s.at, s.origin, s.smooth_, ref_self(pixel, s.slot), glinting, pm, glint_lobes, -look_along, glint, seed);
        r_sum += glint / max(mirror_albedo, float3(0.02f, 0.02f, 0.02f));
        // I: the sky and what bounces.
        i_sum += ref_irradiance(s, s.smooth_, seed);
        // R.
        if (mirrors && map_alone) {
            r_sum += painted;
        } else if (mirrors) {
            const float3 dir0 = rough < 0.03f ? reflect(look_along, mirror_n) : rt_ggx_reflect(mirror_n, -look_along, rough * rough, rt_random2(seed));
            const float3 dir = dot(dir0, s.normal) <= 0.0f ? reflect(dir0, s.normal) : dir0;
            RefEye eye;
            r_sum += ref_mirror_eye(s.at + mirror_n * s.skin, dir, rough, painted, seed, eye);
            ref_eye_add(r_eyes, eye);
        }
    }
    r_sum += ref_eye_floor(r_eyes);
    const float total = count + float(paths);
    const float before = count / total, now = 1.0f / total;
    count_paths(total);
    g_v[id.xy] = rt_finite(float4(v_mean.rgb * before + v_sum * now, total));
    g_d[id.xy] = rt_finite(float4(d_mean.rgb * before + d_sum * now, facing));
    g_i[id.xy] = rt_finite(float4(i_mean.rgb * before + i_sum * now, 1.0f));
    g_r[id.xy] = rt_finite(float4(r_mean.rgb * before + r_sum * now, mirrors ? 1.0f : 0.0f));
}
