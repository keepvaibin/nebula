// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The local lights' share over time.
// Red, green, blue in r, b, a, light of any size; g how many frames the average holds, over most_frames().
// One ray to one light chosen of many is noisy, inside a penumbra and by no fixed amount: each pixel's share is
// averaged with what the same surface point had in the frames before. The point is found again by where it was (the
// light pass follows the point itself: the camera's move, a thing's own, a skin's bending), and its history counts only
// when the pixel there was the same object at the same depth. What a moving caster leaves behind is removed by holding
// the history near a short average of the light about the pixel (rt_history.hlsli), which the moments' b and a carry.
// The pass also keeps what the noise is (Schied et al. 2017, "Spatiotemporal Variance-Guided Filtering"): the first moment of the
// luminance over time and the second of the colour (each channel's square by its share of the luminance), from which
// rt_lights_variance.hlsl makes the variance, which the steps over space (rt_lights_space.hlsl) weigh their taps by. The colour's
// is each channel's variance by its share: never less than the luminance's, and more where the rays change hue at one brightness
// (a red Star Bit's light, then a blue one's: the luminance's moments saw no noise there, and the steps left it as it was). Two guards of ReSTIR's: the boiling filter (RTXDI's): a pixel whose light is over 20
// times the mean of its lit neighbours' (luminance as written, f(y) W: not W, which is large for a weak light)
// is a firefly, brought down to that; and a flash stays a flash: where the light changed, the history counts as young. The same pass filters the sky and bounce light at half size (indirect-time), which
// binds no reservoirs (g_pass.w bit 0 clear): its boiling filter asks its neighbours on the same object instead, so a
// reused ReSTIR GI sample's spike is brought down too before the steps over space spread it.
// The lamps' highlights (g_pass.w bit 1, the lamps' filter alone: LightsSpec, one light's highlight a pixel with its
// albedo, rt_lights.hlsl) are filtered here too, on the surface: the same point found again and the same surface test,
// their own history (u2), held by the roughness (kSpecSharpFrames on a mirror to kSpecRoughFrames on a rough face: a
// highlight moves over a smooth face as the eye does, a rough one's barely), near a short average of their own about the
// pixel (u3, rt_history.hlsli): a lamp's light on a face may stay while its highlight goes, and the other way, so neither is
// asked about the other's change. A highlight that stays (a lamp's on a floor) is its history, kept; one that
// starts is let in as the history follows. While the history is young (a cut, a surface just come into view) this frame's
// part is the mean of the pixel's own surface about it, less of it the older the history and the smoother the face: the
// pass over space after it (rt_spec_space.hlsl) has nothing to go by yet, and one frame's highlight as traced left a pinhole
// wherever its one ray met no lamp. A spike in either is brought down first (rt_outlier), its colour scaled whole. Folded into the reflections' raw signal instead, divided by the specular
// albedo (as small as 0.02), the filters there moved it as the mirror image moves, and where no ray was traced it was
// drawn raw over five pixels (Revision 3, section 3 step 4).
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_lobe.hlsli"
#include "rt_same_surface.hlsli"
#include "rt_tile.hlsli"
#include "rt_history.hlsli"

Texture2D<float4> g_raw : register(t9);            // this frame's shares, one ray each
Texture2D<float4> g_history : register(t10);       // the frame before's averages
Texture2D<float4> g_guide : register(t11);         // this frame: eye distance, the object's slot in two parts, 1 on a surface
Texture2D<float4> g_guide_before : register(t12);  // the frame before's
Texture2D<float4> g_motion : register(t13);        // where each pixel's point was: its move in pixels, its distance there (0: not known)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);
Texture2D<float4> g_moments_before : register(t14);            // the frame before's moments
// r, g: the luminance's first and second moment over time; b, a: the short average about the pixel (rt_history.hlsli), its
// spread below 0 where the average moved by more than a quarter (rt_reactive.hlsl).
RT_FORMAT(rgba16f) RWTexture2D<float4> g_moments : register(u1);
Texture2D<float4> g_spec_raw : register(t16);                 // the lamps' highlights as traced (g_pass.w bit 1)
Texture2D<float4> g_spec_before : register(t17);              // the frame before's over time: rgb, a the frames held
Texture2D<float4> g_material : register(t18);                 // r the surface's roughness (rt_lobe_rough: its coat's if sharper)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_spec : register(u2);  // the highlights over time: rgb, a the frames over most_frames()
Texture2D<float2> g_spec_short_before : register(t19);        // the frame before's g_spec_short
RT_FORMAT(rg16f) RWTexture2D<float2> g_spec_short : register(u3);  // the highlights about the pixel (RtShort): mean, spread
static const float3 kLuminance = float3(0.2126f, 0.7152f, 0.0722f);

