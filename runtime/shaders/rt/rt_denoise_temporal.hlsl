// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The unified denoiser's second pass: each signal over time, by two averages of fixed lengths (rt_history.hlsli rt_remember): the slow of
// up to half a second is the light shown, the fast of a twelfth says where the light has gone, in its luma and both chromas: as long at
// any frame rate. A memory still young goes on from what the frame before showed (rt_shown_for).
// The diffuse is found by its surface's move, the specular by its image's (rt_denoise_preblur.hlsl): one place each, tested for the same
// surface there (rt_footprint) and read between its pixels by a cubic of five filtered reads where all four about the place are the
// surface's own, inside those four's range (never negative, never past them). Where the image's place shows another surface the
// surface's own place is read and its age cut short, so the light starts near what it was.
// How long a memory lasts is asked of what it holds itself (rt_wide_vote): whole where the light stands, short where it goes on changing.
// Writes the averages, and for the blurs how far each signal strays from frame to frame and pixel to pixel, both together: the variance
// about the pixel is never dropped, however old its history.
// Pass constants: g_pass.w bit 0 the frame before's averages are there.
#include "rt_denoise_common.hlsli"
#define RT_TILE_GROUP 16
#include "rt_denoise_tile.hlsli"

Texture2D<float4> g_diffuse : register(t9);
Texture2D<float4> g_specular : register(t10);
Texture2D<float4> g_guide : register(t11);
Texture2D<float4> g_guide_before : register(t12);
Texture2D<float4> g_motion : register(t13);
Texture2D<float4> g_move : register(t14);  // xy the image's move, z the lobe's roughness, w the frames it may hold
Texture2D<float4> g_diffuse_slow_before : register(t15);   // rgb, a the frames and the votes for a change (rt_frames_with)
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
        m.frames += floor(s.a) * w;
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
// light against the fast average at the place it had, and that average against the slow one there. A glossy surface's disc is as narrow as its lobe: a
// mirror's image is no even light.
static const uint kWideTaps = 32u;
static const float kWideReach = 24.0f;
struct Wide {
    float3 now, fast, slow, off_now, off_kept;
    float count, votes;
};
void wide_add(inout Wide w, float3 now, float3 fast, float3 slow, uint votes) {
    const float3 a = now - fast, b = fast - slow;
    w.now += now;
    w.fast += fast;
    w.slow += slow;
    w.off_now += a * a;
    w.off_kept += b * b;
    w.count += 1.0f;
    w.votes += float(votes & 255u) / 255.0f;
}
uint wide_votes(float kept) {
    return uint(rt_votes_of(kept) * 255.0f + 0.5f);
}
// Asked at the corners of squares of 8 x 8, nine in a group, and a pixel follows the four about it that show its surface, the nearer the more. Groups side
// by side ask the same at the corners they share: with one answer for a whole square it stood in a moving shadow.
static const uint kCorners = 9u, kTapsAll = kCorners * kWideTaps;
groupshared uint3 s_tap_d[kTapsAll], s_tap_s[kTapsAll];  // now, fast, slow of each tap (rt_pack_light)
groupshared uint s_tapped[kTapsAll];                     // bit 0 the diffuse's is there, 1 the specular's; from bit 2 and 10 their votes so far, eight bits each
struct Change {
    float3 lately, kept;  // rt_widely_followed's
    float votes;          // rt_votes
};
// Summed in two steps, eight threads a corner and then one: by one alone the rest of the group waited, a sixth of the pass.
static const uint kParts = 8u;
groupshared Wide s_part_d[kCorners * kParts], s_part_s[kCorners * kParts];
groupshared Change s_change_d[kCorners], s_change_s[kCorners];
uint2 corner_of(uint corner) {
    return uint2(corner % 3u, corner / 3u) * 8u;
}
uint wide_tap(uint2 group, uint flat, int2 size) {
    const uint k = flat % kWideTaps;
    const int2 pixel = int2(group * 16u + corner_of(flat / kWideTaps));
    uint tapped = 0u;
    if (all(pixel < size)) {
        const float4 guide = g_guide.Load(int3(pixel, 0)), motion = g_motion.Load(int3(pixel, 0)), move = g_move.Load(int3(pixel, 0));
        const float2 tap = denoise_tap(k, kWideTaps, denoise_turn(uint2(pixel), g_more.y)) * kWideReach;
        const int2 by = int2(floor(tap + 0.5f)), at = pixel + by;
        if (guide.a != 0.0f && motion.z > 0.0f && all(at >= 0) && all(at < size)) {
            const float4 theirs = g_guide.Load(int3(at, 0));
            const float3 normal = rt_unpack_normal(guide.a);
            if (denoise_same_item(guide, theirs) && dot(rt_unpack_normal(theirs.a), normal) >= 0.9f &&
                denoise_plane(denoise_place(at, theirs.r), denoise_place(pixel, guide.r), normal, 0.004f * guide.r + 1.0f) > 0.0f) {
                const int3 from = int3(int2(floor(float2(pixel) + 0.5f + motion.xy)) + by, 0);
                const float4 diffuse = g_diffuse.Load(int3(at, 0));
                if (diffuse.a >= 0.0f && all(from.xy >= 0) && all(from.xy < size) && denoise_same_item(guide, g_guide_before.Load(from))) {
                    const float4 slow = g_diffuse_slow_before.Load(from);
                    s_tap_d[flat] = uint3(rt_pack_light(diffuse.rgb), rt_pack_light(g_diffuse_fast_before.Load(from).rgb), rt_pack_light(slow.rgb));
                    tapped |= 1u | wide_votes(slow.a) << 2u;
                }
                const int2 near = int2(floor(tap * smoothstep(0.05f, 0.3f, move.z) + 0.5f)), own = pixel + near;
                const int3 beside = int3(int2(floor(float2(pixel) + 0.5f + move.xy)) + near, 0);
                if (move.z > 0.05f && all(own >= 0) && all(own < size) && all(beside.xy >= 0) && all(beside.xy < size) && denoise_same_item(guide, g_guide.Load(int3(own, 0))) &&
                    denoise_same_item(guide, g_guide_before.Load(beside))) {
                    const float4 specular = g_specular.Load(int3(own, 0)), slow = g_specular_slow_before.Load(beside);
                    s_tap_s[flat] = uint3(rt_pack_light(specular.rgb), rt_pack_light(g_specular_fast_before.Load(beside).rgb), rt_pack_light(slow.rgb));
                    tapped |= specular.a >= 0.0f ? 2u | wide_votes(slow.a) << 10u : 0u;
                }
            }
        }
    }
    return tapped;
}
Change wide_change(Wide w, float spread, float3 slow) {
    Change c;
    c.lately = rt_wide_change(w.now, w.fast, w.off_now, w.count, rt_unperceived(spread, rt_ycocg_luma(slow)), kRtWideSureNow);
    c.kept = rt_wide_change(w.fast, w.slow, w.off_kept, w.count, 0.0f, kRtWideSureKept);
    c.votes = rt_votes(w.votes / max(w.count, 1.0f), rt_wide_vote(w.fast, w.slow, w.off_kept, w.count), rt_history_scale());
    return c;
}
void wide_part(uint part) {
    Wide d = (Wide)0, s = (Wide)0;
    [unroll] for (uint k = 0u; k < kWideTaps / kParts; ++k) {
        const uint from = part * (kWideTaps / kParts) + k;
        if ((s_tapped[from] & 1u) != 0u) {
            wide_add(d, rt_light_of(s_tap_d[from].x), rt_light_of(s_tap_d[from].y), rt_light_of(s_tap_d[from].z), s_tapped[from] >> 2u);
        }
        if ((s_tapped[from] & 2u) != 0u) {
            wide_add(s, rt_light_of(s_tap_s[from].x), rt_light_of(s_tap_s[from].y), rt_light_of(s_tap_s[from].z), s_tapped[from] >> 10u);
        }
    }
    s_part_d[part] = d;
    s_part_s[part] = s;
}
Wide wide_both(Wide a, Wide b) {
    a.now += b.now;
    a.fast += b.fast;
    a.slow += b.slow;
    a.off_now += b.off_now;
    a.off_kept += b.off_kept;
    a.count += b.count;
    a.votes += b.votes;
    return a;
}
void wide_sum(uint2 group, uint which) {
    Wide d = (Wide)0, s = (Wide)0;
    [unroll] for (uint part = 0u; part < kParts; ++part) {
        d = wide_both(d, s_part_d[which * kParts + part]);
        s = wide_both(s, s_part_s[which * kParts + part]);
    }
    const int2 corner = int2(group * 16u + corner_of(which));
    const float2 middle = float2(corner) + 0.5f;
    const int3 stood = int3(int2(floor(middle + g_motion.Load(int3(corner, 0)).xy)), 0), seen = int3(int2(floor(middle + g_move.Load(int3(corner, 0)).xy)), 0);
    s_change_d[which] = wide_change(d, g_diffuse_fast_before.Load(stood).a, g_diffuse_slow_before.Load(stood).rgb);
    s_change_s[which] = wide_change(s, g_specular_fast_before.Load(seen).a, g_specular_slow_before.Load(seen).rgb);
}

