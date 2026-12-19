// SPDX-License-Identifier: GPL-3.0-only
// The reflections over time. A mirror image does not move with the surface it is seen in:
// it moves as if it stood behind the surface, at the ray's length. So the history is looked for in two places of the
// frame before: (a) where the surface point was (its motion), (b) where the mirror image's own point was (the
// "virtual" point: the surface's place carried on along the view by the ray's length, seen by the frame before's
// camera), as ReBLUR and the stochastic reflection papers do; each counts only on the same object, and the one nearer
// what this frame's rays saw around the pixel is kept; where the two places are nearer than a part of the lobe (rt_lobe_hides)
// they show one blurred image, and the surface's own place, sure on a curve too, is taken. The history is held near a short
// average of the light about the pixel (rt_history.hlsli), and holds 8 frames under roughness 0.05, rising to 32 at 0.3
// (`frames`). Where the two places part by more than that (the parallax: a sharp reflection sliding over its surface, as on
// a moving object or under a turning camera; ReBLUR's), it holds fewer (`frames` / (1 + what is past it / 2 pixels), at
// least kFramesMoving). Judged by the mirror point alone, whatever the lobe, rough metal kept 4 to 10 frames of its 32
// whenever the eye moved.
// A surface that moves by itself (a thing carried, a skin bending): the mirror image then is what the ray met, mirrored in the
// plane the surface stood in (its own place then, rt_surface.hlsl's motion; its normal there, the guide's of the frame before where it
// turned: normal_then). Carried as if the surface stood with the world, the image was looked for where it never was, and a turning
// face lost its history each frame. In a bulge the image stands nearer than the ray is long (rt_image_distance).
// The frames the average holds at each pixel, n (g_frames, the frame before's at t15; ReBLUR's accumulated frame
// count): a traced pixel with its history n + 1 up to `frames`, a new one 1, an untraced one keeps its history's n
// (0 with none). This frame's ray takes 1 / n of the average, so a pixel just uncovered is its own ray at once and
// averages up from there; rt_reflect_space.hlsl widens its blur while n is short. History: g_kept.z and g_pass.w bit 0
// (the walk before's average and count are this pass's own).
// Channels: rgb the radiance seen, a the ray's length (0: no reflection here; in R raw -1: a pixel Medium did not
// trace this frame, which keeps its history, held inside what its traced neighbours saw, or takes their mean).
// Raw signals for an outside denoiser pass as traced, but the short average runs and g_moved tells of a light that is another.
// A firefly on a glossy surface (one rare ray of its lobe meeting the sun or a lamp's core) is brought down before it
// joins the average or the neighbourhood the history is held in: over what a ray brings there (rt_outlier, every signal's one
// limit) it is scaled to that: a light one ray in forty meets is still whole. A mirror under roughness 0.08 traces one exact ray a pixel: a
// glint there one pixel wide is the sun's own and stays. Without it such a ray held the average high for 8 to 32
// frames and the space steps spread it: a blob that crawled over the floor as the camera panned.
// g_moved (R): 1 where the reflection's average moved by more than a quarter from its history
// before the clamp, as rt_lights_time.hlsl marks D; rt_reactive.hlsl puts it into the upscaler's reactive mask.
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_lobe.hlsli"
#include "rt_same_surface.hlsli"
#include "rt_history.hlsli"

Texture2D<float4> g_raw : register(t9);
Texture2D<float4> g_history : register(t10);       // the frame before's average
Texture2D<float4> g_guide : register(t11);
Texture2D<float4> g_guide_before : register(t12);
Texture2D<float4> g_motion : register(t13);
Texture2D<float4> g_material : register(t14);
Texture2D<float4> g_frames_before : register(t15);  // the frame before's n and short average
Texture2D<float4> g_normals : register(t16);        // rg the shading normal (rt_oct)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);
RT_FORMAT(r8) RWTexture2D<unorm float> g_moved : register(u1);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_frames : register(u2);  // r n; g, b the light about the pixel (RtShort)

