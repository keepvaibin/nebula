// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The world's radiance cache's three passes (rt_sharc.hlsli), RtShader SharcClear, SharcUpdate, SharcResolve:
//   sharc_clear   every slot and cell to 0: on a new stage (g_sharc.x changed) and when the cache is made. One thread a
//                 slot, kSharcCells / 64 groups.
//   sharc_update  paths from what the eye sees (the visibility buffer's, no ray), one pixel in g_sharc.z by g_sharc.z (a pixel of the block chosen anew each
//                 frame), each a path of up to kSharcBounces surfaces; every static surface on it is given what came to
//                 it from the next one (its indirect light), and the last reads the cache itself, so the cache holds
//                 many bounces over time. The sun and the lamps on the first of them are what the screen's own passes found at that pixel this very
//                 frame. Pass constants: g_pass.z bit 0 the sun as traced is there (t9), 1 the lamps' light (t10); w the shading frame's first byte in t4.
//   sharc_resolve each cell's mean held to g_sharc.w samples (a new sample weighs 1 / min(samples, 32) at 60 pictures a second), and a cell no
//                 sample reached for kSharcStaleFrames of a moving view let go (g_sharc.y bit 2). One thread a slot.
// Two tables, and no pass reads the one it writes (rt_walk.cpp binds them; t30, t31 read, u10, u11 written):
//   sharc_update  reads the table the frame before's update left, whole and at rest; its samples go into the table that
//                 frame's resolve wrote from it, which holds the same cells in the same slots.
//   sharc_resolve reads the table update just wrote and writes every slot of the other: what every later pass reads, the bounce and the reflections,
//                 which run before the update, in the next frame.
// Read from the table being added to, a cell's sums and its count were of different moments: up to twice its light.
// sharc_update reads the scene as the bounce passes do.
#define NEBULA_RT_SHARC 1
#define NEBULA_RT_SHARC_WRITE 1
#include "rt_shade.hlsli"
#include "rt_sharc.hlsli"

Texture2D<float4> g_sun_v : register(t9);   // this frame's V as traced (rt_sun.hlsl)
Texture2D<float4> g_lamps : register(t10);  // the lamps' light as traced (rt_lights.hlsl LightsRaw): under 0 in a, a pixel left out

static const uint kSharcBounces = 3u;
// A cell no ray met for this many frames is let go, for as long at a higher rate than 60 pictures a second. Never fewer: a cell is met by chance
// once in so many frames, whatever each took, and a limit that shrank with the frame rate let half the cache go at once wherever the rate fell.
static const uint kSharcStaleFrames = 60u;

[numthreads(64, 1, 1)]
void sharc_clear(uint3 id : SV_DispatchThreadID) {
    if (id.x >= kSharcCells) {
        return;
    }
    g_sharc_hash_rw.Store2(id.x * 8u, uint2(0u, 0u));
    g_sharc_data_rw.Store4(id.x * 16u, uint4(0u, 0u, 0u, 0u));
    g_sharc_data_rw.Store4((id.x + kSharcCells) * 16u, uint4(0u, 0u, 0u, 0u));
}

[numthreads(64, 1, 1)]
void sharc_resolve(uint3 id : SV_DispatchThreadID) {
    if (id.x >= kSharcCells) {
        return;
    }
    // Every slot is written: the table written to holds the frame before last's cells.
    const uint2 key = RT_SHARC_KEY_AT(id.x);
    const uint4 cell = RT_SHARC_CELL_AT(id.x);
    uint samples = cell.w & kSharcSampleBits;
    // g_sharc.y bit 2: the cells age this frame (the view moved, or the histories start again); while the eye holds
    // still (a paused game, a calibration picture held, a still camera) a cell no ray met keeps its light.
    const float rate = rt_history_scale();
    uint chance = rt_seed(uint2(id.x, id.x >> 16u), g_more.y, 71u);
    const bool older = (g_sharc.y & 4u) != 0u && rt_random(chance) * rate < 1.0f;  // (six bits hold an age: past 60 a second it grows by chance)
    const uint age = min((cell.w >> kSharcAgeAt) + (older ? 1u : 0u), 63u);
    uint2 kept_key = uint2(0u, 0u);
    uint4 kept = uint4(0u, 0u, 0u, 0u);
    uint3 direct = uint3(0u, 0u, 0u);
    if (key.x != 0u && samples != 0u && age <= kSharcStaleFrames) {
        const uint most = uint(max(float(g_sharc.w) * rate, 1.0f) + 0.5f);
        uint3 light = cell.xyz;
        direct = RT_SHARC_CELL_AT(id.x + kSharcCells).xyz;
        uint closed = cell.w >> kSharcClosedAt & kSharcClosedBits;
        if (samples > most) {
            light = uint3(float3(light) * (float(most) / float(samples)) + 0.5f);
            direct = uint3(float3(direct) * (float(most) / float(samples)) + 0.5f);
            // Rounded by chance: a rounding to the nearest held a count of so few steps where it stood.
            uint seed = rt_seed(uint2(id.x, id.x >> 16u), g_more.y, 67u);
            closed = uint(float(closed) * (float(most) / float(samples)) + rt_random(seed));
            samples = most;
        }
        kept_key = key;
        kept = uint4(light, samples | closed << kSharcClosedAt | age << kSharcAgeAt);
    }
    g_sharc_hash_rw.Store2(id.x * 8u, kept_key);
    g_sharc_data_rw.Store4(id.x * 16u, kept);
    g_sharc_data_rw.Store4((id.x + kSharcCells) * 16u, uint4(direct, 0u));
}

