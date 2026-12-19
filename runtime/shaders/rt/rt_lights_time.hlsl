// SPDX-License-Identifier: GPL-3.0-only
// The local lights' share over time.
// Red, green, blue in r, b, a, light of any size; g how many frames the average holds, over most_frames().
// One ray to one light chosen of many is noisy, inside a penumbra and by no fixed amount: each pixel's share is
// averaged with what the same surface point had in the frames before. The point is found again by where it was (the
// light pass follows the point itself: the camera's move, a thing's own, a skin's bending), and its history counts only
// when the pixel there was the same object at the same depth. What a moving caster leaves behind is removed by holding
// the history near a short average of the light about the pixel (rt_history.hlsli), which the moments' b and a carry.
// The pass also keeps what the noise is (Schied et al. 2017, "Spatiotemporal Variance-Guided Filtering"): the first and
// second moment of the luminance over time, from which rt_lights_variance.hlsl makes the variance of the average, which the steps over
// space (rt_lights_space.hlsl) weigh their taps by. Two guards of ReSTIR's: the boiling filter (RTXDI's): a pixel whose light is over 20
// times the mean of its lit neighbours' (luminance as written, f(y) W: not W, which is large for a weak light)
// is a firefly, brought down to that; and a flash stays a flash: where the light changed, the history counts as young. The same pass filters the sky and bounce light at half size (indirect-time), which
// binds no reservoirs (g_pass.w bit 0 clear): its boiling filter asks its neighbours on the same object instead, so a
// reused ReSTIR GI sample's spike is brought down too before the steps over space spread it.
// The lamps' highlights (g_pass.w bit 1, the lamps' filter alone: LightsSpec, one light's highlight a pixel with its
// albedo, rt_lights.hlsl) are filtered here too, on the surface: the same point found again and the same surface test,
// their own history (u2), held by the roughness (kSpecSharpFrames on a mirror to kSpecRoughFrames on a rough face: a
// highlight moves over a smooth face as the eye does, a rough one's barely), the history held within the highlights
// about the pixel (a mean and spread of the 5 x 5 on its surface, wider on a rough face), and a spike brought down first:
// its log1p luminance past kSpecOutlier spreads (at least kSpecLogFloor) over the larger of its neighbours' log mean and
// its own history's, its colour scaled whole. A highlight that stays (a lamp's on a floor) is its history, kept; one that
// starts is let in as the history follows. While the history is young (a cut, a surface just come into view) this frame's
// part is the mean of the pixel's own surface about it, less of it the older the history and the smoother the face: no
// pass over space comes after, and one frame's highlight as traced left a pinhole wherever its one ray met no lamp. Folded into the reflections' raw signal instead, divided by the specular
// albedo (as small as 0.02), the filters there moved it as the mirror image moves, and where no ray was traced it was
// drawn raw over five pixels (Revision 3, section 3 step 4).
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_lobe.hlsli"
#include "rt_same_surface.hlsli"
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
Texture2D<float4> g_reservoirs_now : register(t15);           // this frame's reservoirs: b the kept light's weight
Texture2D<float4> g_spec_raw : register(t16);                 // the lamps' highlights as traced (g_pass.w bit 1)
Texture2D<float4> g_spec_before : register(t17);              // the frame before's over time: rgb, a the frames held
Texture2D<float4> g_material : register(t18);                 // r the surface's roughness (rt_lobe_rough: its coat's if sharper)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_spec : register(u2);  // the highlights over time: rgb, a the frames over most_frames()
static const float3 kLuminance = float3(0.2126f, 0.7152f, 0.0722f);

// The most frames a history holds: 32 at 60 frames a second, as many seconds at any rate.
float most_frames() {
    return 32.0f * rt_history_scale();
}

bool same_surface(float4 guide, float4 before, float away) {
    return rt_same_surface_before(guide, before, away);  // the same item, distance and facing (rt_same_surface.hlsli)
}

