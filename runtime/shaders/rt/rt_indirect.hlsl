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
// three has one that has a ray right beside it. Modes (g_pass.y, from rt_quality):
//   0 Low: sky only: one ray within kSkyReach; a hit sends nothing, no texture read, no reservoir (traced ambient
//     occlusion in the sky's light, no bounce);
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
// (rt_dome_read), bit 3 half the pixels (the checkerboard: a thread a pair of pixels side by side), bit 5 a quarter (a thread four in a row); g_pass.w the shading
// frame's first byte in t4; g_pass_value[0..2] this frame's eye space from the frame before's (3x4 rows).
#define NEBULA_RT_SHARC 1
#include "rt_shade.hlsli"
#include "rt_sharc.hlsli"

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_motion : register(t11);
Texture2D<float4> g_material : register(t12);
Texture2D<uint4> g_reservoirs_before : register(t13);
Texture2D<float4> g_weights_before : register(t14);
Texture2D<float4> g_lately_before : register(t15);  // the light on what the frame before showed, as it is lately (g_pass.z bit 1)
Texture2D<float4> g_guide_before : register(t16);
Texture2D<float4> g_sun_v : register(t17);  // this frame's V as traced, where g_pass.z bit 4 says a pass wrote it
RT_FORMAT(rgba32ui) RWTexture2D<uint4> g_reservoirs : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_weights : register(u1);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_raw : register(u2);

static const uint kModeSky = 0u, kModeMedium = 1u, kModeHigh = 2u;
static const float kSkyReach = 800.0f;
static const float kMostM = 20.0f, kMostQuarterM = 14.0f;  // what the frame before's reservoir counts as at most, at 60 pictures a second
static const float kReuseRadius = 24.0f;    // pixels
static const float kMostWeight = 60000.0f;  // W in a half float

bool gi_sees(float3 at, float3 n, float3 sample_at);
#include "rt_indirect_reuse.hlsli"
#include "rt_history.hlsli"  // rt_shuffled
#include "rt_rr_motion.hlsli"  // rr_jitter_step
#include "rt_same_surface.hlsli"

uint gi_pack(float3 n, float m) {
    const float2 o = saturate(rt_oct(n) * 0.5f + 0.5f);
    return uint(o.x * 4095.0f + 0.5f) | uint(o.y * 4095.0f + 0.5f) << 12u | uint(clamp(m, 0.0f, 255.0f)) << 24u;
}

float gi_most() {
    return rt_lasts((g_pass.z & 32u) != 0u ? kMostQuarterM : kMostM, rt_history_scale());
}

GiReservoir gi_load(int2 at, float3x4 now_from_before) {
    const uint4 bits = g_reservoirs_before.Load(int3(at, 0));
    const float4 weights = g_weights_before.Load(int3(at, 0));
    GiReservoir r;
    r.at = mul(now_from_before, float4(asfloat(bits.xyz), 1.0f));
    r.n = normalize(mul((float3x3)now_from_before, rt_unoct(float2(bits.w & 4095u, bits.w >> 12u & 4095u) / 4095.0f * 2.0f - 1.0f)));
    r.m = min(float(bits.w >> 24u), gi_most());
    r.light = weights.rgb;
    r.w = weights.a;
    if (!rt_is_finite(r.at) || !rt_is_finite(r.light) || !rt_is_finite(r.w)) {
        r.m = 0.0f;
    }
    return r;
}

// Where a pixel's receiver stands, as the reservoirs count it: by the guide's distance (a half float), in the frame that draws a sample and in the
// one that reads it alike. Weighed from the depth's own place and read from the guide's, a quarter of a unit off, a sample a unit away was
// given a little too much in every frame; that fed itself, and a beach's creases filled with a light sixty thousand times too strong.
float3 gi_stands(int2 pixel, float away) {
    return rt_eye_ray(g_ray, float2(pixel) + 0.5f) * away;
}
// Where the receiver that drew the frame before's reservoir at `at` stood, moved into this frame.
float3 gi_drawn_from(int2 at, float away, float3x4 now_from_before) {
    return mul(now_from_before, float4(rt_eye_ray(g_ray_before, float2(at) + 0.5f) * away, 1.0f));
}