static const float3 kLum = float3(0.2126f, 0.7152f, 0.0722f);
// The frames a moving reflection's history holds at least (above).
static const float kFramesMoving = 3.0f;
// The roughness from which a pixel's ray is guarded against fireflies (above): under it the lobe is one exact ray.
static const float kFireflyRough = 0.08f;

// How many frames a history holds, as a share of what it holds at 60 a second (rt_history_scale, rt_frame.hlsli:
// every history lasts the same time at any frame rate); 1 before that is in the frame's constants.
float fb_history_scale() {
#ifdef NEBULA_RT_HISTORY_SCALE
    return rt_history_scale();
#else
    return 1.0f;
#endif
}

// Whether a tap of the frame before showed this surface (the shared rule, as rt_lights_time.hlsl's
// same_surface): the same slot, the depth there within 2 % + 1 unit of `away` (where the surface stood then), and,
// for R, the normal within 0.9 of `normal_before` (this pixel's, in the frame before's eye space). Without them a
// slot's own far parts (the far side of a sphere turning in, a fold of the same mesh) passed their mirror image on.
bool same_surface(float4 guide, float4 before, float away, float3 normal_before) {
    return before.a != 0.0f && before.g == guide.g && before.b == guide.b && abs(before.r - away) < 0.02f * away + 1.0f &&
           dot(rt_unpack_normal(before.a), normal_before) >= kRtSameFacing;
}

// The pixel's normal in the frame before, for a surface that moves by itself: `carried` (this frame's, turned as the eye did)
// where a pixel of it there faces so, within what the guide's packed normal can say; else the one of those about its place then that
// is nearest to it, not past kTurnMost (a bevel beside it). No turn is read into a still surface: its carried one is whole.
static const float kTurnMost = 0.8f, kTurnTold = 0.9992f;
float3 normal_then(float2 centre, float4 guide, float away, float3 carried, uint width, uint height) {
    const int2 corner = int2(floor(centre - 0.5f));
    float best = kTurnMost;
    float3 found = carried;
    for (int tap = 0; tap < 4; ++tap) {
        const int2 from = corner + int2(tap & 1, tap >> 1);
        if (from.x < 0 || from.y < 0 || from.x >= int(width) || from.y >= int(height)) {
            continue;
        }
        const float4 before = g_guide_before.Load(int3(from, 0));
        if (before.a == 0.0f || before.g != guide.g || before.b != guide.b || abs(before.r - away) >= 0.02f * away + 1.0f) {
            continue;
        }
        const float3 n = rt_unpack_normal(before.a);
        const float like = dot(n, carried);
        if (like > best) {
            best = like;
            found = n;
        }
    }
    return best >= kTurnTold ? carried : found;
}

// How much the pixel's surface bulges (rt_bulge), the mean of its two ways on the screen, from its neighbours two pixels off.
float bulge_at(int2 pixel, float4 guide, uint width, uint height) {
    float sum = 0.0f;
    [unroll] for (int way = 0; way < 2; ++way) {
        const int2 by = way == 0 ? int2(2, 0) : int2(0, 2);
        const int2 a = max(pixel - by, int2(0, 0)), b = min(pixel + by, int2(width, height) - 1);
        const float4 at_a = g_guide.Load(int3(a, 0)), at_b = g_guide.Load(int3(b, 0));
        if (rt_same_surface_now(guide, at_a) && rt_same_surface_now(guide, at_b)) {
            sum += rt_bulge(rt_eye_ray(g_ray, float2(b) + 0.5f) * at_b.r - rt_eye_ray(g_ray, float2(a) + 0.5f) * at_a.r,
                            rt_unoct(g_normals.Load(int3(b, 0)).rg) - rt_unoct(g_normals.Load(int3(a, 0)).rg));
        }
    }
    return 0.5f * sum;
}

