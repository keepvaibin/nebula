// SPDX-License-Identifier: GPL-3.0-only
// The world's radiance cache's three passes (rt_sharc.hlsli), RtShader SharcClear, SharcUpdate, SharcResolve:
//   sharc_clear   every slot and cell to 0: on a new stage (g_sharc.x changed) and when the cache is made. One thread a
//                 slot, kSharcCells / 64 groups.
//   sharc_update  rays from the eye, one pixel in g_sharc.z by g_sharc.z (a pixel of the block chosen anew each
//                 frame), each a path of up to kSharcBounces surfaces; every static surface on it is given what came to
//                 it from the next one (its indirect light), and the last reads the cache itself, so the cache holds
//                 many bounces over time. Pass constants: g_pass.w the shading frame's first byte in t4.
//   sharc_resolve each cell's mean held to g_sharc.w samples (a new sample weighs 1 / min(samples, 32)), and a cell no
//                 sample reached for kSharcStaleSeconds of a moving view let go (g_sharc.y bit 2). One thread a slot.
// Bindings: the cache in write use (u10 the keys, u11 the cells); sharc_update reads the scene as the bounce passes do.
#define NEBULA_RT_SHARC 1
#define NEBULA_RT_SHARC_WRITE 1
#include "rt_shade.hlsli"
#include "rt_sharc.hlsli"

static const uint kSharcBounces = 3u;
static const float kSharcStaleSeconds = 1.0f;  // a cell no ray met for this long is let go (at 60 pictures a second, 60)

[numthreads(64, 1, 1)]
void sharc_clear(uint3 id : SV_DispatchThreadID) {
    if (id.x >= kSharcCells) {
        return;
    }
    g_sharc_hash_rw.Store2(id.x * 8u, uint2(0u, 0u));
    g_sharc_data_rw.Store4(id.x * 16u, uint4(0u, 0u, 0u, 0u));
}

[numthreads(64, 1, 1)]
void sharc_resolve(uint3 id : SV_DispatchThreadID) {
    if (id.x >= kSharcCells) {
        return;
    }
    const uint2 key = g_sharc_hash_rw.Load2(id.x * 8u);
    if (key.x == 0u) {
        return;
    }
    uint4 cell = g_sharc_data_rw.Load4(id.x * 16u);
    uint samples = cell.w & kSharcSampleBits;
    // g_sharc.y bit 2: the cells age this frame (the view moved, or the histories start again); while the eye holds
    // still (a paused game, a calibration picture held, a still camera) a cell no ray met keeps its light.
    const uint age = min((cell.w >> 16u) + ((g_sharc.y & 4u) != 0u ? 1u : 0u), 0xFFFFu);
    const uint stale = max(uint(kSharcStaleSeconds * 60.0f * rt_history_scale() + 0.5f), 1u);
    if (age > stale || samples == 0u) {
        g_sharc_hash_rw.Store2(id.x * 8u, uint2(0u, 0u));
        g_sharc_data_rw.Store4(id.x * 16u, uint4(0u, 0u, 0u, 0u));
        return;
    }
    const uint most = max(g_sharc.w, 1u);
    if (samples > most) {
        const float keep = float(most) / float(samples);
        cell.xyz = uint3(float3(cell.xyz) * keep + 0.5f);
        samples = most;
    }
    g_sharc_data_rw.Store4(id.x * 16u, uint4(cell.xyz, samples | (age << 16u)));
}