// What the screen's own passes found at the pixel this very frame of the sun (`sun`: V, a 1) and of the lamps (`lamps`, a 1); a 0: not known. The passes did not run
// (the path-traced reference's frames), or the pixel's face is turned from the sun, the path's surface not quite, and no ray was asked there (kSunUnasked).
struct SharcSeen {
    float4 sun, lamps;
};
SharcSeen sharc_seen(int2 px) {
    SharcSeen seen;
    seen.sun = (g_pass.z & 1u) != 0u && rt_sun_traced() ? g_sun_v.Load(int3(px, 0)) : float4(0.0f, 0.0f, 0.0f, kSunUnasked);
    seen.sun = float4(saturate(seen.sun.rgb), seen.sun.a != kSunUnasked ? 1.0f : 0.0f);
    seen.lamps = (g_pass.z & 2u) != 0u ? g_lamps.Load(int3(px, 0)) : float4(0.0f, 0.0f, 0.0f, -1.0f);
    seen.lamps.a = seen.lamps.a >= 0.0f ? 1.0f : 0.0f;
    return seen;
}

// What a surface of the path gives back along it of its direct light (`direct`, as it arrives) and its own, and `albedo`, what it gives back of the
// light from every side: the closure's sum over all its shares (pbr_gather), its mirrors' by the light that reaches it, for
// the cell's mean of many directions holds no highlight's place. A metal that gave back its diffuse light alone, none, stood
// black in every bounce. Of the `first`, the one the eye sees, `direct` alone: what it gives back goes to the eye and to no cell. A ray
// asks for what `seen` does not know.
float3 sharc_vertex(RtHit h, bool first, SharcSeen seen, inout uint seed, out float3 albedo, out float3 direct) {
    const float3 none = float3(0.0f, 0.0f, 0.0f);
    albedo = direct = none;
    if ((h.item_flags & kItemSky) != 0u) {
        return rt_sky_lighting(rt_dome_light(h));
    }
    // A surface that only shows itself: its emission. A glowing solid body (a coin, a star, a Star Bit) is shaded whole,
    // its glow added, as rt_hit_radiance_with takes it (C8: by its emission alone the cache took no sun or sky off it).
    if (h.glows && !h.glow_body) {
        return rt_hit_emission(h, true);
    }
    const float3 sun_way = rt_sun_about(h.ns);
    const float turned = dot(h.ns, sun_way);
    float3 v = seen.sun.rgb;
    [branch] if (!(seen.sun.a > 0.0f)) {
        v = (first ? turned : rt_hit_facing(h)) > 0.0f ? rt_hit_sun(h, false, rt_body_wide(g_sun.w) ? rt_random2(seed) : float2(0.0f, 0.0f)) : none;
    }
    const float3 sun = rt_sun_light() * v * rt_hit_sun_soft(h, sun_way);
    float3 d = seen.lamps.rgb;
    [branch] if (!(seen.lamps.a > 0.0f)) {
        d = rt_grid_light(h.at, h.ns, rt_hit_self(h), true, seed);  // shadowed: no lamp through the ground
    }
    const float3 front = sun * max(turned, 0.0f) + d, behind = sun * max(-turned, 0.0f);
    direct = front;
    if (first) {
        return none;
    }
    const PbrSurface s = rt_hit_surface(h, true);
    const PbrLook look = rt_item_look(g_at.x + h.item * kItemBytes, s, dot(h.ns, h.view), h.thickness, h.bend);
    const float3 white = float3(1.0f, 1.0f, 1.0f);
    albedo = pbr_gather(s, look, white, white, white, white, white, none) - s.emission;
    return pbr_gather(s, look, front, behind, front, front, none, none);
}

// What the eye's ray through the pixel meets first: the item and triangle the visibility buffer names there, met by the ray where it crosses
// that triangle's plane. False where it names none (the sky).
bool sharc_first(int2 px, float3 dir, out uint item, out uint triangle_, out float2 where_, out float far_) {
    const uint2 named = g_item_map.Load(int3(px, 0));
    item = named.x - 1u;
    triangle_ = named.y;
    where_ = float2(0.0f, 0.0f);
    far_ = 0.0f;
    if (named.x == 0u || triangle_ == 0xFFFFFFFFu) {
        return false;
    }
    const uint at = g_at.x + item * kItemBytes;
    float3 place[3];
    if (!triangle_corners_eye(RT_WIDE(g_items, at), RT_WIDE(g_items, at + 16u), g_items.Load(at + 40u), triangle_, place)) {
        return false;
    }
    const float3 across = cross(place[1] - place[0], place[2] - place[0]);
    const float slant = dot(across, dir);
    far_ = abs(slant) > 1e-12f ? dot(across, place[0]) / slant : 0.0f;
    if (!(far_ > 0.0f)) {
        return false;
    }
    // Within the triangle: a pixel's middle may lie just past an edge the raster's grid took it inside of.
    float3 weight = max(triangle_weights(place, dir * far_), 0.0f);
    weight /= max(weight.x + weight.y + weight.z, 1e-6f);
    where_ = weight.yz;
    return true;
}