// The least lit neighbours of the pixel's own surface its firefly bound takes (rt_lights_time main).
static const float kFireflyLeast = 4.0f;
// The highlights' filter (above): the spike test's spreads and least spread (log1p luminance), the frames held at 60 a
// second on a mirror and on a face of roughness kSpecRough or more, and the history's hold about the highlights near it
// (that many deviations of their luminance, a mirror's to a rough face's).
static const float kSpecOutlier = 3.0f, kSpecLogFloor = 0.5f;
static const float kSpecSharpFrames = 6.0f, kSpecRoughFrames = 24.0f, kSpecRough = 0.5f;
static const float kSpecHoldSharp = 1.0f, kSpecHoldRough = 3.0f;
// The frames (at 60 a second) over which a new highlight goes from its surface's mean to its own, and the roughness from
// which it takes that mean whole.
static const float kSpecYoungFrames = 8.0f, kSpecYoungRough = 0.15f;
// log(1 + x) and its inverse (HLSL has neither): luminance in light units, past 1e-3 where the difference from the exact
// forms is far under a half float's step.
float spec_log1p(float x) {
    return log(1.0f + x);
}
float spec_expm1(float x) {
    return exp(x) - 1.0f;
}
// The five by five about each pixel (the boiling filter's rings, the short average's taps), read from the group's tile:
// its 8 x 8 pixels and two around (12 x 12, each at the picture's edge clamped as the taps are), each neighbour's object,
// normal and raw read and its normal unpacked once for the group, not by each of the 25 pixels whose taps it is. The same
// values summed in the same order: the direct reads' result bit for bit.
static const int kTile = 12;
groupshared float2 s_slot[kTile * kTile];    // the object's slot (the guide's g, b)
groupshared float3 s_normal[kTile * kTile];  // its normal unpacked; 0 where no surface
groupshared float4 s_raw[kTile * kTile];     // g_raw there
groupshared float2 s_spec[kTile * kTile];    // g_spec_raw there: its luminance and that in log1p, once for the group

// The tap (x, y) about this thread's pixel, in the tile; and rt_same_surface_now by the tile.
int tile_at(uint3 local, int x, int y) {
    return (int(local.y) + 2 + y) * kTile + int(local.x) + 2 + x;
}
bool tile_same_surface(float4 guide, float3 normal, int e) {
    const float3 near_normal = s_normal[e];
    return dot(near_normal, near_normal) != 0.0f && s_slot[e].x == guide.g && s_slot[e].y == guide.b &&
           dot(near_normal, normal) >= kRtSameFacing;
}

// How much of its surface's mean a highlight takes with `frames` behind it: all with none, none from kSpecYoungFrames.
float spec_young(float frames) {
    return saturate(1.0f - frames / (kSpecYoungFrames * rt_history_scale()));
}