// What a surface of the path gives back along it (its diffuse light: no highlight, which the cell's mean of many
// directions cannot hold) with `o` its indirect light, and what of `o` it gives back (its albedo by its diffuse lobe).
float3 sharc_vertex(RtHit h, float3 o, inout uint seed, out float3 albedo) {
    albedo = float3(0.0f, 0.0f, 0.0f);
    if ((h.item_flags & kItemSky) != 0u) {
        return rt_sky_lighting(rt_dome_light(h));
    }
    const ShadeMaterial m = rt_hit_material(h, true);  // its albedo at most kShadeBaseMost (0.85): the bounces converge
    // A surface that only shows itself: its emission. A glowing solid body (a coin, a star, a Star Bit) is shaded whole,
    // its glow added, as rt_hit_radiance_with takes it (C8: by its emission alone the cache took no sun or sky off it).
    if (h.glows && !h.glow_body) {
        return m.emit;
    }
    const float facing = rt_hit_facing(h);
    const float3 v = facing > 0.0f ? rt_hit_sun(h, false, float2(0.0f, 0.0f)) : float3(0.0f, 0.0f, 0.0f);
    const float3 d = rt_grid_light(h.at, h.ns, h.glow_body ? h.slot : 0xFFFFFFFFu, true, seed);  // shadowed: no lamp through the ground
    const ShadeLobes lobes = shade_lobes(m, max(dot(h.ns, h.view), kShadeNvLeast));
    albedo = lobes.diffuse;
    const RtItemLight own = rt_item_light(g_at.x + h.item * kItemBytes);
    // `o` by the draw's own ambient (rt_item_sky), as every other hit takes it (rt_hit_radiance_with); a lighting hit,
    // no floor (rt_ambient_floor).
    return lobes.diffuse * (rt_own_sun(own, rt_sun_facing(facing) * own.sun) * v + d + rt_item_sky(own, o, rt_sky_mean(), rt_hit_open(o))) + m.emit;
}

[numthreads(8, 8, 1)]
void sharc_update(uint3 id : SV_DispatchThreadID) {
    if ((g_sharc.y & 3u) != 3u) {
        return;
    }
    const uint stride = max(g_sharc.z, 1u);
    uint seed = rt_seed(id.xy, g_more.y, 61u);
    const uint2 within = uint2(rt_random2(seed) * float(stride)) % stride;
    const float2 pixel = float2(id.xy * stride + within);
    if (pixel.x >= g_viewport.z || pixel.y >= g_viewport.w) {
        return;
    }
    rt_shade_begin(g_pass.w);
    float3 from = float3(0.0f, 0.0f, 0.0f);
    float3 dir = normalize(rt_eye_ray(g_ray, g_viewport.xy + pixel + 0.5f));
    // The path's surfaces, from the eye on.
    float3 at[kSharcBounces];
    float3 normal[kSharcBounces];
    float3 own[kSharcBounces];     // what each gives back of its own light (its direct light, its glow)
    float3 albedo[kSharcBounces];  // what each gives back of the light that comes to it
    bool keeps[kSharcBounces];     // a static surface: the cache keeps its light
    uint surfaces = 0u;
    float3 last = float3(0.0f, 0.0f, 0.0f);  // what comes to the last surface (the sky's, or the cache's)
    [loop] for (uint k = 0u; k < kSharcBounces; ++k) {
        uint item, triangle_;
        float2 where_;
        float far_;
        const uint met = k == 0u ? (rt_closest(from, dir, kDomeReach, kMaskSolid | kMaskCutout | kMaskGlow, item, triangle_, where_, far_) ? 2u : 0u)
                                 : rt_gather(from, dir, item, triangle_, where_, far_);
        if (met == 0u) {
            last = rt_sky_mean();
            break;
        }
        RtHit h;
        rt_hit_read(item, triangle_, where_, far_, from, dir, 0.05f, h);
        if (met == 1u || (h.item_flags & kItemSky) != 0u) {
            last = rt_sky_lighting(rt_dome_light(h));
            break;
        }
        float3 a;
        own[k] = sharc_vertex(h, float3(0.0f, 0.0f, 0.0f), seed, a);
        albedo[k] = a;
        at[k] = h.at;
        normal[k] = h.ns;
        keeps[k] = (h.item_flags & kItemDynamic) == 0u && !h.glows;
        surfaces = k + 1u;
        if (k + 1u == kSharcBounces) {
            float3 cached;
            last = rt_sharc_find(h.at, h.ns, seed, cached) ? cached : rt_sky_about(h.ns);
            break;
        }
        from = rt_off(h.at, h.ng);
        dir = rt_cosine(h.ns, rt_random2(seed));
    }
    // Back from the last surface: what comes to each is what the next gives back (cosine-sampled: the ray's light is
    // the surface's indirect light as the shading takes it).
    float3 coming = last;
    [loop] for (int j = int(surfaces) - 1; j >= 0; --j) {
        if (keeps[j]) {
            rt_sharc_add(at[j], normal[j], coming, seed);
        }
        coming = own[j] + albedo[j] * coming;
    }
}
