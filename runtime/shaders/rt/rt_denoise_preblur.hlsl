// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The unified denoiser's first pass: this frame's rays made two clean signals before any history sees them.
//   Each signal over a small turned disc of the pixel's own surface: 3 pixels for the diffuse, up to 4 for the specular by its
//   roughness, none on a mirror. The pixels a checkerboard left out (Low and Medium) take the four beside them first, so they are
//   whole here. A ray that brings far more than all the others about it is held to them (rt_lone_most).
//   The lamps' light and the bounce's become one (D + I), the lobe's and the lamps' highlights one (R + S), each with where it comes from
//   by how much of it each is (rt_fused_hit). A face whose lobe is not traced (too rough, too dim) takes the bounce light as its lobe's:
//   what a lobe that wide sees.
//   Where the specular's image stood a frame ago: a traced hit on a moving body by that body's own move (ReflectHitInfo), else by its
//   distance, held over time so one ray that meets a near rim does not send its pixel elsewhere; toward the surface's own move as the lobe
//   widens (rr_mirror_share). One place, smooth in all it is made of.
// Pass constants: g_pass.w bit 0 the lamps ran (t9, their highlights t12), bit 1 the bounce light (t10), bit 2 the reflections (t11,
// t16), bit 3 the frame before's specular is this image's own (t19).
#include "rt_denoise_common.hlsli"
#include "rt_lobe.hlsli"
#include "rt_rr_motion.hlsli"  // rr_mirror_share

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
Texture2D<float4> g_specular_before : register(t19);  // a: how far off the specular's image stood
RT_FORMAT(rgba16f) RWTexture2D<float4> g_diffuse : register(u0);   // rgb D + I, a its hit's way; -1 no sample
RT_FORMAT(rgba16f) RWTexture2D<float4> g_specular : register(u1);  // rgb R + S, a its image's way
RT_FORMAT(rgba16f) RWTexture2D<float4> g_move : register(u2);      // xy the image's move, pixels; z the lobe's roughness; w the frames it may hold

static const uint kTaps = 7u;  // the pixel and six about it
static const float kDiffuseReach = 3.0f, kSpecularReach = 4.0f;
static const float kFar = 60000.0f;

struct Taps {
    float3 light[kTaps];
    float hit[kTaps];
    float weight[kTaps];  // 0: no ray there
};

// The taps' mean, each held to what the others bring (rt_lone_most); a how far off, by nearness.
float4 gathered(Taps t, out bool any_) {
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float weight = 0.0f, luma = 0.0f, near = 0.0f, near_weight = 0.0f;
    [unroll] for (uint k = 0u; k < kTaps; ++k) {
        luma += rt_ycocg_luma(t.light[k]) * t.weight[k];
        weight += t.weight[k];
    }
    any_ = weight > 0.0f;
    [unroll] for (uint j = 0u; j < kTaps; ++j) {
        const float own = rt_ycocg_luma(t.light[j]);
        const float rest = weight - t.weight[j];
        const float most = rt_lone_most(rest > 0.0f ? max(luma - own * t.weight[j], 0.0f) / rest : own);
        sum += t.light[j] * (t.weight[j] * min(1.0f, most / max(own, 1e-6f)));
        near += t.weight[j] / max(t.hit[j], 1.0f);
        near_weight += t.weight[j];
    }
    return any_ ? float4(sum / weight, min(near_weight / max(near, 1e-6f), kFar)) : float4(0.0f, 0.0f, 0.0f, -1.0f);
}

