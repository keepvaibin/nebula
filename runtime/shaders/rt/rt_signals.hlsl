// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// One signal of the tracer's, measured or shown alone (--diagnostics rt-signals, rt-signal-*): never planned in play
// (rt_walk.cpp rt_plan), so no filter holds a line of it and a frame without it costs nothing. One pass a signal
// (g_pass.y, kSignal*), after the composite, reading what the signal's own filters read and wrote.
// Measured (g_pass.w bit 3): kWords words a signal in the occluder bins (rt_glue.cpp rt_print_signals names them): the
// light as traced, over time and over space (what a filter takes or adds is the difference), what stands far over its
// neighbours (the light a clip would take), the age of the history and why a pixel has none, the noise's deviation,
// the neighbours on the pixel's own surface, specks left in the result, the change from the frame before, the points
// that move on their own and the still ones whose blocker or mirrored thing moves, and the lamps that changed.
// Shown (bit 2): the signal at one stage (bits 4-6: 0 its result, 1 as traced, 2 over time, 3 its history's age, 4 why a
// pixel has no history) in place of the whole picture.
#include "rt_common.hlsli"
#include "rt_same_surface.hlsli"
#include "rt_tone.hlsli"
#include "rt_air.hlsli"

Texture2D<float4> g_raw : register(t9);           // as traced
Texture2D<float4> g_average : register(t10);      // over time
Texture2D<float4> g_guide : register(t11);
Texture2D<float4> g_guide_before : register(t12);
Texture2D<float4> g_motion : register(t13);
Texture2D<float4> g_result : register(t14);       // after its last filter
Texture2D<float4> g_moments : register(t15);      // the lamps' and the bounce's moments; the reflections' frames (r)
Texture2D<float4> g_average_before : register(t16);
Texture2D<float4> g_own : register(t17);          // the lamps' reservoirs; the sun's blocker distance
Texture2D<float4> g_own_before : register(t18);   // the frame before's
Texture3D<float4> g_scatter : register(t19);      // the air (kSignalAir alone)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_factor : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_added : register(u1);

static const uint kSignalSun = 1u, kSignalLamps = 2u, kSignalHighlights = 3u, kSignalReflections = 4u, kSignalBounce = 5u;
static const uint kSignalNear = 6u, kSignalClear = 7u, kSignalAir = 8u;
static const uint kWords = 64u;  // words a signal, from the occluder bins' first (kOccluderFirst)
static const float3 kLum = float3(0.2126f, 0.7152f, 0.0722f);
static const float kMostLight = 7.0f, kStep = 64.0f;  // a sum's most a pixel and its steps: 4K's pixels fit 32 bits

float3 light_of(float4 value, bool result) {
    const uint signal = g_pass.y;
    if ((signal == kSignalLamps || signal == kSignalBounce) && !result) {
        return value.rba;
    }
    return value.rgb;
}
float3 raw_at(int2 p) {
    const float4 value = g_raw.Load(int3(p, 0));
    return g_pass.y == kSignalNear ? value.aaa : light_of(value, false);
}
float3 average_at(int2 p) {
    const float4 value = g_average.Load(int3(p, 0));
    return g_pass.y == kSignalNear ? value.rrr : light_of(value, false);
}
float3 result_at(int2 p) {
    const float4 value = g_result.Load(int3(p, 0));
    return g_pass.y == kSignalNear ? value.rrr : light_of(value, g_pass.y != kSignalHighlights);
}
// The frames the history holds (each filter's own most_frames).
float frames_at(int2 p) {
    const float4 average = g_average.Load(int3(p, 0));
    const float scale = rt_history_scale();
    switch (g_pass.y) {
    case kSignalSun: return average.a * 16.0f * scale;
    case kSignalLamps: case kSignalBounce: return average.g * 32.0f * scale;
    case kSignalHighlights: return average.a * 32.0f * scale;
    case kSignalNear: return average.g * 16.0f * scale;
    case kSignalReflections: return g_moments.Load(int3(p, 0)).r;
    case kSignalClear: return floor(average.a * 0.5f);  // rt_clear_time.hlsl clear_pack
    default: return 0.0f;
    }
}

void put(uint word, float value) {
    const float sum = WaveActiveSum(clamp(value, 0.0f, kMostLight));
    if (WaveIsFirstLane()) {
        InterlockedAdd(g_counters[kOccluderFirst + (g_pass.y - 1u) * kWords + word], uint(sum * kStep + 0.5f));
    }
}
void tick(uint word, bool yes) {
    rt_count_sum(kOccluderFirst + (g_pass.y - 1u) * kWords + word, yes ? 1u : 0u);
}