// The frame before's average about `centre` (a pixel's middle there), and its n, from the taps that showed the same
// surface: their weight (0: none).
float history_at(float2 centre, float4 guide, float away, float3 normal_before, uint width, uint height, out float3 value,
                 out float3 count) {  // n, the short average
    value = float3(0.0f, 0.0f, 0.0f);
    count = float3(0.0f, 0.0f, 0.0f);
    const float2 at = centre - 0.5f;
    const float2 corner = floor(at);
    const float2 part = at - corner;
    float weight = 0.0f;
    for (int tap = 0; tap < 4; ++tap) {
        const int2 offset = int2(tap & 1, tap >> 1);
        const int2 from = int2(corner) + offset;
        if (from.x < 0 || from.y < 0 || from.x >= int(width) || from.y >= int(height)) {
            continue;
        }
        const float4 before = g_guide_before.Load(int3(from, 0));
        const float4 history = g_history.Load(int3(from, 0));
        if (!same_surface(guide, before, away, normal_before) || history.a == 0.0f) {
            continue;
        }
        const float w = (offset.x != 0 ? part.x : 1.0f - part.x) * (offset.y != 0 ? part.y : 1.0f - part.y);
        value += history.rgb * w;
        count += g_frames_before.Load(int3(from, 0)).rgb * w;
        weight += w;
    }
    if (weight > 0.0f) {
        value /= weight;
        count /= weight;
    }
    return weight;
}