[numthreads(8, 8, 1)]
void sharc_update(uint3 id : SV_DispatchThreadID) {
    if ((g_sharc.y & 3u) != 3u) {
        return;
    }
    const uint stride = max(g_sharc.z, 1u);
    uint seed = rt_seed(id.xy, g_more.y, 61u);
    const uint2 within = uint2(rt_random2(seed) * float(stride)) % stride;
    uint2 lit = id.xy * stride + within;
    // (Of two pixels side by side the lamps' checkerboard lights one: that one.)
    lit.x ^= (g_pass.z & 2u) != 0u && g_lamps.Load(int3(int2(g_viewport.xy) + int2(lit), 0)).a < 0.0f ? 1u : 0u;
    const float2 pixel = float2(lit);
    if (pixel.x >= g_viewport.z || pixel.y >= g_viewport.w) {
        return;
    }
    rt_shade_begin(g_pass.w);
    float3 from = float3(0.0f, 0.0f, 0.0f);
    float3 dir = normalize(rt_eye_ray(g_ray, g_viewport.xy + pixel + 0.5f));
    // The path's surfaces, from the eye on.
    float3 at[kSharcBounces];
    float3 normal[kSharcBounces];
    float3 own[kSharcBounces];     // what each but the first gives back of its own light (its direct light, its glow): the first's goes to the eye
    float3 albedo[kSharcBounces];  // and of the light that comes to it
    float3 direct[kSharcBounces];  // the sun's and the lamps' light on each
    bool keeps[kSharcBounces];     // a static surface: the cache keeps its light
    float3 room[kSharcBounces];    // what a closed room's own light brings each along its way on (rt_room_light)
    bool left = false;             // the last way on met the sky
    uint surfaces = 0u;
    float3 last = float3(0.0f, 0.0f, 0.0f);  // what comes to the last surface (the sky's, or the cache's)
    [loop] for (uint k = 0u; k < kSharcBounces; ++k) {
        uint item, triangle_;
        float2 where_;
        float far_;
        uint met;
        [branch] if (k == 0u) {
            met = sharc_first(int2(g_viewport.xy + pixel), dir, item, triangle_, where_, far_) ? 2u : 0u;
        } else {
            met = rt_gather(from, dir, item, triangle_, where_, far_);
        }
        if (met == 0u) {
            last = rt_sky_mean();
            left = true;
            break;
        }
        if (met == kGatherSky) {
            last = rt_sky_lighting(rt_sky_light(dir));
            left = true;
            break;
        }
        RtHit h;
        rt_hit_read(item, triangle_, where_, far_, from, dir, 0.05f, h);
        if (met == 1u || (h.item_flags & kItemSky) != 0u) {
            last = rt_sky_lighting(rt_dome_light(h));
            left = true;
            break;
        }
        at[k] = h.at;
        normal[k] = h.ns;
        keeps[k] = (h.item_flags & kItemDynamic) == 0u && !h.glows;
        own[k] = albedo[k] = direct[k] = float3(0.0f, 0.0f, 0.0f);
        [branch] if (k != 0u || keeps[k]) {
            SharcSeen seen = (SharcSeen)0;
            if (k == 0u) {
                seen = sharc_seen(int2(g_viewport.xy + pixel));
            }
            float3 a, d;
            own[k] = sharc_vertex(h, k == 0u, seen, seed, a, d);
            albedo[k] = a;
            direct[k] = d;
        }
        surfaces = k + 1u;
        room[k] = float3(0.0f, 0.0f, 0.0f);
        [branch] if (k != 0u && rt_room_lit()) {
            float3 ignored;
            [branch] if (!rt_sharc_find(h.at, h.ns, seed, ignored)) {  // a thing that moves has no cell: as closed as the place before it
                rt_sharc_find(at[k - 1u], normal[k - 1u], seed, ignored);
            }
            room[k - 1u] = rt_room_light(dir, far_, s_sharc_closed);
        }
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
        coming += room[j];
        // (Not where the path was cut short: nothing is known there of the way on, and what comes is the cell's own light or a guess.)
        const bool goes_on = j + 1 < int(surfaces);
        if (keeps[j] && (goes_on || left)) {
            rt_sharc_add(at[j], normal[j], coming, goes_on ? 1.0f : 0.0f, direct[j], seed);
        }
        coming = own[j] + albedo[j] * coming;
    }
}