// The most frames a history holds: 32 at 60 frames a second, as many seconds at any rate.
float most_frames() {
    return 32.0f * rt_history_scale();
}

// The highlights' filter (above): the frames held at 60 a second on a mirror and on a face of roughness kSpecRough or more.
// They were 6 and 24, while one step over space took little of the grain; since the three steps (rt_spec_space.hlsl) take
// it, 3 and 8 leave less of it than that did and let a highlight that moves catch up sooner: the Observatory's gold rings
// trailed their lamps' highlights a fifth longer after Mario stopped (12-21).
static const float kSpecSharpFrames = 3.0f, kSpecRoughFrames = 8.0f, kSpecRough = 0.5f;
// The frames (at 60 a second) over which a new highlight goes from its surface's mean to its own, and the roughness from
// which it takes that mean whole.
static const float kSpecYoungFrames = 8.0f, kSpecYoungRough = 0.15f;
// The five by five about each pixel (the boiling filter's rings, the short average's taps), read from the group's tile:
// its 16 x 16 pixels and two around (20 x 20: 1.6 reads a pixel where a group of 8 x 8 makes 2.3, each at the picture's edge clamped
// as the taps are), packed (rt_tile.hlsli: 16 bytes a pixel). A tile with no surface reads no more; one where no ray brought
// light says so without its taps being read (s_lit, s_spec_lit): their light is none, whichever of them count.
static const int kGroupSide = 16, kGroupThreads = kGroupSide * kGroupSide;  // (the walk's dispatch: RtGrid::Tiles)
static const int kTile = kGroupSide + 4;
groupshared uint s_slot[kTile * kTile];    // the object's slot (the guide's g, b)
groupshared uint s_facing[kTile * kTile];  // its packed normal (0 where no surface); g_spec_raw's luminance there
groupshared uint2 s_raw[kTile * kTile];    // g_raw there
groupshared uint s_surface, s_lit, s_spec_lit;

// The tap (x, y) about this thread's pixel, in the tile; and rt_same_surface_now by the tile.
int tile_at(uint3 local, int x, int y) {
    return (int(local.y) + 2 + y) * kTile + int(local.x) + 2 + x;
}
bool tile_same_surface(uint slot, uint facing, float3 normal, int e) {
    const uint near = s_facing[e] & 0xFFFFu;
    return s_slot[e] == slot && near != 0u && rt_tile_faces(near, facing, normal);
}

// How much of its surface's mean a highlight takes with `frames` behind it: all with none, none from kSpecYoungFrames.
float spec_young(float frames) {
    return saturate(1.0f - frames / (kSpecYoungFrames * rt_history_scale()));
}