// A pixel of a surface: its two signals made.
void gather_pixel(uint2 id, int2 size) {
    const int2 pixel = int2(id);
    const int3 here = int3(pixel, 0);
    const float4 guide = g_guide.Load(here);
    const bool lamps = (g_pass.w & 1u) != 0u, bounce = (g_pass.w & 2u) != 0u, mirrors = (g_pass.w & 4u) != 0u;
    const float rough = rt_lobe_rough(pixel, g_material.Load(here).r);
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
    const float reach = kSpecularReach * smoothstep(0.03f, 0.3f, rough);
    Taps d, i, r, s;
    [loop] for (uint k = 0u; k < kTaps; ++k) {
        d.light[k] = i.light[k] = r.light[k] = s.light[k] = float3(0.0f, 0.0f, 0.0f);
        d.hit[k] = i.hit[k] = r.hit[k] = s.hit[k] = kFar;
        d.weight[k] = i.weight[k] = r.weight[k] = s.weight[k] = 0.0f;
        const float2 disc = k == 0u ? float2(0.0f, 0.0f) : denoise_tap(k - 1u, kTaps - 1u, turn);
        const int2 beside = k == 1u ? int2(-1, 0) : k == 2u ? int2(1, 0) : k == 3u ? int2(0, -1) : int2(0, 1);
        const bool direct = k >= 1u && k <= 4u;
        {
            const int2 at = fill_diffuse && direct ? pixel + beside : pixel + int2(floor(disc * kDiffuseReach + 0.5f));
            if (all(at >= 0) && all(at < size) && (k == 0u || any(at != pixel))) {
                const float4 there = g_guide.Load(int3(at, 0));
                const float w = k == 0u ? 1.0f
                                : rt_same_surface_now(guide, there) ? denoise_plane(denoise_place(at, there.r), place, normal, room) : 0.0f;
                if (w > 0.0f) {
                    const float4 theirs_d = k == 0u ? own_d : lamps ? g_lamps.Load(int3(at, 0)) : own_d;
                    const float4 theirs_i = k == 0u ? own_i : bounce ? g_bounce.Load(int3(at, 0)) : own_i;
                    if (theirs_d.a >= 0.0f) {
                        d.light[k] = theirs_d.rgb;
                        d.hit[k] = theirs_d.a;
                        d.weight[k] = w;
                    }
                    if (theirs_i.a >= 0.0f) {
                        i.light[k] = theirs_i.rgb;
                        i.hit[k] = theirs_i.a;
                        i.weight[k] = w;
                    }
                }
            }
        }
        {
            const int2 at = fill_specular && direct ? pixel + beside : pixel + int2(floor(disc * reach + 0.5f));
            if (all(at >= 0) && all(at < size) && (k == 0u || any(at != pixel))) {
                const float4 there = g_guide.Load(int3(at, 0));
                const float w = k == 0u ? 1.0f
                                : denoise_same_item(guide, there)
                                    ? denoise_plane(denoise_place(at, there.r), place, normal, room) *
                                          rt_specular_facing(dot(rt_unpack_normal(there.a), normal), max(rough, fill_specular ? 0.1f : 0.0f))
                                    : 0.0f;
                if (w > 0.0f) {
                    const float4 mirror = k == 0u ? own_r : mirrors ? g_mirror.Load(int3(at, 0)) : own_r;
                    if (traced && mirror.a > 0.0f) {
                        r.light[k] = mirror.rgb;
                        r.hit[k] = mirror.a;
                        r.weight[k] = w;
                    } else if (!traced && mirror.a == 0.0f) {
                        const float4 around = bounce ? g_bounce.Load(int3(at, 0)) : own_i;
                        if (around.a >= 0.0f) {
                            r.light[k] = around.rgb;
                            r.hit[k] = around.a;
                            r.weight[k] = w;
                        }
                    }
                    const float4 lamp = lamps ? g_lamps.Load(int3(at, 0)) : float4(0.0f, 0.0f, 0.0f, 0.0f);
                    if (lamps && lamp.a >= 0.0f) {
                        const float4 shine = g_shine.Load(int3(at, 0));
                        s.light[k] = shine.rgb;
                        s.hit[k] = shine.a > 0.0f ? shine.a : kFar;
                        s.weight[k] = w;
                    }
                }
            }
        }
    }
    bool have_d, have_i, have_r, have_s;
    const float4 all_d = gathered(d, have_d), all_r = gathered(r, have_r), all_s = gathered(s, have_s);
    float4 all_i = gathered(i, have_i);
    all_i.rgb = rt_indirect_held(all_i.rgb);
    {
        const bool any_ = have_i && (have_d || !lamps);
        const float3 one = max(all_d.rgb, 0.0f) + all_i.rgb;
        const float hit = rt_fused_hit(rt_ycocg_luma(max(all_d.rgb, 0.0f)), max(all_d.a, 0.0f), rt_ycocg_luma(all_i.rgb), max(all_i.a, 0.0f));
        g_diffuse[id] = rt_finite(any_ ? float4(one, hit > 0.0f ? hit : max(all_i.a, 1.0f)) : float4(0.0f, 0.0f, 0.0f, -1.0f));
    }
    // The specular, and its image's way: this frame's rays' toward what the image's was.
    const float3 seen = traced ? all_r.rgb : rt_indirect_held(all_r.rgb);
    const float3 shine = have_s ? max(all_s.rgb, 0.0f) : float3(0.0f, 0.0f, 0.0f);
    float hit = clamp(rt_fused_hit(rt_ycocg_luma(max(seen, 0.0f)), max(all_r.a, 1.0f), rt_ycocg_luma(shine), max(all_s.a, 1.0f)), 1.0f, kFar);
    const float4 motion = g_motion.Load(here);
    const float2 centre = float2(pixel) + 0.5f;
    float3 normal_before = rt_normal_before(normal);
    bool moves = false;
    if (motion.z > 0.0f && g_kept.z != 0u) {
        const int2 was = int2(floor(centre + motion.xy));
        moves = rt_surface_moves(pixel, guide.r, motion);
        if (all(was >= 0) && all(was < size)) {
            const float4 before = g_guide_before.Load(int3(was, 0));
            if (denoise_same_item(guide, before) && abs(before.r - motion.z) < 0.02f * motion.z + 1.0f) {
                if (moves) {
                    normal_before = rt_unpack_normal(before.a);
                }
                const float held = (g_pass.w & 8u) != 0u ? g_specular_before.Load(int3(was, 0)).a : 0.0f;
                if (held > 0.0f && rough >= 0.03f) {
                    hit = have_r ? 1.0f / lerp(1.0f / held, 1.0f / hit, 0.15f) : held;
                }
            }
        }
    }
    g_specular[id] = rt_finite(have_r ? float4(seen + shine, hit) : float4(0.0f, 0.0f, 0.0f, -1.0f));
    float2 move = motion.xy;
    float most = kRtSlowFrames;
    if (motion.z > 0.0f) {
        const float bulge = denoise_bulge(g_guide, g_normals, pixel, guide, size), share = rr_mirror_share(rough);
        const float3 look = normalize(place);
        const float3 smooth_ = rt_unoct(g_normals.Load(here).rg);
        const float3 facing = dot(smooth_, look) < 0.0f ? smooth_ : normal;
        const float3x4 to_before = float3x4(g_before[0], g_before[1], g_before[2]);
        const float3 on_before = rt_eye_ray(g_ray_before, centre + motion.xy) * motion.z;
        const float image = rt_image_distance(hit, bulge);
        // The image's own place: still where the world moves with the eye alone, else across the surface where it stood then.
        const float3 image_before = moves ? rt_mirrored(mul(to_before, float4(place + reflect(look, facing) * hit, 1.0f)), on_before, normal_before, bulge)
                                          : mul(to_before, float4(place + look * image, 1.0f));
        float2 whole = motion.xy;
        if (image_before.z < -1e-3f) {
            whole = float2((image_before.x / -image_before.z - g_ray_before.y) / g_ray_before.x,
                           (image_before.y / -image_before.z - g_ray_before.w) / g_ray_before.z) - centre;
        }
        // A body that moves by itself, where the rays met one: its own move, by how many of the rays about the pixel did (a mirror's one ray
        // is all there is to it).
        if (mirrors && traced) {
            float2 bodies = float2(0.0f, 0.0f);
            float met = 0.0f, asked = 0.0f;
            const int about = rough < 0.03f && own_r.a > 0.0f ? 0 : 1;
            [loop] for (int y = -about; y <= about; ++y) {
                [loop] for (int x = -about; x <= about; ++x) {
                    const int2 at = clamp(pixel + int2(x, y), int2(0, 0), size - 1);
                    if (!(g_mirror.Load(int3(at, 0)).a > 0.0f) || !denoise_same_item(guide, g_guide.Load(int3(at, 0)))) {
                        continue;
                    }
                    const float4 info = g_hit_info.Load(int3(at, 0));
                    const float body = info.z > 0.5f && info.w > 0.0f ? 1.0f : 0.0f;
                    bodies += info.xy * body;
                    met += body;
                    asked += 1.0f;
                }
            }
            if (met > 0.0f) {
                whole = lerp(whole, bodies / met, met / asked);
            }
        }
        move = lerp(motion.xy, whole, share);
        // What the widened lobe leaves unfollowed drags behind: the frames held fall with it.
        const float hides = rt_lobe_hides(rough, guide.r, image, abs(g_ray.x));
        most = rt_frames_drifting(lerp(10.0f, kRtSlowFrames, smoothstep(0.0f, 0.12f, rough)), distance(move, whole), hides, 4.0f);
    } else {
        most = 0.0f;
    }
    g_move[id] = rt_finite(float4(clamp(move, -30000.0f, 30000.0f), rough, most));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_diffuse.GetDimensions(width, height);
    if (id.x < width && id.y < height) {
        if (g_guide.Load(int3(id.xy, 0)).a != 0.0f) {
            gather_pixel(id.xy, int2(width, height));
        } else {
            g_diffuse[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            g_specular[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            g_move[id.xy] = float4(0.0f, 0.0f, 1.0f, 0.0f);
        }
    }
}