// The five by five about each pixel, read from the group's tile: its 8 x 8 pixels and two around (12 x 12, each at the
// picture's edge clamped as the taps are), each neighbour's object, normal and ray read and its normal unpacked once for
// the group, not by each of the 25 pixels whose taps it is; a group none of whose pixels has a reflection reads none. The
// same values summed in the same order: the direct reads' result bit for bit.
static const int kTile = 12;
groupshared float2 s_slot[kTile * kTile];    // the object's slot (the guide's g, b)
groupshared float3 s_normal[kTile * kTile];  // its normal unpacked; 0 where no surface
groupshared float4 s_raw[kTile * kTile];     // g_raw there
groupshared uint s_any;                      // a pixel of the group reflects

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_out.GetDimensions(width, height);
    const bool inside = id.x < width && id.y < height;
    const int2 pixel = int2(min(id.xy, uint2(width, height) - 1u));
    const float4 raw = g_raw.Load(int3(pixel, 0));
    const float4 guide = g_guide.Load(int3(pixel, 0));
    if (flat == 0u) {
        s_any = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    if (inside && raw.a != 0.0f && guide.a != 0.0f) {
        s_any = 1u;  // any writer: the same value
    }
    GroupMemoryBarrierWithGroupSync();
    if (s_any != 0u) {
        const int2 origin = int2(group.xy) * 8 - 2;
        for (int e = int(flat); e < kTile * kTile; e += 64) {
            const int2 at = clamp(origin + int2(e % kTile, e / kTile), int2(0, 0), int2(width, height) - 1);
            const float4 near = g_guide.Load(int3(at, 0));
            s_slot[e] = near.gb;
            s_normal[e] = near.a != 0.0f ? rt_unpack_normal(near.a) : float3(0.0f, 0.0f, 0.0f);
            s_raw[e] = g_raw.Load(int3(at, 0));
        }
        GroupMemoryBarrierWithGroupSync();  // s_any is the whole group's: every thread or none comes here
    }
    if (!inside) {
        return;
    }
    if (raw.a == 0.0f || guide.a == 0.0f) {
        g_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        g_moved[id.xy] = 0.0f;
        g_frames[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    // What this frame's rays saw around the pixel on the same object.
    float3 first = float3(0.0f, 0.0f, 0.0f);
    float taps = 0.0f, length_sum = 0.0f, lum_first = 0.0f, lum_square = 0.0f;
    const float3 normal = rt_unpack_normal(guide.a);
    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            const int e = (int(local.y) + 2 + y) * kTile + int(local.x) + 2 + x;
            const float4 value = s_raw[e];
            const float3 near_normal = s_normal[e];
            // rt_same_surface_now: a surface, the same object, facing the same way.
            if (value.a > 0.0f && dot(near_normal, near_normal) != 0.0f && s_slot[e].x == guide.g && s_slot[e].y == guide.b &&
                dot(near_normal, normal) >= kRtSameFacing) {
                const float lum = dot(value.rgb, kLum);
                first += value.rgb;
                lum_first += lum;
                lum_square += lum * lum;
                length_sum += value.a;
                taps += 1.0f;
            }
        }
    }
    const float roughness = rt_lobe_rough(pixel, g_material.Load(int3(pixel, 0)).r);
    const float frames = lerp(8.0f, 32.0f, saturate((roughness - 0.05f) / 0.25f)) * fb_history_scale();
    const bool traced = raw.a > 0.0f;
    const float ray_length = traced ? raw.a : taps > 0.0f ? length_sum / taps : 1000.0f;
    // The history of the surface's point and of the mirror image's.
    float3 history = float3(0.0f, 0.0f, 0.0f), kept = float3(0.0f, 0.0f, 0.0f);  // kept: n, the short average
    float frames_now = frames;
    bool found = false;
    if (g_kept.z != 0u && (g_pass.w & 1u) != 0u) {
        float3 by_surface = float3(0.0f, 0.0f, 0.0f), by_image = float3(0.0f, 0.0f, 0.0f);
        float3 surface_kept = float3(0.0f, 0.0f, 0.0f), image_kept = float3(0.0f, 0.0f, 0.0f);
        float surface_weight = 0.0f, image_weight = 0.0f;
        float2 surface_centre = float2(-1.0e9f, -1.0e9f), image_centre = float2(-1.0e9f, -1.0e9f);
        const float4 motion = g_motion.Load(int3(pixel, 0));
        const float3x4 to_before = float3x4(g_before[0], g_before[1], g_before[2]);
        float3 normal_before = normalize(mul((float3x3)to_before, normal));
        const float3 at = rt_eye_ray(g_ray, float2(pixel) + 0.5f) * guide.r;
        float3 was_at = mul(to_before, float4(at, 1.0f));  // where the surface stood, had it stood with the world
        bool moves = false;                                // it moves by itself
        if (motion.z > 0.0f) {
            surface_centre = float2(pixel) + 0.5f + motion.xy;
            const float3 stood = rt_eye_ray(g_ray_before, surface_centre) * motion.z;
            moves = distance(stood, was_at) > 0.001f * motion.z + 0.1f;
            if (moves) {
                was_at = stood;
                normal_before = normal_then(surface_centre, guide, motion.z, normal_before, width, height);
            }
            surface_weight = history_at(surface_centre, guide, motion.z, normal_before, width, height, by_surface, surface_kept);
        }
        // The mirror image's point: the surface's, carried on along the view by the ray's length.
        const float bulge = bulge_at(pixel, guide, width, height), met = min(ray_length, 1000000.0f);
        const float image_away = rt_image_distance(met, bulge);
        const float3 view = normalize(at);
        const float3 was = moves ? rt_mirrored(mul(to_before, float4(at + reflect(view, normal) * met, 1.0f)), was_at, normal_before, bulge)
                                 : mul(to_before, float4(at + view * image_away, 1.0f));
        // Where the frame before's eye saw the image, the surface stood on this pixel's plane (its point and normal
        // there): that depth is what a tap there must show (a planar mirror's; a curved one's within the test's 2 %).
        const float facing = dot(was, normal_before);
        const float along = facing < 0.0f ? dot(was_at, normal_before) / facing : 0.0f;
        if (-was.z > 1e-3f && along > 0.0f) {
            const float2 centre = float2((was.x / -was.z - g_ray_before.y) / g_ray_before.x, (was.y / -was.z - g_ray_before.w) / g_ray_before.z);
            if (all(centre > -1.0f) && centre.x < float(width) + 1.0f && centre.y < float(height) + 1.0f) {
                image_centre = centre;
                image_weight = history_at(centre, guide, -was.z * along, normal_before, width, height, by_image, image_kept);
            }
        }
        // The parallax, pixels: how far the mirror image's place in the frame before is from the surface's.
        const float parallax = motion.z > 0.0f && image_centre.x > -1.0e8f ? length(image_centre - surface_centre) : 0.0f;
        const float lobe = rt_lobe_hides(roughness, length(at), image_away, abs(g_ray.x));
        bool take_surface = image_weight <= 0.01f;
        if (surface_weight > 0.01f && image_weight > 0.01f) {
            const float now_lum = lum_first / max(taps, 1.0f);
            take_surface = parallax <= lobe || abs(dot(by_surface, kLum) - now_lum) < abs(dot(by_image, kLum) - now_lum);
        }
        found = surface_weight > 0.01f || image_weight > 0.01f;
        if (found) {
            history = take_surface ? by_surface : by_image;
            kept = take_surface ? surface_kept : image_kept;
        }
        frames_now = rt_frames_moving(frames, parallax, lobe, kFramesMoving);
    }
    RtShort was_short;
    was_short.mean = kept.y;
    was_short.spread = kept.z;
    // The firefly guard (above): this pixel's ray against the light about it.
    float3 sample = raw.rgb;
    if (traced && roughness > kFireflyRough && taps >= 4.0f) {
        const float own = dot(raw.rgb, kLum);
        const float most = rt_outlier(rt_ray_light(lum_first - own, lum_square - own * own, was_short));
        if (own > most) {
            sample = raw.rgb * (most / own);
            first += sample - raw.rgb;  // the neighbourhood with the pixel's own ray as it is kept
            lum_first += most - own;
            lum_square += most * most - own * own;
        }
    }
    const float3 mean = first / max(taps, 1.0f);
    float another;  // how sure the light is another
    const RtShort about = rt_short(lum_first, lum_square, taps, was_short, found ? min(kept.x, min(kRtShortFrames * fb_history_scale(), frames_now)) : 0.0f, another);
    if ((g_more.z & 2048u) != 0u) {
        g_out[id.xy] = rt_finite(float4(sample, raw.a));
        g_moved[id.xy] = found && another > 0.5f && abs(about.mean - was_short.mean) > 0.25f ? 1.0f : 0.0f;
        g_frames[id.xy] = rt_finite(float4(traced ? min(kept.x + 1.0f, frames_now) : kept.x, about.mean, about.spread, 0.0f));
        return;
    }
    float3 now = traced ? sample : mean;
    float n = traced ? 1.0f : 0.0f;  // with no history: this frame's ray alone, or none (the neighbours' mean)
    float moved = 0.0f;
    if (found) {
        const float3 held = taps > 0.0f ? rt_hold(history, mean, about) : history;
        if (traced) {
            n = min(rt_revalidated(kept.x) + 1.0f, rt_moved_frames(frames_now, another, fb_history_scale()));
            now = lerp(held, sample, 1.0f / n);
        } else {
            now = held;
            n = kept.x;  // no new sample
        }
        moved = abs(dot(now, kLum) - dot(history, kLum)) > 0.25f ? 1.0f : 0.0f;  // the averages', the history before it is held
    }
    if (!traced && !found && !(taps > 0.0f)) {
        g_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);  // nothing seen near yet
        g_moved[id.xy] = 0.0f;
        g_frames[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    g_out[id.xy] = rt_finite(float4(now, ray_length));
    g_moved[id.xy] = rt_finite(moved);
    g_frames[id.xy] = rt_finite(float4(n, about.mean, about.spread, 0.0f));
}