// A pixel of a surface: both signals averaged.
void remember_pixel(uint2 id, uint2 local, int2 size) {
    const int2 pixel = int2(id);
    const int3 here = int3(pixel, 0);
    const int middle = tile_at(local);
    const float4 guide = g_guide.Load(here);
    const float3 normal = rt_unpack_normal(guide.a);
    const float4 own_d = rt_whole4(s_diffuse[middle]), own_s = rt_whole4(s_specular[middle]), move = g_move.Load(here);
    Sums sum_d = (Sums)0, sum_s = (Sums)0;
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            const int at = middle + y * kTileSide + x;
            if (at != middle && !tile_same(middle, normal, at)) {
                continue;
            }
            const float4 d = rt_whole4(s_diffuse[at]), s = rt_whole4(s_specular[at]);
            if (d.a >= 0.0f) {
                sums_add(sum_d, d.rgb, float(x), float(y));
            }
            if (s.a >= 0.0f) {
                sums_add(sum_s, s.rgb, float(x), float(y));
            }
        }
    }
    About about_d = sums_about(sum_d), about_s = sums_about(sum_s);
    RtMemory was_d = (RtMemory)0, was_s = (RtMemory)0;
    float votes_d = 0.0f, votes_s = 0.0f;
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
            const uint first = (local.y >> 3u) * 3u + (local.x >> 3u);
            const uint four[4] = {first, first + 1u, first + 3u, first + 4u};
            float4 near = rt_corner_shares(local & 7u);
            [unroll] for (uint c = 0u; c < 4u; ++c) {
                near[c] = tile_same(middle, normal, tile_at(corner_of(four[c]))) ? near[c] : 0.0f;
            }
            const float all_near = dot(near, 1.0f);
            [branch] if (all_near > 0.0f) {
                Change by_d = (Change)0, by_s = (Change)0;
                [unroll] for (uint k = 0u; k < 4u; ++k) {
                    const float share = near[k] / all_near;
                    by_d.lately += s_change_d[four[k]].lately * share;
                    by_d.kept += s_change_d[four[k]].kept * share;
                    votes_d += s_change_d[four[k]].votes * share;
                    votes_s += s_change_s[four[k]].votes * share;
                    by_s.lately += s_change_s[four[k]].lately * share;
                    by_s.kept += s_change_s[four[k]].kept * share;
                }
                if (was_d.frames >= 0.5f && about_d.count > 0.0f) {
                    was_d = rt_widely_followed(was_d, by_d.lately, by_d.kept, about_d.mean);
                }
                if (was_s.frames >= 0.5f && about_s.count > 0.0f && move.z > 0.05f) {
                    was_s = rt_widely_followed(was_s, by_s.lately, by_s.kept, about_s.mean);
                }
            }
            about_d.grain = was_d.frames >= 1.0f ? rt_grain_alone(about_d.grain, about_d.middle - rt_perceive(was_d.fast), about_d.count) : about_d.grain;
            about_s.grain = was_s.frames >= 1.0f ? rt_grain_alone(about_s.grain, about_s.middle - rt_perceive(was_s.fast), about_s.count) : about_s.grain;
        }
    }
    const float rate = rt_history_scale();
    float changed_d = 0.0f, changed_s = 0.0f;
    RtMemory d = was_d, s = was_s;
    if (about_d.count > 0.0f) {
        d = rt_remember(was_d, own_d.a >= 0.0f ? lerp(own_d.rgb, about_d.mean, about_d.lone) : about_d.mean, about_d.mean, about_d.middle, about_d.grain,
                        rt_frames_sure(rt_lasts(kRtSlowFrames, rate), votes_d, rate), rate, changed_d);
    }
    if (about_s.count > 0.0f) {
        s = rt_remember(was_s, own_s.a >= 0.0f ? lerp(own_s.rgb, about_s.mean, about_s.lone * smoothstep(0.03f, 0.2f, move.z)) : about_s.mean, about_s.mean, about_s.middle, about_s.grain,
                        rt_frames_sure(max(move.w, 1.0f), votes_s, rate), rate, changed_s);
    }
    const float toss = denoise_turn(id, g_more.y) / 6.2831853f;
    g_diffuse_slow[id] = rt_finite(float4(d.slow, rt_frames_with(d.frames, votes_d, toss)));
    g_diffuse_fast[id] = rt_finite(float4(d.fast, d.spread));
    g_specular_slow[id] = rt_finite(float4(s.slow, rt_frames_with(s.frames, votes_s, toss)));
    g_specular_fast[id] = rt_finite(float4(s.fast, s.spread));
    // Over space and over time at once, never the one for the other.
    const float stray_d = rt_stray(about_d.grain, d.spread), stray_s = rt_stray(about_s.grain, s.spread);
    const float moved_d = was_d.frames >= 1.0f ? rt_apart(rt_perceive(d.slow), rt_perceive(was_d.slow)) : 0.0f;
    const float moved_s = was_s.frames >= 1.0f ? rt_apart(rt_perceive(s.slow), rt_perceive(was_s.slow)) : 0.0f;
    const bool lit_d = changed_d > 0.5f && moved_d > 0.2f, lit_s = changed_s > 0.5f && moved_s > 0.2f;
    g_noise[id] = rt_finite(float4(rt_noise_left(stray_d, d.frames, kRtHeldDiffuse, rate), rt_noise_left(stray_s, s.frames, kRtHeldSpecular, rate), rt_ages(d.frames, s.frames), lit_d ? -1.0f : 1.0f));
    g_specular_changed[id] = lit_s ? 1.0f : 0.0f;
}

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_diffuse_slow.GetDimensions(width, height);
    tile_read(group.xy, flat, int2(width, height), g_guide, g_diffuse, g_specular);
    GroupMemoryBarrierWithGroupSync();
    const bool kept = (g_pass.w & 1u) != 0u && g_kept.z != 0u;
    [loop] for (uint k = flat; k < kTapsAll; k += 256u) {
        s_tapped[k] = kept ? wide_tap(group.xy, k, int2(width, height)) : 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    if (flat < kCorners * kParts) {
        wide_part(flat);
    }
    GroupMemoryBarrierWithGroupSync();
    if (flat < kCorners) {
        wide_sum(group.xy, flat);
    }
    GroupMemoryBarrierWithGroupSync();
    if (id.x < width && id.y < height) {
        if (g_guide.Load(int3(id.xy, 0)).a != 0.0f) {
            remember_pixel(id.xy, local.xy, int2(width, height));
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
