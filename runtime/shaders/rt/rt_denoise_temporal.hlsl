// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The unified denoiser's second pass: each signal over time, by two averages of fixed lengths (rt_history.hlsli rt_remember): the slow of
// up to half a second is the light shown, the fast of a twelfth says where the light has gone, in its luma and both chromas: as long at
// any frame rate. A memory still young goes on from what the frame before showed (rt_shown_for).
// The diffuse is found by its surface's move, the specular by its image's (rt_denoise_preblur.hlsl): one place each, tested for the same
// surface there (rt_footprint) and read between its pixels by a cubic of five filtered reads where all four about the place are the
// surface's own, inside those four's range (never negative, never past them). Where the image's place shows another surface the
// surface's own place is read and its age cut short, so the light starts near what it was.
// Writes the averages, and for the blurs how far each signal strays from frame to frame and pixel to pixel, both together: the variance
// about the pixel is never dropped, however old its history.
// Pass constants: g_pass.w bit 0 the frame before's averages are there.
#include "rt_denoise_common.hlsli"

Texture2D<float4> g_diffuse : register(t9);
Texture2D<float4> g_specular : register(t10);
Texture2D<float4> g_guide : register(t11);
Texture2D<float4> g_guide_before : register(t12);
Texture2D<float4> g_motion : register(t13);
Texture2D<float4> g_move : register(t14);  // xy the image's move, z the lobe's roughness, w the frames it may hold
Texture2D<float4> g_diffuse_slow_before : register(t15);   // rgb, a the frames
Texture2D<float4> g_diffuse_fast_before : register(t16);   // rgb, a the spread
Texture2D<float4> g_specular_slow_before : register(t17);
Texture2D<float4> g_specular_fast_before : register(t18);
Texture2D<float4> g_diffuse_shown_before : register(t19);  // what the frame before showed of the two (rt_denoise_postblur.hlsl)
Texture2D<float4> g_specular_shown_before : register(t20);
SamplerState g_linear : register(s0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_diffuse_slow : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_diffuse_fast : register(u1);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_specular_slow : register(u2);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_specular_fast : register(u3);
// x, y how much noise is left in the diffuse and the specular, perceived; z their ages (rt_ages); a -1 where the diffuse changed (rt_reactive.hlsl)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_noise : register(u4);
RT_FORMAT(r16f) RWTexture2D<float> g_specular_changed : register(u5);  // 1 where the specular changed (rt_reactive.hlsl)

struct About {
    float3 mean;          // the light of the 3 x 3 of the pixel's surface
    float3 middle;        // perceived: their mean
    float3 grain;         // their spread about a slope laid through them (rt_grain)
    float count;
    float lone;           // how surely one of them alone is far brighter than all the rest, 0 to 1
};
struct Sums {
    float3 light, first, square, across, down;
    float count, top;
};
void sums_add(inout Sums s, float3 light, float x, float y) {
    const float3 v = rt_perceive(light);
    s.light += light;
    s.first += v;
    s.square += v * v;
    s.across += v * x;
    s.down += v * y;
    s.count += 1.0f;
    s.top = max(s.top, v.x);
}
About sums_about(Sums s) {
    About a;
    const float n = max(s.count, 1.0f);
    a.count = s.count;
    a.mean = s.light / n;
    a.middle = s.first / n;
    const float3 variance = max(s.square / n - a.middle * a.middle, 0.0f);
    a.grain = sqrt(variance);
    a.lone = rt_lone(s.top, s.first.x, s.square.x, s.count);
    if (s.count > 8.5f) {
        const float3 across = s.across / 6.0f, down = s.down / 6.0f;
        a.grain = float3(rt_grain(variance.x, across.x, down.x), rt_grain(variance.y, across.y, down.y), rt_grain(variance.z, across.z, down.z));
    }
    return a;
}

// What the frame before remembers about `centre` (a pixel's middle there), from the four pixels `taken` names. False: nothing.
bool memory_at(Texture2D<float4> slow, Texture2D<float4> fast, float2 centre, uint taken, float2 size, out RtMemory m) {
    m.slow = m.fast = float3(0.0f, 0.0f, 0.0f);
    m.frames = m.spread = m.stands = 0.0f;
    const float2 at = centre - 0.5f, corner = floor(at), part = at - corner;
    float3 least = float3(1.0e9f, 1.0e9f, 1.0e9f), most = float3(0.0f, 0.0f, 0.0f);
    float weight = 0.0f;
    [unroll] for (int tap = 0; tap < 4; ++tap) {
        if ((taken >> uint(tap) & 1u) == 0u) {
            continue;
        }
        const int2 offset = int2(tap & 1, tap >> 1);
        const int3 from = int3(int2(corner) + offset, 0);
        const float4 s = slow.Load(from);
        if (!(s.a > 0.0f)) {
            taken &= ~(1u << uint(tap));
            continue;
        }
        const float4 f = fast.Load(from);
        const float w = (offset.x != 0 ? part.x : 1.0f - part.x) * (offset.y != 0 ? part.y : 1.0f - part.y);
        m.slow += s.rgb * w;
        m.fast += f.rgb * w;
        m.frames += s.a * w;
        m.spread += f.a * w;
        least = min(least, s.rgb);
        most = max(most, s.rgb);
        weight += w;
    }
    const bool found = weight >= 0.01f;
    weight = max(weight, 0.01f);
    m.slow /= weight;
    m.fast /= weight;
    m.frames = m.frames / weight * saturate(2.0f * weight);  // a sliver of its surface is little to go by
    m.spread /= weight;
    [branch] if (taken == 15u && any(part > 0.02f) && any(part < 0.98f)) {
        // Catmull-Rom by five filtered reads: the four corners' shares are next to nothing.
        const float4 across = rt_cubic(part.x), down = rt_cubic(part.y);
        const float2 mid = float2(across.y + across.z, down.y + down.z);
        const float2 inner = (corner + 0.5f + float2(across.z, down.z) / mid) / size;
        const float2 low = (corner - 0.5f) / size, high = (corner + 2.5f) / size;
        const float w0 = mid.x * mid.y, w1 = across.x * mid.y, w2 = across.w * mid.y, w3 = mid.x * down.x, w4 = mid.x * down.w;
        const float3 sum = slow.SampleLevel(g_linear, inner, 0.0f).rgb * w0 + slow.SampleLevel(g_linear, float2(low.x, inner.y), 0.0f).rgb * w1 +
                           slow.SampleLevel(g_linear, float2(high.x, inner.y), 0.0f).rgb * w2 +
                           slow.SampleLevel(g_linear, float2(inner.x, low.y), 0.0f).rgb * w3 +
                           slow.SampleLevel(g_linear, float2(inner.x, high.y), 0.0f).rgb * w4;
        m.slow = clamp(sum / (w0 + w1 + w2 + w3 + w4), least, most);
    }
    return found;
}

// A young memory at `centre` begins from what the frame before showed there (rt_shown_for).
void memory_shown(Texture2D<float4> shown, float2 centre, uint taken, inout RtMemory m) {
    [branch] if (m.frames >= 0.5f && m.frames < kRtShownFrames) {
        const float2 at = centre - 0.5f, corner = floor(at), part = at - corner;
        float3 sum = float3(0.0f, 0.0f, 0.0f);
        float weight = 0.0f;
        [unroll] for (int tap = 0; tap < 4; ++tap) {
            const int2 offset = int2(tap & 1, tap >> 1);
            const float w = (taken >> uint(tap) & 1u) != 0u ? (offset.x != 0 ? part.x : 1.0f - part.x) * (offset.y != 0 ? part.y : 1.0f - part.y) : 0.0f;
            if (w > 0.0f) {
                sum += shown.Load(int3(int2(corner) + offset, 0)).rgb * w;
                weight += w;
            }
        }
        sum /= max(weight, 0.01f);
        m.stands = weight > 0.01f ? rt_shown_for(m, sum) : 0.0f;
        m.slow = lerp(m.slow, sum, m.stands);
        m.stands *= kRtShownFrames;
    }
}

// How much each signal's light about a pixel has changed (rt_wide_change): by kWideTaps pixels of its surface over a disc of kWideReach, each this frame's
// light against the fast average at the place it had (`stood`, the mirror's `seen`), and that average against the slow one there. `open` the share of the
// disc a glossy surface's may have: a mirror's image is no even light.
static const uint kWideTaps = 16u;
static const float kWideReach = 24.0f;
struct Wide {
    float3 now, fast, slow, off_now, off_kept;
    float count;
};
void wide_add(inout Wide w, float4 light, float3 fast, float3 slow) {
    if (light.a >= 0.0f) {
        const float3 a = light.rgb - fast, b = fast - slow;
        w.now += light.rgb;
        w.fast += fast;
        w.slow += slow;
        w.off_now += a * a;
        w.off_kept += b * b;
        w.count += 1.0f;
    }
}
RtMemory wide_followed(Wide w, RtMemory m, float3 about) {
    const float own = rt_unperceived(m.spread, rt_ycocg_luma(m.slow));
    return rt_widely_followed(m, rt_wide_change(w.now, w.fast, w.off_now, w.count, own, kRtWideSureNow), rt_wide_change(w.fast, w.slow, w.off_kept, w.count, 0.0f, kRtWideSureKept), about);
}
void wide_change(int2 pixel, float2 stood, float2 seen, bool diffuse, bool specular, float open, int2 size, float4 guide, float3 normal, float3 about_d, float3 about_s, inout RtMemory d,
                 inout RtMemory s) {
    Wide wide_d = (Wide)0, wide_s = (Wide)0;
    const float3 place = denoise_place(pixel, guide.r);
    const int2 there = int2(floor(stood)), image = int2(floor(seen));
    const float room = 0.004f * guide.r + 1.0f, turn = denoise_turn(uint2(pixel), g_more.y);
    [loop] for (uint k = 0u; k < kWideTaps; ++k) {
        const float2 tap = denoise_tap(k, kWideTaps, turn) * kWideReach;
        const int2 by = int2(floor(tap + 0.5f)), at = pixel + by;
        if (any(at < 0) || any(at >= size)) {
            continue;
        }
        const float4 theirs = g_guide.Load(int3(at, 0));
        if (!denoise_same_item(guide, theirs) || dot(rt_unpack_normal(theirs.a), normal) < 0.9f || denoise_plane(denoise_place(at, theirs.r), place, normal, room) <= 0.0f) {
            continue;
        }
        const int3 from = int3(there + by, 0);
        if (diffuse && all(from.xy >= 0) && all(from.xy < size) && denoise_same_item(guide, g_guide_before.Load(from))) {
            wide_add(wide_d, g_diffuse.Load(int3(at, 0)), g_diffuse_fast_before.Load(from).rgb, g_diffuse_slow_before.Load(from).rgb);
        }
        const int2 near = int2(floor(tap * open + 0.5f));
        const int3 beside = int3(image + near, 0), own = int3(pixel + near, 0);
        if (specular && all(own.xy >= 0) && all(own.xy < size) && all(beside.xy >= 0) && all(beside.xy < size) && denoise_same_item(guide, g_guide.Load(own)) &&
            denoise_same_item(guide, g_guide_before.Load(beside))) {
            wide_add(wide_s, g_specular.Load(own), g_specular_fast_before.Load(beside).rgb, g_specular_slow_before.Load(beside).rgb);
        }
    }
    d = wide_followed(wide_d, d, about_d);
    s = wide_followed(wide_s, s, about_s);
}

// A pixel of a surface: both signals averaged.
void remember_pixel(uint2 id, int2 size) {
    const int2 pixel = int2(id);
    const int3 here = int3(pixel, 0);
    const float4 guide = g_guide.Load(here);
    const float3 normal = rt_unpack_normal(guide.a);
    const float4 own_d = g_diffuse.Load(here), own_s = g_specular.Load(here), move = g_move.Load(here);
    Sums sum_d = (Sums)0, sum_s = (Sums)0;
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            const int3 at = int3(pixel + int2(x, y), 0);
            if (any(at.xy < 0) || any(at.xy >= size)) {
                continue;
            }
            const bool middle = x == 0 && y == 0;
            if (!middle && !rt_same_surface_now(guide, g_guide.Load(at))) {
                continue;
            }
            const float4 d = g_diffuse.Load(at), s = g_specular.Load(at);
            if (d.a >= 0.0f) {
                sums_add(sum_d, d.rgb, float(x), float(y));
            }
            if (s.a >= 0.0f) {
                sums_add(sum_s, s.rgb, float(x), float(y));
            }
        }
    }
    const About about_d = sums_about(sum_d), about_s = sums_about(sum_s);
    RtMemory was_d = (RtMemory)0, was_s = (RtMemory)0;
    if ((g_pass.w & 1u) != 0u && g_kept.z != 0u) {
        const float4 motion = g_motion.Load(here);
        if (motion.z > 0.0f) {
            const float3 carried = rt_normal_before(normal);
            const bool moves = rt_surface_moves(pixel, guide.r, motion);
            const float2 stood = float2(pixel) + 0.5f + motion.xy, seen = float2(pixel) + 0.5f + move.xy;
            float3 then;
            const uint taken = rt_footprint(g_guide_before, int2(floor(stood - 0.5f)), size, guide, motion.z, carried, moves, kRtSameFacing, then);
            const bool known = memory_at(g_diffuse_slow_before, g_diffuse_fast_before, stood, taken, float2(size), was_d);
            was_d.frames = known ? rt_revalidated(was_d.frames) : 0.0f;
            memory_shown(g_diffuse_shown_before, stood, taken, was_d);
            // The image's place: a point of the surface's plane there.
            const float3 on = rt_eye_ray(g_ray_before, stood) * motion.z, ray = rt_eye_ray(g_ray_before, seen);
            const float along = dot(ray, then);
            const float away = along < -1e-4f ? dot(on, then) / along : -1.0f;
            bool found = false;
            uint image = 0u;
            if (away > 0.0f) {
                float3 ignored;
                image = rt_footprint(g_guide_before, int2(floor(seen - 0.5f)), size, guide, away, then, true, 0.9f, ignored);
                found = memory_at(g_specular_slow_before, g_specular_fast_before, seen, image, float2(size), was_s);
            }
            const bool by_image = found;
            if (!found && memory_at(g_specular_slow_before, g_specular_fast_before, stood, taken, float2(size), was_s)) {
                was_s.frames = min(was_s.frames, kRtFreshFrames);
                found = true;
            }
            was_s.frames = found ? rt_revalidated(was_s.frames) : 0.0f;
            memory_shown(g_specular_shown_before, by_image ? seen : stood, by_image ? image : taken, was_s);
            const bool diffuse = was_d.frames >= 0.5f && about_d.count > 0.0f, specular = was_s.frames >= 0.5f && about_s.count > 0.0f && move.z > 0.05f;
            [branch] if (diffuse || specular) {
                wide_change(pixel, stood, by_image ? seen : stood, diffuse, specular, smoothstep(0.05f, 0.3f, move.z), size, guide, normal, about_d.mean, about_s.mean, was_d, was_s);
            }
        }
    }
    const float rate = rt_history_scale();
    float changed_d = 0.0f, changed_s = 0.0f;
    RtMemory d = was_d, s = was_s;
    if (about_d.count > 0.0f) {
        d = rt_remember(was_d, own_d.a >= 0.0f ? lerp(own_d.rgb, about_d.mean, about_d.lone) : about_d.mean, about_d.mean, about_d.middle, about_d.grain, rt_lasts(kRtSlowFrames, rate), rate, changed_d);
    }
    if (about_s.count > 0.0f) {
        s = rt_remember(was_s, own_s.a >= 0.0f ? lerp(own_s.rgb, about_s.mean, about_s.lone * smoothstep(0.03f, 0.2f, move.z)) : about_s.mean, about_s.mean, about_s.middle, about_s.grain, max(move.w, 1.0f), rate, changed_s);
    }
    g_diffuse_slow[id] = rt_finite(float4(d.slow, d.frames));
    g_diffuse_fast[id] = rt_finite(float4(d.fast, d.spread));
    g_specular_slow[id] = rt_finite(float4(s.slow, s.frames));
    g_specular_fast[id] = rt_finite(float4(s.fast, s.spread));
    // Over space and over time at once, never the one for the other.
    const float stray_d = rt_stray(about_d.grain, d.spread), stray_s = rt_stray(about_s.grain, s.spread);
    const float moved_d = was_d.frames >= 1.0f ? rt_apart(rt_perceive(d.slow), rt_perceive(was_d.slow)) : 0.0f;
    const float moved_s = was_s.frames >= 1.0f ? rt_apart(rt_perceive(s.slow), rt_perceive(was_s.slow)) : 0.0f;
    const bool lit_d = changed_d > 0.5f && moved_d > 0.2f, lit_s = changed_s > 0.5f && moved_s > 0.2f;
    g_noise[id] = rt_finite(float4(rt_noise_moved(rt_noise_left(stray_d, d.frames, kRtHeldDiffuse, rate), moved_d, changed_d),
                                   rt_noise_moved(rt_noise_left(stray_s, s.frames, kRtHeldSpecular, rate), moved_s, changed_s), rt_ages(d.frames, s.frames), lit_d ? -1.0f : 1.0f));
    g_specular_changed[id] = lit_s ? 1.0f : 0.0f;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_diffuse_slow.GetDimensions(width, height);
    if (id.x < width && id.y < height) {
        if (g_guide.Load(int3(id.xy, 0)).a != 0.0f) {
            remember_pixel(id.xy, int2(width, height));
        } else {
            g_diffuse_slow[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            g_diffuse_fast[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            g_specular_slow[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            g_specular_fast[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            g_noise[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            g_specular_changed[id.xy] = 0.0f;
        }
    }
}
