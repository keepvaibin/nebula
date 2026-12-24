// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The sky and bounce light: I, the cosine-weighted mean of the radiance a surface sees over its half of the world, in
// light units (irradiance / pi: what a white Lambert surface shows under it). Open sky gives the lighting sky's mean
// (rt_sky_lighting: the stage's ambient by the dome's pattern); a crevice sees dark surfaces and falls (contact shadow,
// grounding); a sunlit wall beside it lifts it in the wall's colour (bounce light); a lava sea below lifts it in orange.
// What a hit sends is the shared model's (rt_hit_radiance: shade_core.hlsli), as on screen.
//
// Every pixel its own ray, or on the levels the walk halves (g_pass.z bit 3) every other pixel of a checkerboard that turns each frame
// ((x ^ y ^ frame) & 1), the ones left out marked (a -1) and filled by the denoiser's first pass from the four beside them. A picture whose half is still a
// whole 2560 x 1440 or more (native 4K) has a ray at one pixel in four (g_pass.z bit 5): (x + 2 y) & 3 is the frame's, so each of the other
// three has one that has a ray right beside it.
// This pass lights what those rays met. They are cast before it by a pass of their own (rt_indirect_trace.hlsl) and come in the order rt_hit_order.hlsl
// put them in: each thread takes a ray of its square of 32 x 32, so a group of threads reads one material (rt_hit_record.hlsli). Low has no
// bounce and none of this (rt_indirect_sky.hlsl). Modes (g_pass.y, from rt_quality):
//   1 Medium: one ray within kIndirectReach, the hit shaded (rt_hit_radiance: the sun traced from it), ReSTIR GI
//     (Ouyang et al. 2021, "ReSTIR GI: Path Resampling for Real-Time Path Tracing"): the frame before's reservoir of
//     the same surface (M up to 20) and one neighbour's within 24 pixels, each sharing with this frame's ray by
//     what the two could have drawn and can see (rt_indirect_reuse.hlsli: a ray from here to theirs, one from there to
//     ours); every third of a pixel's rays goes to its own kept sample, whose light is taken anew (gi_again);
//     what the screen showed at the hit where it did (more than one bounce over time), else its cell of the light cache;
//   2 High: the same with the lamps' light shadowed at the hits neither knows.
// A reservoir's M is a time as every memory's (rt_lasts): as many rays as fall in a third of a second.
// Writes I raw (rgb the light, a the kept sample's way from the surface, kNoOccluder where nothing stands there), and the reservoirs: the
// sample's place (float bits, eye space of this frame) with its normal and M in Rgba32ui, its radiance and W in Rgba16f.
// Pass constants: g_pass.y the mode; g_pass.z bit 0 the frame before's reservoirs count, bit 1 the light on what the frame before
// showed (t15: the lamps' and the bounce's in one: the denoiser's short memory, DiffuseFast, or LightSeen where another follows) is there to read at hits, bit 2 the host reads the dome's and the hits' counts
// (rt_dome_read), bit 4 this frame's sun as traced is there (t17), bits 3 and 5 and the values as rt_indirect_ray.hlsli has them; g_pass.w the shading
// frame's first byte in t4.
#define NEBULA_RT_SHARC 1
#include "rt_shade.hlsli"
#include "rt_sharc.hlsli"
#include "rt_indirect_ray.hlsli"

Texture2D<float4> g_lately_before : register(t15);  // the light on what the frame before showed, as it is lately (g_pass.z bit 1)
Texture2D<float4> g_sun_v : register(t17);  // this frame's V as traced, where g_pass.z bit 4 says a pass wrote it
Texture2D<uint4> g_hits : register(t18);     // what each thread's ray met first (rt_indirect_trace.hlsl)
Texture2D<uint> g_order : register(t19);     // the ray each thread takes (rt_hit_order.hlsl)
RT_FORMAT(rgba32ui) RWTexture2D<uint4> g_reservoirs : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_weights : register(u1);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_raw : register(u2);

static const uint kModeMedium = 1u, kModeHigh = 2u;
static const float kReuseRadius = 24.0f;    // pixels
static const float kMostWeight = 60000.0f;  // W in a half float

uint gi_pack(float3 n, float m) {
    const float2 o = saturate(rt_oct(n) * 0.5f + 0.5f);
    return uint(o.x * 4095.0f + 0.5f) | uint(o.y * 4095.0f + 0.5f) << 12u | uint(clamp(m, 0.0f, 255.0f)) << 24u;
}