// How far a body that moves by itself went this frame at a pixel (gi_along's); nothing where only the eye moves.
float3 gi_goes(int2 pixel, float away, float4 motion, float3x4 now_from_before) {
    return rt_surface_moves(pixel, away, motion)
               ? gi_stands(pixel, away) - mul(now_from_before, float4(rt_eye_ray(g_ray_before, float2(pixel) + 0.5f + motion.xy) * motion.z, 1.0f))
               : float3(0.0f, 0.0f, 0.0f);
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

// One pixel in so many of a row has a ray in a frame (main).
uint gi_every() {
    return (g_pass.z & 32u) != 0u ? 4u : (g_pass.z & 8u) != 0u ? 2u : 1u;
}
// The pixel of the frame before whose reservoir is the pixel's own, `at` where its point stood, and that one's guide.
int2 gi_own_from(int2 at, int2 size, float4 motion, out float4 was) {
    was = g_guide_before.Load(int3(at, 0));
    // Raw signals: rt_shuffled. Not where the point is still (it has moved by less than a quarter of a pixel in the picture, the upscaler's jitter aside):
    // there the exchange is all that changes, and the other denoiser shows it as a shimmer.
    const bool still = all(abs(motion.xy - rr_jitter_step(g_ray, g_ray_before)) < 0.25f);
    [branch] if ((g_more.z & 2048u) != 0u && !still) {
        const int2 beside = clamp(rt_shuffled(at, rt_hash(g_more.y)), int2(0, 0), size - 1);
        const float4 other = g_guide_before.Load(int3(beside, 0));
        if (other.a != 0.0f && other.g == was.g && other.b == was.b &&
            rt_same_piece(dot(rt_unpack_normal(other.a), rt_unpack_normal(was.a)), was.r, other.r)) {
            at = beside;
            was = other;
        }
    }
    return at;
}
// The frame before's reservoir at `at`, whose guide is `was`, and the receiver that drew it, moved into this frame, facing as this one does: the pixel's own
// surface where the point stood (`own`), else in the receiver's plane. (Its own was drawn from a pixel's middle up to half a pixel off: it is moved
// as a neighbour's is.) False: another surface's.
bool gi_other(int2 at, float4 was, bool own, float4 guide, float4 motion, float3 x, float3 n, float away, float3 goes, float3x4 now_from_before, out GiOther o) {
    o.own = own;
    o.sure = false;
    o.at = gi_drawn_from(at, was.r, now_from_before);
    o.n = normalize(mul((float3x3)now_from_before, rt_unpack_normal(was.a)));
    o.r = gi_load(at, now_from_before);
    const bool same = own ? was.g == guide.g && was.b == guide.b && abs(was.r - motion.z) < 0.05f * motion.z + 2.0f
                          : abs(dot(n, o.at - x)) <= 0.05f * away + 2.0f;
    // (A neighbour goes along only as a part of the same moving thing: the floor beside a walking body stands.)
    const float3 along = own || (was.g == guide.g && was.b == guide.b) ? goes * gi_along(o.r.at, o.at) : float3(0.0f, 0.0f, 0.0f);
    o.r.at += along;
    o.at += along;
    return was.a != 0.0f && same && dot(n, o.n) >= 0.906f && o.r.m > 0.0f;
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
    if (g_pass.y != kModeSky && (g_pass.z & 1u) != 0u && guide.a != 0.0f && motion.z > 0.0f) {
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

void indirect_at(int2 pixel, int2 size) {
    const int3 here = int3(pixel, 0);
    const uint2 id = uint2(pixel);
    const float4 guide = g_guide.Load(here);
    if (guide.a == 0.0f || (uint(g_material.Load(here).b * 255.0f + 0.5f) & kSurfaceEmissive) != 0u) {
        write_nothing(id, -1.0f);  // the sky, or a surface that shows itself: takes no light, and none beside it may read one here
        return;
    }
    rt_shade_begin(g_pass.w);
    const float4 motion = g_motion.Load(here);
    const RtSurface s = rt_surface(pixel, guide, g_normals.Load(here), motion.w);
    const float3 n = s.smooth_;
    const float3 x = gi_stands(pixel, guide.r);
    uint seed = rt_seed(id, g_more.y, 29u);
    const uint mode = g_pass.y;
    // The ray's direction from the frame's blue noise (rt_sample.hlsli); the reservoirs' picks from the hash. On the checkerboard
    // (g_pass.z bit 3) a pixel is traced on frames of one parity: by the frame's own number it read every second slice alone.
    const uint every = gi_every(), slice_frame = g_more.y >> (every >> 1u);
    float3 dir = rt_cosine(n, rt_sample(id, slice_frame, kSampleIndirect));
    // The frame before's reservoirs: the pixel's own where its point stood in that picture (`stands`), and near it. In its turn the ray goes to its own
    // kept sample in place of a new way (`again`), and no neighbour is asked.
    const bool reuses = mode != kModeSky && (g_pass.z & 1u) != 0u;
    const float3x4 now_from_before = float3x4(g_pass_value[0], g_pass_value[1], g_pass_value[2]);
    const float2 stood = float2(pixel) + 0.5f + motion.xy;
    const bool stands = reuses && motion.z > 0.0f && all(stood >= 0.0f) && all(stood < float2(size));
    bool again = false;
    [branch] if (stands && gi_looks_again(slice_frame)) {
        float4 was;
        const int2 at = gi_own_from(int2(floor(stood)), size, motion, was);
        GiOther o;
        again = gi_other(at, was, true, guide, motion, x, n, s.away, gi_goes(pixel, guide.r, motion, now_from_before), now_from_before, o) && gi_may_look(o, x, n);
        dir = again ? normalize(o.r.at - x) : dir;
    }
    const float3 origin = rt_ray_origin(s, dir);

    if (mode == kModeSky) {
        // Traced ambient occlusion in the sky's light: what stands within kSkyReach hides the sky. From the side the
        // ray leaves by (rt_ray_origin, as the gather): from the lit side's point a ray under the geometric
        // surface met the surface itself. Open sky is the lighting sky's mean (no dome read).
        uint item, triangle_;
        float2 where_;
        float far_;
        const bool hit = rt_closest(origin, dir, kSkyReach, kMaskSeen, item, triangle_, where_, far_);
        const float3 light = hit ? float3(0.0f, 0.0f, 0.0f) : rt_sky_mean();
        g_reservoirs[id] = uint4(0u, 0u, 0u, 0u);
        g_weights[id] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        g_raw[id] = rt_finite(float4(light, hit ? min(far_, kNoOccluder) : kNoOccluder));  // a kNoOccluder: open sky
        return;
    }

    // The new sample: what the ray meets, and the radiance it sends back along the ray. `steady`: no part of that is one of many drawn by chance.
    GiReservoir fresh;
    bool steady = true;
    {
        uint item, triangle_;
        float2 where_;
        float far_;
        const float3 from = origin;
        const uint met = rt_gather(from, dir, item, triangle_, where_, far_);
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
            rt_hit_read(far_look ? far_item : item, far_look ? far_triangle : triangle_, far_look ? far_where : where_,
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
        const float2 centre = stands ? stood : float2(id) + 0.5f;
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

// The checkerboard: a thread a pair (at a quarter: four) of pixels side by side, one of them traced, on a grid half the width (the walk's dispatch), so every wave
// traces whole; a thread a pixel left half of each wave's lanes waiting on the others' rays. Else a thread a pixel.
[numthreads(8, 8, 1)]
void main(uint3 thread : SV_DispatchThreadID) {
    uint width, height;
    g_raw.GetDimensions(width, height);
    if (g_pass.x != 0u) {
        return;
    }
    // The counts only while the host reads them (g_pass.z bit 2): a hold past its measuring walks keeps the means.
    if ((g_pass.z & 4u) != 0u && all(thread.xy < uint2(64u, 64u))) {
        rt_shade_begin(g_pass.w);
        rt_count_dome_directions(thread.xy);  // the dome's mean, the stage's, not the view's
    }
    const int2 size = int2(width, height);
    int2 pixel = int2(thread.xy);
    if ((g_pass.z & 32u) != 0u) {
        static const uint kTurns[4] = {0u, 2u, 1u, 3u};
        const uint turn = (kTurns[g_more.y & 3u] + 2u * thread.y) & 3u;
        pixel = int2(thread.x * 4u + turn, thread.y);
        [loop] for (uint k = 1u; k < 4u; ++k) {
            const int2 other = int2(thread.x * 4u + ((turn + k) & 3u), thread.y);
            if (all(other < size)) {
                left_out(other, size);
            }
        }
    } else if ((g_pass.z & 8u) != 0u) {
        const uint turn = (thread.y ^ g_more.y) & 1u;  // the one of the pair whose (x ^ y ^ frame) & 1 is 0
        pixel = int2(thread.x * 2u + turn, thread.y);
        const int2 other = int2(thread.x * 2u + 1u - turn, thread.y);
        if (all(other < size)) {
            left_out(other, size);
        }
    }
    if (all(pixel < size)) {
        indirect_at(pixel, size);
    }
}