// The highlights over time at a pixel (the filter above): `now` as traced; `history` the point's in the frame before
// (rgb, a its frames over most_frames(); 0 where none), `matched` the share of its footprint on the same surface; `changed`
// the lamps' light changed there (rt_short); the neighbours' sums (their luminance, its square, how many) and
// their log1p mean and spread; `about` their mean colour (where spec_young).
float4 spec_over_time(int2 pixel, float3 now, float4 history, float matched, bool changed, bool near, float near_first,
                      float near_square, float taps, float log_mean, float log_spread, float3 about) {
    // A spike: past kSpecOutlier spreads of the larger of the neighbours' log mean and the history's, its colour scaled.
    const float own = dot(now, kLuminance);
    const float history_lum = dot(history.rgb, kLuminance);
    if (own > 0.0f && (near || history.a > 0.0f)) {
        const float bound = max(near ? log_mean : 0.0f, spec_log1p(history_lum)) + kSpecOutlier * max(log_spread, kSpecLogFloor);
        if (spec_log1p(own) > bound) {
            now *= spec_expm1(bound) / own;
        }
    }
    const float rough = rt_lobe_rough(pixel, g_material.Load(int3(pixel, 0)).r);
    const float by_rough = saturate(rough / kSpecRough);
    const float most = lerp(kSpecSharpFrames, kSpecRoughFrames, by_rough) * rt_history_scale();
    if (near) {
        now = lerp(now, about, spec_young(history.a * most_frames() * matched) * saturate(rough / kSpecYoungRough));
    }
    if (history.a <= 0.0f) {
        return float4(now, 1.0f / most_frames());
    }
    // The history held within the highlights near it: its luminance within the hold's deviations of their mean, the
    // colour scaled whole (where the history is dark, the pixel's own colour now at that luminance; none: none).
    float3 held = history.rgb;
    if (near) {
        const float mean = near_first / taps;
        const float deviation = sqrt(max(near_square / taps - mean * mean, 0.0f));
        const float hold = lerp(kSpecHoldSharp, kSpecHoldRough, by_rough) * deviation;
        const float target = clamp(history_lum, max(mean - hold, 0.0f), mean + hold);
        if (target != history_lum) {
            const float now_lum = dot(now, kLuminance);
            held = history_lum > 1e-6f ? history.rgb * (target / history_lum) : now_lum > 1e-6f ? now * (target / now_lum) : float3(0.0f, 0.0f, 0.0f);
        }
    }
    float count = min(history.a * most_frames() * matched + 1.0f, most);
    if (changed) {
        count = min(count, kRtShortFrames * rt_history_scale());
    }
    return float4(lerp(held, now, 1.0f / count), count / most_frames());
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_out.GetDimensions(width, height);
    {
        const int2 origin = int2(group.xy) * 8 - 2;
        for (int e = int(flat); e < kTile * kTile; e += 64) {
            const int2 at = clamp(origin + int2(e % kTile, e / kTile), int2(0, 0), int2(width, height) - 1);
            const float4 near = g_guide.Load(int3(at, 0));
            s_slot[e] = near.gb;
            s_normal[e] = near.a != 0.0f ? rt_unpack_normal(near.a) : float3(0.0f, 0.0f, 0.0f);
            s_raw[e] = g_raw.Load(int3(at, 0));
            if ((g_pass.w & 2u) != 0u) {
                const float lum = dot(max(g_spec_raw.Load(int3(at, 0)).rgb, 0.0f), kLuminance);
                s_spec[e] = float2(lum, spec_log1p(lum));
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const float4 guide = g_guide.Load(int3(pixel, 0));
    float3 raw = g_raw.Load(int3(pixel, 0)).rba;
    const bool spec = (g_pass.w & 2u) != 0u;  // the lamps' highlights filtered too (u2)
    if (guide.a == 0.0f) {
        g_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        g_moments[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        if (spec) {
            g_spec[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        }
        return;
    }
    // Low's checkerboard (rt_lights.hlsl, R-2): a pixel the lights pass left out (g -1) takes its left or right
    // neighbour's share, whichever surface lies nearer its depth (both were traced; one with no surface is not one).
    const bool left_out = g_raw.Load(int3(pixel, 0)).g < 0.0f;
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
    const float own = dot(raw, kLuminance);
    const float3 normal = rt_unpack_normal(guide.a);
    const bool lamps = (g_pass.w & 1u) != 0u;  // this frame's reservoirs bound (t15): the lamps' filter
    if ((!lamps || g_reservoirs_now.Load(int3(pixel, 0)).b > 0.0f) && own > 0.0f && !left_out) {
        // Its lit neighbours (on a surface of the layer; their kept light seen: weight > 0; not left out by Low): the
        // luminance they wrote. (Where the second layer has no surface its reservoirs are not rewritten and its shares
        // are the opaque layer's: the guide says so.)
        // A surface two pixels wide (a panel's metal bevel beside an electric rail's lamps) has under kFireflyLeast of
        // them in the 3x3: the ring about it (5x5) is taken too, its own surface's alone, so a spike there is bounded as
        // one on a wide face is. With the 3x3's two or fewer, the filter let every spike through (RTAAA-050).
        float total = 0.0f, lit = 0.0f;
        for (int ring = 1; ring <= 2 && lit < kFireflyLeast; ++ring) {
            for (int y = -ring; y <= ring; ++y) {
                for (int x = -ring; x <= ring; ++x) {
                    if (max(abs(x), abs(y)) != ring) {
                        continue;
                    }
                    const int2 at = clamp(pixel + int2(x, y), int2(0, 0), int2(width, height) - 1);
                    const int e = tile_at(local, x, y);
                    const float4 near = s_raw[e];
                    // the pixel's own surface, facing its way (the bevel's own pixels, not the top face beside it), and with the
                    // lamps their kept light seen
                    const bool kept = tile_same_surface(guide, normal, e) && (!lamps || g_reservoirs_now.Load(int3(at, 0)).b > 0.0f);
                    if (kept && near.g >= 0.0f) {
                        total += dot(near.rba, kLuminance);
                        lit += 1.0f;
                    }
                }
            }
        }
        const float most = 20.0f * total / max(lit, 1.0f);
        if (lit >= 2.0f && own > most) {
            raw *= most / own;
        }
    }
    const float bright = dot(raw, kLuminance);
    if ((g_more.z & 2048u) != 0u) {
        // Raw signals for an outside denoiser: this frame's value as traced (Low's fill and the boiling
        // filter done), one frame, no history.
        g_out[id.xy] = rt_finite(float4(raw.x, 1.0f / most_frames(), raw.y, raw.z));
        g_moments[id.xy] = rt_finite(float4(bright, bright * bright, bright, 0.0f));
        if (spec) {
            g_spec[id.xy] = rt_finite(float4(spec_raw, 1.0f / most_frames()));  // the highlights as traced too
        }
        return;
    }
    // What this frame's rays saw around the pixel on the same object.
    float3 first = float3(0.0f, 0.0f, 0.0f);
    float taps = 0.0f, lum_first = 0.0f, lum_square = 0.0f;
    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            const int e = tile_at(local, x, y);
            if (tile_same_surface(guide, normal, e)) {
                const float4 shares = s_raw[e];
                if (shares.g < 0.0f) {
                    continue;  // left out by Low's checkerboard
                }
                const float3 value = shares.rba;
                first += value;
                const float lum = dot(value, kLuminance);
                lum_first += lum;
                lum_square += lum * lum;
                taps += 1.0f;
            }
        }
    }
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float4 spec_history = float4(0.0f, 0.0f, 0.0f, 0.0f);  // the highlights' history at the point (rgb, a frames), weighted
    float frames = 0.0f, weight = 0.0f;
    float4 moments = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (rt_history()) {
        const float4 motion = g_motion.Load(int3(pixel, 0));
        if (motion.z > 0.0f) {
            const float away = motion.z;
            const float2 at = float2(id.xy) + motion.xy;  // the pixel's middle, moved, less the half a tap's middle stands at
            const float2 corner = floor(at);
            const float2 part = at - corner;
            for (int tap = 0; tap < 4; ++tap) {
                const int2 offset = int2(tap & 1, tap >> 1);
                const int2 from = int2(corner) + offset;
                if (from.x < 0 || from.y < 0 || from.x >= int(width) || from.y >= int(height)) {
                    continue;
                }
                const float4 before = g_guide_before.Load(int3(from, 0));
                if (!same_surface(guide, before, away)) {
                    continue;
                }
                const float w = (offset.x != 0 ? part.x : 1.0f - part.x) * (offset.y != 0 ? part.y : 1.0f - part.y);
                const float4 history = g_history.Load(int3(from, 0));
                sum += history.rba * w;
                frames += history.g * w;
                weight += w;
                const float4 kept = g_moments_before.Load(int3(from, 0));
                moments += float4(kept.rgb, abs(kept.a)) * w;
                if (spec) {
                    spec_history += g_spec_before.Load(int3(from, 0)) * w;
                }
            }
        }
    }
    const bool known = weight >= 0.01f;
    RtShort was;
    was.mean = known ? moments.b / weight : 0.0f;
    was.spread = known ? moments.a / weight : 0.0f;
    bool changed;
    const float before = known ? frames / weight * most_frames() : 0.0f;  // the frames behind the history
    const RtShort about = rt_short(lum_first, lum_square, taps, was, min(before, kRtShortFrames * rt_history_scale()), changed);
    // The highlights about the pixel on its surface (the 5 x 5): their luminance's mean and spread, and in log1p their
    // mean and spread, for the spike test and the history's hold; gathered only where there is a highlight now or in the
    // history (both none: the spike test and the hold have nothing to act on, and most pixels of a stage hold no lamp's
    // highlight), or the history is young (a new pixel whose one ray met no lamp takes its neighbours' light too).
    const float4 spec_kept = known ? spec_history / weight : float4(0.0f, 0.0f, 0.0f, 0.0f);
    const float spec_matched = known ? saturate(weight * 2.0f) : 0.0f;
    const bool spec_new = spec && spec_young(spec_kept.a * most_frames() * spec_matched) > 0.0f;
    float spec_taps = 0.0f, spec_first = 0.0f, spec_square = 0.0f, spec_log_first = 0.0f, spec_log_square = 0.0f;
    if (spec && (spec_new || dot(spec_raw, kLuminance) > 0.0f || dot(spec_kept.rgb, kLuminance) > 0.0f)) {
        for (int sy = -2; sy <= 2; ++sy) {
            for (int sx = -2; sx <= 2; ++sx) {
                const int e = tile_at(local, sx, sy);
                if ((sx != 0 || sy != 0) && tile_same_surface(guide, normal, e) && s_raw[e].g >= 0.0f) {
                    const float lum = s_spec[e].x, log_lum = s_spec[e].y;
                    spec_first += lum;
                    spec_square += lum * lum;
                    spec_log_first += log_lum;
                    spec_log_square += log_lum * log_lum;
                    spec_taps += 1.0f;
                }
            }
        }
    }
    const bool spec_near = spec_taps >= 3.0f;  // enough neighbours to judge the pixel by
    const float spec_log_mean = spec_near ? spec_log_first / spec_taps : 0.0f;
    const float spec_log_spread = spec_near ? sqrt(max(spec_log_square / spec_taps - spec_log_mean * spec_log_mean, 0.0f)) : 0.0f;
    if (spec) {
        // A young highlight's mean about the pixel, itself among them, each held to the neighbours' own spike bound.
        float3 spec_about = float3(0.0f, 0.0f, 0.0f);
        [branch] if (spec_new && spec_near && spec_first > 0.0f) {
            const float bound = spec_expm1(spec_log_mean + kSpecOutlier * max(spec_log_spread, kSpecLogFloor));
            for (int my = -2; my <= 2; ++my) {
                for (int mx = -2; mx <= 2; ++mx) {
                    const int e = tile_at(local, mx, my);
                    const bool own_pixel = mx == 0 && my == 0;
                    if (own_pixel || (tile_same_surface(guide, normal, e) && s_raw[e].g >= 0.0f)) {
                        const int2 at = clamp(pixel + int2(mx, my), int2(0, 0), int2(width, height) - 1);
                        const float3 there = own_pixel ? spec_raw : max(g_spec_raw.Load(int3(at, 0)).rgb, 0.0f);
                        spec_about += there * min(1.0f, bound / max(dot(there, kLuminance), 1e-6f));
                    }
                }
            }
            spec_about /= spec_taps + 1.0f;
        }
        g_spec[id.xy] = rt_finite(spec_over_time(pixel, spec_raw, spec_kept, spec_matched, changed, spec_near, spec_first,
                                                 spec_square, spec_taps, spec_log_mean, spec_log_spread, spec_about));
    }
    if (!known) {
        g_out[id.xy] = rt_finite(float4(raw.x, 1.0f / most_frames(), raw.y, raw.z));
        g_moments[id.xy] = rt_finite(float4(bright, bright * bright, about.mean, about.spread));
        return;
    }
    const float3 history = rt_hold(sum / weight, raw, first / max(taps, 1.0f), about);
    // The history's age scaled by how much of the reprojected footprint is the same surface (the matched taps' weight,
    // 1 where all four are): a pixel next to a disocclusion, a sliver of its footprint matched, takes an age in
    // proportion (twice the matched share) rather than the sliver's whole age, which held the ghost a moving edge
    // trails. Half the footprint or more keeps the whole age. A light that changed is young: as old as the short average.
    float count = min(before * saturate(weight * 2.0f) + 1.0f, most_frames());
    if (changed) {
        count = min(count, kRtShortFrames * rt_history_scale());
    }
    const float step_ = 1.0f / count;
    const float3 now = lerp(history, raw, step_);
    g_out[id.xy] = rt_finite(float4(now.x, count / most_frames(), now.y, now.z));
    // The upscaler's history lags a light that changed: its reactive mask takes this frame there. The
    // averages are compared, not this frame's rays (their noise is no change), and the history before it is held.
    const bool moved = abs(dot(now, kLuminance) - dot(sum / weight, kLuminance)) > 0.25f;
    g_moments[id.xy] = rt_finite(float4(lerp(moments.rg / weight, float2(bright, bright * bright), step_), about.mean,
                                        moved ? -max(about.spread, 1e-4f) : about.spread));
}