// Whether something solid stands between the ray's origin and a sample (short of the sample itself).
bool gi_hidden(float3 origin, float3 sample_at) {
    const float3 to = sample_at - origin;
    const float far_ = length(to);
    const float3 way = to / max(far_, 1e-4f);
    const float reach = min(far_, kIndirectReach) - max(0.002f * far_, 1.0f);
    uint met;
    return reach > 1.0f && blocked(origin, way, reach, kMaskSeen, true, met);
}

// Whether a sample is in sight of a surface at `at` (eye space, normal `n`), as the ray that could have drawn it starts.
bool gi_sees(float3 at, float3 n, float3 sample_at) {
    const float away = length(at);
    return dot(n, sample_at - at) > 0.0f && !gi_hidden(at + n * max(0.003f * away, 0.5f), sample_at);
}

void write_nothing(uint2 pixel, float way) {
    g_reservoirs[pixel] = uint4(0u, 0u, 0u, 0u);
    g_weights[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    g_raw[pixel] = float4(1.0f, 1.0f, 1.0f, way);
}

// A pixel the checkerboard leaves out: the frame before's reservoir of its point is kept for the next, as it was.
void left_out(int2 pixel, int2 size) {
    uint4 bits = uint4(0u, 0u, 0u, 0u);
    float4 weights = float4(0.0f, 0.0f, 0.0f, 0.0f);
    const float4 guide = g_guide.Load(int3(pixel, 0)), motion = g_motion.Load(int3(pixel, 0));
    if ((g_pass.z & 1u) != 0u && guide.a != 0.0f && motion.z > 0.0f) {
        const int2 at = int2(floor(float2(pixel) + 0.5f + motion.xy));
        if (all(at >= 0) && all(at < size)) {
            const float4 was = g_guide_before.Load(int3(at, 0));
            const float3x4 now_from_before = float3x4(g_pass_value[0], g_pass_value[1], g_pass_value[2]);
            if (was.a != 0.0f && was.g == guide.g && was.b == guide.b && abs(was.r - motion.z) < 0.02f * motion.z + 1.0f) {
                GiReservoir r = gi_load(at, now_from_before);
                float3 drawn = gi_drawn_from(at, was.r, now_from_before);
                const float3 along = gi_goes(pixel, guide.r, motion, now_from_before) * gi_along(r.at, drawn);
                r.at += along;
                drawn += along;
                // Its weight goes with it to where this pixel stands: the next frame takes it for this one's.
                const float moved = gi_jacobian(r.at, r.n, gi_stands(pixel, guide.r), drawn);
                r.w *= moved;
                if (r.m > 0.0f && moved > 0.0f) {
                    bits = uint4(asuint(gi_place_kept(r.at)), gi_pack(rt_safe_normalize(r.n, float3(0.0f, 0.0f, 1.0f)), r.m));
                    weights = float4(r.light, r.w);
                }
            }
        }
    }
    g_reservoirs[uint2(pixel)] = bits;
    g_weights[uint2(pixel)] = rt_finite(weights);
    g_raw[uint2(pixel)] = float4(0.0f, 0.0f, 0.0f, -1.0f);
}

void indirect_at(int2 pixel, int2 size, RtRayHit hit) {
    const uint2 id = uint2(pixel);
    if (hit.kind == kRayNone) {
        write_nothing(id, -1.0f);  // the sky, or a surface that shows itself: takes no light, and none beside it may read one here
        return;
    }
    rt_shade_begin(g_pass.w);
    const uint mode = g_pass.y, every = gi_every(), slice_frame = gi_slice();
    const bool reuses = (g_pass.z & 1u) != 0u;
    const GiRay ray = gi_ray(pixel, size, reuses);
    const float4 guide = ray.guide, motion = ray.motion;
    const RtSurface s = ray.s;
    const float3 n = ray.n, x = ray.x, from = ray.from, dir = ray.dir;
    const float3x4 now_from_before = ray.now_from_before;
    const bool stands = ray.stands, again = ray.again;
    uint seed = rt_seed(id, g_more.y, 29u);

    // The new sample: what the ray meets, and the radiance it sends back along the ray. `steady`: no part of that is one of many drawn by chance.
    GiReservoir fresh;
    bool steady = true;
    {
        // (As rt_gather tells it: 2 a thing, 1 the dome, kGatherSky the sky's picture, 0 nothing at all.)
        const uint met = hit.kind == kRayThing ? 2u : hit.kind == kRayDome ? 1u : rt_sky_drawn() ? kGatherSky : 0u;
        const float far_ = hit.far_;
        fresh.m = 1.0f;
        fresh.w = 0.0f;
        fresh.n = -dir;
        // Nothing solid within the reach, where a glowing surface stands past it (g_more.z kRtFarGlow: an area light
        // whose bound reaches past it, the Lava Reactor's lava sun): the ray looks on to kRtFarAway, and a glowing
        // surface met there gives its own light in place of the sky's (the dome is the backdrop behind it). By the
        // reach alone the rock faces turned to that lava took the black of space.
        // Both hits are read by one rt_hit_read, a look a turn ([loop]: the pass holds one copy of the read, not two):
        // look 0 the far glowing surface (when the far ray met one), look 1 the gathered hit. A far hit that does not
        // glow falls back to the gathered one, as before.
        uint far_item = 0u, far_triangle = 0u;
        float2 far_where = float2(0.0f, 0.0f);
        float far_t = 0.0f;
        const float3 past = from + dir * kIndirectReach;
        const bool far_met = met != 2u && (g_more.z & kRtFarGlow) != 0u &&
                             rt_closest(past, dir, kRtFarAway - kIndirectReach, kMaskSeen, far_item, far_triangle, far_where, far_t);
        [loop] for (uint look = far_met ? 0u : 1u; look < 2u; ++look) {
            const bool far_look = look == 0u;
            if (!far_look && met == 0u) {
                fresh.at = gi_sky_at(from, dir, kIndirectReach);
                fresh.light = rt_sky_mean();  // nothing at all, no dome: the lighting sky's mean
                break;
            }
            if (!far_look && met == kGatherSky) {
                fresh.at = gi_sky_at(from, dir, kIndirectReach);
                fresh.light = rt_sky_lighting(rt_sky_light(dir));  // against the dome's mean: rt_count_dome_directions
                break;
            }
            RtHit h;
            rt_hit_read(far_look ? far_item : hit.item, far_look ? far_triangle : hit.triangle_, far_look ? far_where : hit.where_,
                        far_look ? far_t : far_, far_look ? past : from, dir, 0.05f, h);
            if (far_look) {
                if (h.glows || (h.item_flags & kRtItemArea) != 0u) {
                    fresh.at = h.at;
                    fresh.n = h.ng;
                    fresh.light = rt_hit_emission(h, true);
                    break;
                }
                continue;
            }
            fresh.at = met == 1u ? gi_sky_at(from, dir, kIndirectReach) : h.at;
            if (met == 1u || (h.item_flags & kItemSky) != 0u) {
                fresh.light = rt_sky_lighting(rt_dome_light(h));  // against the dome's mean: rt_count_dome_directions
            } else {
                fresh.n = h.ng;
                const uint options = kRtShadeSunRay | kRtShadeLighting | (mode == kModeHigh ? kRtShadeLightRay : 0u);
                // The light the hit takes: all of it, the lamps' too, where the screen showed that very surface (more than one
                // bounce over time); else the radiance cache's or the open sky's, with the grid's lamps.
                float3 o = rt_sky_about(h.ns);
                float3 known;
                float4 lately;
                int3 there;
                bool shown = false, celled = false, whole = false;  // `whole`: the sun and the lamps are in `d`
                float3 d = float3(0.0f, 0.0f, 0.0f);
                if ((g_pass.z & 2u) != 0u && rt_screen_cache_before(g_guide_before, g_lately_before, h, there, lately)) {
                    o = lately.rgb;  // (the short memory as it is: its grain is little beside one ray's of the half of the world)
                    shown = true;
                } else if (rt_sharc_find(h.at, h.ns, seed, known)) {
                    o = known;
                    celled = true;
                }
                // (Where it is known whole its mirror shows that light too.)
                s_rt_sun_seen = (g_pass.z & 16u) != 0u ? rt_sun_on_screen(g_guide, g_sun_v, h) : float4(0.0f, 0.0f, 0.0f, 0.0f);
                whole = !shown && rt_hit_direct_known(h, d);  // off the screen: what its cell of the cache holds
                steady = shown || whole;
                fresh.light = rt_hit_radiance_with(h, options | (shown ? kRtShadeMirrorGiven : 0u), o, shown || whole, d, seed);
                fresh.light = h.gold ? 0.0f.xxx : fresh.light;  // a coin gives back what it takes from the floor: no shade lay under it
                [branch] if (rt_room_lit()) {
                    // How closed the place met is; a thing that moves has no cell: as closed as the place the ray left.
                    [branch] if (shown) {
                        celled = rt_sharc_find(h.at, h.ns, seed, known);
                    }
                    [branch] if (!celled) {
                        rt_sharc_find(s.at, s.normal, seed, known);
                    }
                    fresh.light += rt_room_light(dir, far_, s_sharc_closed);
                }
            }
        }
        fresh.light = rt_radiance(fresh.light, kMostWeight);
        // High: what the water on the way lets through.
        if (mode == kModeHigh) {
            fresh.light *= rt_water_way(from, dir, met == 2u ? far_ : kIndirectReach);
        }
    }

    // The frame before's: its reservoir of the same surface, then a neighbour's near it (none in the developer's
    // view 7: the new sample and the frame before's alone).
    GiSum sums = gi_none();
    float3 given = fresh.light;
    if (reuses) {
        const uint neighbours = (g_more.z >> 16u & 7u) == 7u || again ? 0u : 1u;
        const float2 centre = stands ? ray.stood : float2(id) + 0.5f;
        const float3 goes = stands ? gi_goes(pixel, guide.r, motion, now_from_before) : float3(0.0f, 0.0f, 0.0f);
        [loop] for (uint k = stands ? 0u : 1u; k <= neighbours; ++k) {
            const bool own = k == 0u;
            float2 offset = float2(0.0f, 0.0f);
            if (!own) {
                const float2 u = rt_random2(seed);
                offset = sqrt(u.x) * kReuseRadius * float2(cos(2.0f * kRtPi * u.y), sin(2.0f * kRtPi * u.y));
            }
            int2 at = int2(floor(centre + offset));
            if (any(at < int2(0, 0)) || any(at >= size)) {
                continue;
            }
            float4 was;
            [branch] if (own) {
                at = gi_own_from(at, size, motion, was);
            } else {
                was = g_guide_before.Load(int3(at, 0));
            }
            GiOther o;
            if (!gi_other(at, was, own, guide, motion, x, n, s.away, goes, now_from_before, o)) {
                continue;
            }
            if (own && again) {
                fresh = gi_again(o, fresh, steady, x, n, gi_most(), given);
                continue;
            }
            o.sure = own && gi_sure(id.x, id.y, slice_frame, every);
            gi_add(sums, fresh, o, x, n, seed);
        }
    }

    // The estimate f W of each, f = L cos / pi and W = share / (lum(L) cos): (L / lum(L)) share / pi, the cosine cancelled rather than
    // divided out (a grazing sample's W alone can pass a float's range). Whole, a half float's range only: no
    // limit by the sky's light stands after it, which took a night stage's sunlit ground out of its bounce.
    float3 shown;
    const GiReservoir r = gi_end(sums, fresh, given, x, n, gi_most(), shown, seed);
    const bool lit = rt_lum(shown) > 0.0f;
    g_reservoirs[id] = uint4(asuint(gi_place_kept(r.at)), gi_pack(rt_safe_normalize(r.n, float3(0.0f, 0.0f, 1.0f)), rt_finite(r.m)));
    g_weights[id] = rt_finite(float4(r.light, min(rt_finite(r.w), kMostWeight)));
    g_raw[id] = rt_finite(float4(rt_radiance(shown, kMostWeight), lit ? min(length(r.at - x), kNoOccluder) : kNoOccluder));
}

[numthreads(8, 8, 1)]
void main(uint3 thread : SV_DispatchThreadID) {
    uint width, height;
    g_raw.GetDimensions(width, height);
    // The counts only while the host reads them (g_pass.z bit 2): a hold past its measuring walks keeps the means.
    if ((g_pass.z & 4u) != 0u && all(thread.xy < uint2(64u, 64u))) {
        rt_shade_begin(g_pass.w);
        rt_count_dome_directions(thread.xy);  // the dome's mean, the stage's, not the view's
    }
    const int2 size = int2(width, height);
    const uint2 ray = order_ray(thread.xy, g_order.Load(int3(thread.xy, 0)));  // the thread that cast it: gi_pixel, and the pixels left out beside it
    [loop] for (uint k = 1u; k < gi_every(); ++k) {
        const int2 other = gi_pixel(ray, k);
        if (all(other < size)) {
            left_out(other, size);
        }
    }
    const int2 pixel = gi_pixel(ray, 0u);
    if (all(pixel < size)) {
        indirect_at(pixel, size, rt_hit_unpack(g_hits.Load(int3(ray, 0))));
    }
}