// The highlights over time at a pixel (the filter above): `now` as traced, its spike brought down; `history` the point's in
// the frame before (rgb, a its frames over most_frames(); 0 where none), `matched` the share of its footprint on the same
// surface; `near` enough neighbours to judge by; `s`, `moved` the short average about it and how sure it is another; `about`
// their mean colour (where spec_young).
float4 spec_over_time(int2 pixel, float3 now, float4 history, float matched, bool near, RtShort s, float moved, float3 about) {
    const float rough = rt_lobe_rough(pixel, g_material.Load(int3(pixel, 0)).r);
    const float most = lerp(kSpecSharpFrames, kSpecRoughFrames, saturate(rough / kSpecRough)) * rt_history_scale();
    if (near) {
        now = lerp(now, about, spec_young(history.a * most_frames() * matched) * saturate(rough / kSpecYoungRough));
    }
    if (history.a <= 0.0f) {
        return float4(now, 1.0f / most_frames());
    }
    // Held near the short average; where the history is dark, up to it in the colour of the highlights about the pixel (by its own ray's
    // alone, one that met no lamp brought nothing up, and the pixel stayed a dark speck until it did).
    const float3 held = near ? rt_hold(history.rgb, about, s) : history.rgb;
    const float count = min(rt_revalidated(history.a * most_frames() * matched) + 1.0f, rt_moved_frames(most, moved, rt_history_scale()));
    return float4(lerp(held, now, 1.0f / count), count / most_frames());
}

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_out.GetDimensions(width, height);
    if (flat == 0u) {
        s_surface = 0u;
        s_lit = 0u;
        s_spec_lit = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    {
        const int2 origin = int2(group.xy) * kGroupSide - 2;
        for (int e = int(flat); e < kTile * kTile; e += kGroupThreads) {
            const int2 at = clamp(origin + int2(e % kTile, e / kTile), int2(0, 0), int2(width, height) - 1);
            const float4 near = g_guide.Load(int3(at, 0));
            s_slot[e] = rt_halves(near.g, near.b);
            float lit = 0.0f;
            if (near.a != 0.0f) {
                s_surface = 1u;  // (any writer: the same value, here and below)
                const float4 rays = g_raw.Load(int3(at, 0));
                s_raw[e] = rt_halves4(rays);
                if (rays.g < 0.0f || any(rays.rba != 0.0f)) {
                    s_lit = 1u;
                }
                if ((g_pass.w & 2u) != 0u) {
                    lit = dot(max(g_spec_raw.Load(int3(at, 0)).rgb, 0.0f), kLuminance);
                    if (lit > 0.0f) {
                        s_spec_lit = 1u;
                    }
                }
            }
            s_facing[e] = rt_halves(near.a, lit);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const bool spec = (g_pass.w & 2u) != 0u;  // the lamps' highlights filtered too (u2)
    float4 guide = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (s_surface != 0u) {
        guide = g_guide.Load(int3(pixel, 0));
    }
    if (guide.a == 0.0f) {
        g_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        g_moments[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        if (spec) {
            g_spec[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            g_spec_short[id.xy] = float2(0.0f, 0.0f);
        }
        return;
    }
    // Low's checkerboard (rt_lights.hlsl, R-2): a pixel the lights pass left out (g -1) takes its left or right
    // neighbour's share, whichever surface lies nearer its depth (both were traced; one with no surface is not one).
    const float4 own_rays = rt_whole4(s_raw[tile_at(local, 0, 0)]);
    float3 raw = own_rays.rba;
    const bool left_out = own_rays.g < 0.0f;
    float3 spec_raw = spec ? max(g_spec_raw.Load(int3(pixel, 0)).rgb, 0.0f) : float3(0.0f, 0.0f, 0.0f);
    if (left_out) {
        const int2 left = int2(max(pixel.x - 1, 0), pixel.y), right = int2(min(pixel.x + 1, int(width) - 1), pixel.y);
        const float4 guide_left = g_guide.Load(int3(left, 0)), guide_right = g_guide.Load(int3(right, 0));
        const float to_left = left.x == pixel.x || guide_left.a == 0.0f ? 1e30f : abs(guide_left.r - guide.r);
        const float to_right = right.x == pixel.x || guide_right.a == 0.0f ? 1e30f : abs(guide_right.r - guide.r);
        raw = to_left < 1e30f || to_right < 1e30f ? g_raw.Load(int3(to_left <= to_right ? left : right, 0)).rba : float3(0.0f, 0.0f, 0.0f);
        spec_raw = spec && (to_left < 1e30f || to_right < 1e30f) ? max(g_spec_raw.Load(int3(to_left <= to_right ? left : right, 0)).rgb, 0.0f)
                                                                 : float3(0.0f, 0.0f, 0.0f);
    }
    const float3 normal = rt_unpack_normal(guide.a);
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float4 spec_history = float4(0.0f, 0.0f, 0.0f, 0.0f);  // the highlights' history at the point (rgb, a frames), weighted
    float2 spec_short = float2(0.0f, 0.0f);
    float frames = 0.0f, weight = 0.0f;
    float4 moments = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (rt_history()) {
        const float4 motion = g_motion.Load(int3(pixel, 0));
        if (motion.z > 0.0f) {
            const float away = motion.z;
            const float2 at = float2(id.xy) + motion.xy;  // the pixel's middle, moved, less the half a tap's middle stands at
            const float2 corner = floor(at);
            const float2 part = at - corner;
            float3 then;
            const uint taken = rt_footprint(g_guide_before, int2(corner), int2(width, height), guide, away, rt_normal_before(normal),
                                            rt_surface_moves(pixel, guide.r, motion), kRtSameFacing, then);
            for (int tap = 0; tap < 4; ++tap) {
                if ((taken >> uint(tap) & 1u) == 0u) {
                    continue;  // not its surface (rt_same_surface.hlsli)
                }
                const int2 offset = int2(tap & 1, tap >> 1);
                const int2 from = int2(corner) + offset;
                const float w = (offset.x != 0 ? part.x : 1.0f - part.x) * (offset.y != 0 ? part.y : 1.0f - part.y);
                const float4 history = g_history.Load(int3(from, 0));
                sum += history.rba * w;
                frames += history.g * w;
                weight += w;
                const float4 kept = g_moments_before.Load(int3(from, 0));
                moments += float4(kept.rgb, abs(kept.a)) * w;
                if (spec) {
                    spec_history += g_spec_before.Load(int3(from, 0)) * w;
                    spec_short += g_spec_short_before.Load(int3(from, 0)) * w;
                }
            }
        }
    }
    const bool known = weight >= 0.01f;
    RtShort was;
    was.mean = known ? moments.b / weight : 0.0f;
    was.spread = known ? moments.a / weight : 0.0f;
    const float before = known ? rt_revalidated(frames / weight * most_frames()) : 0.0f;  // the frames behind the history
    const float short_most = min(before, kRtShortFrames * rt_history_scale());
    // What this frame's rays saw about the pixel on the same surface, itself last: it is first held to what a ray brings there.
    // (On a bevel two pixels wide beside an electric rail's lamps the taps are few, and the short average tells it: RTAAA-050.)
    float3 first = float3(0.0f, 0.0f, 0.0f);
    float taps = 0.0f, lum_first = 0.0f, lum_square = 0.0f, spec_first = 0.0f, spec_square = 0.0f;
    float hue_square = 0.0f;  // each channel's square by its share of the luminance (above)
    // Every surface's rays about it, for a spike's bound alone where its own surface has too few (a bevel one to three pixels wide: its
    // ray was let through whole, a strip that flickered along every 90-degree curb). No light of theirs is taken into its own.
    float any_first = 0.0f, any_square = 0.0f, spec_any_first = 0.0f, spec_any_square = 0.0f;
    const uint slot = rt_halves(guide.g, guide.b), facing = f32tof16(guide.a);
    const bool spec_lit = spec && s_spec_lit != 0u;
    [branch] if (s_lit == 0u && !spec_lit) {
        taps = 24.0f;
    } else {
        for (int y = -2; y <= 2; ++y) {
            for (int x = -2; x <= 2; ++x) {
                const int e = tile_at(local, x, y);
                if (x == 0 && y == 0) {
                    continue;
                }
                if ((s_facing[e] & 0xFFFFu) != 0u) {
                    const float4 any_rays = rt_whole4(s_raw[e]);
                    if (any_rays.g >= 0.0f) {
                        const float any_lum = dot(any_rays.rba, kLuminance), any_shone = f16tof32(s_facing[e] >> 16u);
                        any_first += any_lum;
                        any_square += any_lum * any_lum;
                        spec_any_first += any_shone;
                        spec_any_square += any_shone * any_shone;
                    }
                }
                if (!tile_same_surface(slot, facing, normal, e)) {
                    continue;
                }
                const float4 rays = rt_whole4(s_raw[e]);
                if (rays.g < 0.0f) {
                    continue;  // left out by Low's checkerboard
                }
                const float3 value = rays.rba;
                const float lum = dot(value, kLuminance);
                first += value;
                lum_first += lum;
                lum_square += lum * lum;
                hue_square += dot(value * value, kLuminance);
                taps += 1.0f;
                const float shone = f16tof32(s_facing[e] >> 16u);
                spec_first += shone;
                spec_square += shone * shone;
            }
        }
    }
    const bool near = taps >= 3.0f;  // enough neighbours to judge the pixel by
    if (near || known) {
        raw *= min(1.0f, rt_outlier(rt_ray_light(lum_first, lum_square, was)) / max(dot(raw, kLuminance), 1e-6f));
    } else {
        raw *= min(1.0f, rt_outlier(rt_ray_light(any_first, any_square, was)) / max(dot(raw, kLuminance), 1e-6f));
    }
    const float bright = dot(raw, kLuminance);
    first += raw;
    lum_first += bright;
    lum_square += bright * bright;
    const float raw_square = dot(raw * raw, kLuminance);
    hue_square += raw_square;
    float moved;             // how sure the light is another
    float spec_step = 0.0f;  // and how far the highlights about it went, where they are another
    RtShort about = rt_short(lum_first, lum_square, taps + 1.0f, was, short_most, moved);
    {
        // The light's spread about the pixel in hue as well (above): what the colour's variance there holds past the luminance's.
        const float n = taps + 1.0f;
        const float3 mean = first / n;
        const float lum_mean = lum_first / n;
        const float hue_more = max(hue_square / n - dot(mean * mean, kLuminance) - max(lum_square / n - lum_mean * lum_mean, 0.0f), 0.0f);
        about.spread = sqrt(about.spread * about.spread + hue_more);
    }
    if (spec) {
        const float4 spec_kept = known ? spec_history / weight : float4(0.0f, 0.0f, 0.0f, 0.0f);
        const float matched = known ? saturate(weight * 2.0f) : 0.0f;
        RtShort spec_was;
        spec_was.mean = known ? spec_short.x / weight : 0.0f;
        spec_was.spread = known ? spec_short.y / weight : 0.0f;
        const float most = rt_outlier(rt_ray_light(spec_first, spec_square, spec_was));
        if (near || known) {
            spec_raw *= min(1.0f, most / max(dot(spec_raw, kLuminance), 1e-6f));
        } else {
            spec_raw *= min(1.0f, rt_outlier(rt_ray_light(spec_any_first, spec_any_square, spec_was)) / max(dot(spec_raw, kLuminance), 1e-6f));
        }
        const float spec_own = dot(spec_raw, kLuminance);
        float spec_moved;
        const RtShort spec_near = rt_short(spec_first + spec_own, spec_square + spec_own * spec_own, taps + 1.0f, spec_was, short_most, spec_moved);
        // The highlights' mean about the pixel, itself among them, each held to the same limit: what a young one takes, and the colour a
        // history darker than its surroundings is brought up in (rt_hold's own bound).
        float3 spec_about = spec_raw;
        [branch] if (near && spec_first > 0.0f &&
                     (spec_young(spec_kept.a * most_frames() * matched) > 0.0f ||
                      dot(spec_kept.rgb, kLuminance) < spec_near.mean - kRtHoldSpread * spec_near.spread - 0.01f)) {
            for (int my = -2; my <= 2; ++my) {
                for (int mx = -2; mx <= 2; ++mx) {
                    const int e = tile_at(local, mx, my);
                    const float shone = f16tof32(s_facing[e] >> 16u);
                    if ((mx != 0 || my != 0) && shone > 0.0f && tile_same_surface(slot, facing, normal, e) && f16tof32(s_raw[e].x >> 16u) >= 0.0f) {
                        const int2 at = clamp(pixel + int2(mx, my), int2(0, 0), int2(width, height) - 1);
                        spec_about += max(g_spec_raw.Load(int3(at, 0)).rgb, 0.0f) * min(1.0f, most / max(shone, 1e-6f));
                    }
                }
            }
        }
        spec_about /= taps + 1.0f;
        // Raw signals for an outside denoiser: as traced (Low's fill and the spikes done).
        g_spec[id.xy] = rt_finite((g_more.z & 2048u) != 0u ? float4(spec_raw, 1.0f / most_frames())
                                                           : spec_over_time(pixel, spec_raw, spec_kept, matched, near, spec_near, spec_moved, spec_about));
        g_spec_short[id.xy] = rt_finite(float2(spec_near.mean, spec_near.spread));
        spec_step = known && spec_moved > 0.5f ? abs(spec_near.mean - spec_was.mean) : 0.0f;
    }
    if ((g_more.z & 2048u) != 0u || !known) {
        // Raw signals for an outside denoiser: this frame's value as traced (Low's fill and the spikes done), with no history; the
        // frames the short average has seen are counted on for it, and a light that is another is told (a below 0) as below.
        const float seen = (g_more.z & 2048u) != 0u ? min(before + 1.0f, most_frames()) : 1.0f;
        const bool another = (known && moved > 0.5f && abs(about.mean - was.mean) > 0.25f) || spec_step > 0.25f;
        g_out[id.xy] = rt_finite(float4(raw.x, seen / most_frames(), raw.y, raw.z));
        g_moments[id.xy] = rt_finite(float4(bright, raw_square, about.mean, another ? -max(about.spread, 1e-4f) : about.spread));
        return;
    }
    const float3 history = rt_hold(sum / weight, first / (taps + 1.0f), about);
    // The history's age scaled by how much of the reprojected footprint is the same surface (the matched taps' weight,
    // 1 where all four are): a pixel next to a disocclusion, a sliver of its footprint matched, takes an age in
    // proportion (twice the matched share) rather than the sliver's whole age, which held the ghost a moving edge
    // trails. Half the footprint or more keeps the whole age. A light that changed is young, as far as that is sure.
    const float count = min(before * saturate(weight * 2.0f) + 1.0f, rt_moved_frames(most_frames(), moved, rt_history_scale()));
    const float step_ = 1.0f / count;
    const float3 now = lerp(history, raw, step_);
    g_out[id.xy] = rt_finite(float4(now.x, count / most_frames(), now.y, now.z));
    // The upscaler's history lags a light that changed: its reactive mask takes this frame there. The
    // averages are compared, not this frame's rays (their noise is no change), and the history before it is held.
    const bool another = abs(dot(now, kLuminance) - dot(sum / weight, kLuminance)) > 0.25f || spec_step > 0.25f;
    g_moments[id.xy] = rt_finite(float4(lerp(moments.rg / weight, float2(bright, raw_square), step_), about.mean,
                                        another ? -max(about.spread, 1e-4f) : about.spread));
}