void show(uint2 px, float3 light) {
    g_factor[px] = float4(0.0f, 0.0f, 0.0f, 1.0f);
    g_added[px] = rt_finite(float4(rt_display(max(light, 0.0f)), 0.0f));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_factor.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const uint signal = g_pass.y, stage = g_pass.w >> 4u & 7u;
    const bool shown = (g_pass.w & 4u) != 0u;
    const bool half_size = signal == kSignalBounce;
    const int2 p = half_size ? int2(id.xy >> 1u) : int2(id.xy);
    const int2 size = half_size ? int2((width + 1u) >> 1u, (height + 1u) >> 1u) : int2(width, height);
    const float4 guide = g_guide.Load(int3(p, 0));
    if (signal == kSignalAir) {
        if (shown) {
            show(id.xy, guide.a != 0.0f ? rt_air_seen(g_scatter, g_wrap, float2(id.xy) + 0.5f, max(guide.r, 1.0f)).rgb : float3(0.0f, 0.0f, 0.0f));
        }
        return;
    }
    const float4 traced = g_raw.Load(int3(p, 0));
    // A pixel the signal leaves alone: no surface, or a face that mirrors nothing.
    if (guide.a == 0.0f || (signal == kSignalReflections && traced.a == 0.0f)) {
        if (shown) {
            show(id.xy, float3(0.0f, 0.0f, 0.0f));
        }
        return;
    }
    // No ray this frame (a checkerboard's other half).
    const bool left_out = (signal == kSignalLamps && traced.g < 0.0f) ||
                          ((signal == kSignalNear || signal == kSignalReflections) && traced.a < 0.0f);
    const float3 raw = left_out ? float3(0.0f, 0.0f, 0.0f) : raw_at(p), average = average_at(p), result = result_at(p);
    const float frames = frames_at(p);
    // Why it has no history, the filters' own tests at the nearest pixel: 0 it has one, 1 no frame before, 2 its point
    // then is not known, 3 off the picture, 4 another item, 5 another distance, 6 another facing.
    const float4 motion = g_motion.Load(int3(p, 0));
    const int2 was = int2(floor(float2(p) + motion.xy + 0.5f));
    uint lost = 0u;
    if (g_kept.z == 0u) {
        lost = 1u;
    } else if (motion.z <= 0.0f) {
        lost = 2u;
    } else if (any(was < 0) || any(was >= size)) {
        lost = 3u;
    } else {
        const float4 before = g_guide_before.Load(int3(was, 0));
        if (before.a == 0.0f || before.g != guide.g || before.b != guide.b) {
            lost = 4u;
        } else if (abs(before.r - motion.z) >= 0.02f * motion.z + 1.0f) {
            lost = 5u;
        } else if (!rt_same_surface_before(guide, before, motion.z)) {
            lost = 6u;
        }
    }
    if ((g_pass.w & 8u) != 0u && (!half_size || all((id.xy & 1u) == 0u))) {
        tick(0u, true);
        tick(1u, left_out);
        const float bright = dot(raw, kLum), held = dot(average, kLum), given = dot(result, kLum);
        put(2u, bright);
        put(3u, held);
        put(4u, given);
        put(5u, left_out ? 0.0f : abs(bright - held));
        // The pixel against the others on its own surface: as traced 5 x 5, in the result the four beside it.
        float others = 0.0f, taps = 0.0f, beside = 0.0f, beside_taps = 0.0f;
        for (int y = -2; y <= 2; ++y) {
            for (int x = -2; x <= 2; ++x) {
                const int2 q = p + int2(x, y);
                if ((x == 0 && y == 0) || any(q < 0) || any(q >= size) || !rt_same_surface_now(guide, g_guide.Load(int3(q, 0)))) {
                    continue;
                }
                taps += 1.0f;
                others += max(dot(raw_at(q), kLum), 0.0f);
                if (abs(x) + abs(y) == 1) {
                    beside += dot(result_at(q), kLum);
                    beside_taps += 1.0f;
                }
            }
        }
        const float bound = 4.0f * others / max(taps, 1.0f) + 0.25f;
        const bool spike = !left_out && taps >= 4.0f && bright > bound;
        tick(9u, spike);
        put(10u, spike ? bright - bound : 0.0f);
        const float off = beside_taps >= 3.0f ? given - beside / beside_taps : 0.0f;
        const float speck = 0.05f + 0.1f * beside / max(beside_taps, 1.0f);
        put(6u, abs(off));
        tick(7u, off > speck);
        tick(8u, off < -speck);
        tick(11u, frames <= 1.5f);
        tick(12u, frames > 1.5f && frames <= 4.0f);
        tick(13u, frames > 4.0f && frames <= 8.0f);
        tick(14u, frames > 8.0f && frames <= 16.0f);
        tick(15u, frames > 16.0f && frames <= 32.0f);
        tick(16u, frames > 32.0f);
        if (signal == kSignalLamps || signal == kSignalBounce) {
            const float3 mean = average_at(p);  // the colour's second moment less the average's (rt_lights_variance.hlsl)
            put(17u, sqrt(max(g_moments.Load(int3(p, 0)).g - dot(mean * mean, kLum), 0.0f)));
        }
        for (uint why = 0u; why <= 6u; ++why) {
            tick(18u + why, lost == why);
        }
        tick(27u, taps < 1.0f);
        tick(28u, taps >= 1.0f && taps < 6.0f);
        tick(29u, taps >= 6.0f && taps < 16.0f);
        tick(30u, taps >= 16.0f);
        if (lost == 0u) {
            const float4 before = g_average_before.Load(int3(was, 0));
            const float held_before = signal == kSignalNear ? before.r : dot(light_of(before, false), kLum);
            put(25u, abs(held - held_before));
            // Where the eye's move alone would have put the point: what is past a quarter of a pixel is its own.
            const float4 at = float4(rt_eye_ray(g_ray, (half_size ? float2(p) * 2.0f : float2(p)) + 0.5f) * guide.r, 1.0f);
            const float3 then = float3(dot(g_before[0], at), dot(g_before[1], at), dot(g_before[2], at));
            const float2 seen = (then.xy / max(-then.z, 1e-3f) - g_ray_before.yw) / g_ray_before.xz;
            const float2 moved = (half_size ? (float2(p) + motion.xy) * 2.0f : float2(p) + motion.xy) + 0.5f - seen;
            const bool own_move = dot(moved, moved) > 0.0625f;
            tick(26u, own_move);
            // A still point whose blocker (the sun) or mirrored thing (a reflection) stands elsewhere than it did.
            float far_ = 0.0f, far_before = 0.0f;
            if (signal == kSignalSun) {
                far_ = g_own.Load(int3(p, 0)).r;
                far_before = g_own_before.Load(int3(was, 0)).r;
            } else if (signal == kSignalReflections) {
                far_ = g_average.Load(int3(p, 0)).a;
                far_before = before.a;
            }
            tick(31u, !own_move && far_ > 0.0f && far_before > 0.0f && abs(far_ - far_before) > 0.1f * far_before);
            if (signal == kSignalLamps) {
                // The lamp kept now and the one kept then, by this frame's numbers (rt_lights.hlsl lamp_kept).
                const float2 now_kept = g_own.Load(int3(p, 0)).rg, then_kept = g_own_before.Load(int3(was, 0)).rg;
                const uint now_lamp = uint(now_kept.r) + (uint(now_kept.g) & 7u) * 1024u;
                const uint then_lamp = uint(then_kept.r) + (uint(then_kept.g) & 7u) * 1024u;
                const uint carried = then_lamp != 0u && then_lamp <= g_kept.y ? g_drops.Load(g_kept.x + (then_lamp - 1u) * 4u) : 0xFFFFFFFFu;
                tick(32u, now_lamp != 0u && now_lamp - 1u == carried);
                tick(33u, now_lamp != 0u && now_lamp - 1u != carried);
                tick(34u, now_lamp == 0u);
                tick(35u, then_lamp != 0u && carried >= g_glow.w);
            }
        }
    }
    if (shown) {
        const float3 reasons[7] = {float3(0.02f, 0.2f, 0.02f), float3(0.5f, 0.5f, 0.5f), float3(0.0f, 0.4f, 0.8f), float3(0.1f, 0.1f, 0.6f),
                                   float3(0.8f, 0.0f, 0.0f), float3(0.8f, 0.5f, 0.0f), float3(0.7f, 0.0f, 0.7f)};
        const float age = saturate(frames / (32.0f * rt_history_scale()));
        show(id.xy, stage == 1u ? raw : stage == 2u ? average : stage == 3u ? float3(1.0f - age, age, frames <= 1.5f ? 1.0f : 0.0f)
                  : stage == 4u ? reasons[lost] : result);
    }
}
