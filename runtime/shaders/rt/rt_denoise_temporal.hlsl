// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The unified denoiser's second pass: each signal over time, by two averages of fixed lengths (rt_history.hlsli rt_remember): the slow of
// up to half a second is the light shown, the fast of a twelfth says where the light has gone, in its luma and both chromas: as long at
// any frame rate. A memory still young goes on from what the frame before showed (rt_shown_for).
// The diffuse is found by its surface's move, the specular by its image's (rt_denoise_preblur.hlsl): one place each, tested for the same
// surface there (rt_footprint). Between its pixels the slow one is read by a cubic of twelve, each of the outer eight tested too: where one shows
// another surface the pixel's own beside it stands for it, so an edge stays as sharp as it was however long the picture moves. Never negative, and
// inside the inner four's range. Where the image's place shows another surface the surface's own place is read and its age cut short, so the light starts near what it was.
// The fast one is each pixel's own; what it is compared by is its mean over the 3 x 3 about the pixel, made here and not kept.
// A memory lasts for as long as the light about it stands: its two averages say when it no longer does (rt_history.hlsli rt_sure), and what changes by itself is
// held for a few frames alone (rt_denoise_preblur.hlsl).
// Writes the averages, and for the blurs how far each signal strays from frame to frame and pixel to pixel, both together: the variance
// about the pixel is never dropped, however old its history.
// Pass constants: g_pass.w bit 0 the frame before's averages are there.
#include "rt_denoise_common.hlsli"
#include "rt_denoise_tile.hlsli"

Texture2D<uint2> g_signals : register(t9);
Texture2D<float4> g_guide : register(t10);
Texture2D<float4> g_guide_before : register(t11);
Texture2D<float4> g_motion : register(t12);
Texture2D<float2> g_move : register(t13);         // the specular image's move, pixels
Texture2D<uint2> g_slow_before : register(t14);
Texture2D<uint> g_diffuse_fast_before : register(t15);
Texture2D<uint> g_specular_fast_before : register(t16);
Texture2D<uint> g_diffuse_shown_before : register(t17);  // what the frame before showed of the two (rt_denoise_postblur.hlsl)
Texture2D<uint> g_specular_shown_before : register(t18);
Texture2D<uint> g_traits : register(t19);                // denoise_traits
Texture2D<uint> g_ages_before : register(t20);           // denoise_age
RT_FORMAT(rg32ui) RWTexture2D<uint2> g_slow : register(u0);
RT_FORMAT(r32ui) RWTexture2D<uint> g_diffuse_fast : register(u1);
RT_FORMAT(r32ui) RWTexture2D<uint> g_specular_fast : register(u2);
RT_FORMAT(r32ui) RWTexture2D<uint> g_ages : register(u3);
RT_FORMAT(r32ui) RWTexture2D<uint> g_told : register(u4);  // denoise_told

static const int kRing = 4 * (kTileSide - 1);  // the tile's pixels round the group's own
groupshared uint2 s_fast[kTileSide * kTileSide];          // the frame before's fast averages where each pixel of the tile stood
groupshared uint2 s_slow[kTileSide * kTileSide];          // and the slow ones, read the same way
// This frame's two signals as the eye takes them (rt_perceive), three halves each: worked out once a pixel, and not again by each of the nine it is about.
groupshared uint3 s_eye[kTileSide * kTileSide];
void eye_make(uint flat) {
    [loop] for (uint e = flat; e < uint(kTileSide * kTileSide); e += uint(kTileGroup * kTileGroup)) {
        const uint2 light = s_light[e];
        const float3 d = rt_perceive(denoise_light(light.x)), s = rt_perceive(denoise_light(light.y));
        s_eye[e] = uint3(rt_halves(d.x, d.y), rt_halves(d.z, s.x), rt_halves(s.y, s.z));
    }
}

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
// `v`: the light, perceived.
void sums_add(inout Sums s, float3 light, float3 v, float x, float y) {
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

// A place in the frame before and the pixel's surface there: what of the four pixels about it showed that surface (rt_footprint's bits), at which distance and facing.
struct Place {
    float2 at;       // pixels
    uint taken;
    float away;
    float3 normal;
};
bool shows_surface(int2 at, int2 size, float4 guide, Place p) {
    bool shows = false;
    if (all(at >= 0) && all(at < size)) {
        const float4 before = g_guide_before.Load(int3(at, 0));
        shows = before.a != 0.0f && before.g == guide.g && before.b == guide.b && abs(before.r - p.away) < 0.02f * p.away + 1.0f && dot(rt_unpack_normal(before.a), p.normal) >= kRtTurnMost;
    }
    return shows;
}
// The eight round the inner four, the corners left out: their shares are next to nothing.
static const int2 kOuter[8] = {int2(0, -1), int2(1, -1), int2(-1, 0), int2(2, 0), int2(-1, 1), int2(2, 1), int2(0, 2), int2(1, 2)};

// What the frame before remembers of a signal (0 the diffuse, 1 the specular) about a place. No frames: nothing. `plain`: the slow average read between the
// pixels as the fast one is, to be held against it.
RtMemory memory_at(uint signal, Place p, int2 size, float4 guide, out float3 plain) {
    RtMemory m = (RtMemory)0;
    const float2 centre = p.at - 0.5f, corner = floor(centre), part = centre - corner;
    float3 inner[4], least = float3(1.0e9f, 1.0e9f, 1.0e9f), most = float3(0.0f, 0.0f, 0.0f);
    float weight = 0.0f;
    uint there = 0u;
    [unroll] for (int tap = 0; tap < 4; ++tap) {
        const int2 offset = int2(tap & 1, tap >> 1);
        const int3 from = int3(int2(corner) + offset, 0);
        inner[tap] = float3(0.0f, 0.0f, 0.0f);
        if ((p.taken >> uint(tap) & 1u) != 0u) {
            const uint ages = g_ages_before.Load(from);
            const float frames = age_frames(ages, signal);
            [branch] if (frames >= 0.5f) {
                uint fast = kNoLight;
                [branch] if (signal == 0u) {
                    fast = g_diffuse_fast_before.Load(from);
                } else {
                    fast = g_specular_fast_before.Load(from);
                }
                inner[tap] = denoise_light(g_slow_before.Load(from)[signal]);
                const float w = (offset.x != 0 ? part.x : 1.0f - part.x) * (offset.y != 0 ? part.y : 1.0f - part.y);
                m.slow += inner[tap] * w;
                m.fast += denoise_light(fast) * w;
                m.frames += frames * w;
                m.spread += age_spread(ages, signal) * w;
                least = min(least, inner[tap]);
                most = max(most, inner[tap]);
                weight += w;
                there |= 1u << uint(tap);
            }
        }
    }
    const float whole = max(weight, 0.01f);
    m.slow /= whole;
    m.fast /= whole;
    m.frames = weight >= 0.01f ? m.frames / whole * saturate(2.0f * whole) : 0.0f;  // a sliver of its surface is little to go by
    m.spread /= whole;
    plain = m.slow;
    [branch] if (there == 15u && any(part > 0.02f) && any(part < 0.98f)) {
        const float4 across = rt_cubic(part.x), down = rt_cubic(part.y);
        float3 sum = float3(0.0f, 0.0f, 0.0f);
        float shares = 0.0f;
        [unroll] for (int k = 0; k < 4; ++k) {
            const float w = across[(k & 1) + 1] * down[(k >> 1) + 1];
            sum += inner[k] * w;
            shares += w;
        }
        [unroll] for (int o = 0; o < 8; ++o) {
            const int2 offset = kOuter[o], own = clamp(offset, 0, 1), at = int2(corner) + offset;
            const uint kept = shows_surface(at, size, guide, p) ? g_slow_before.Load(int3(at, 0))[signal] : kNoLight;
            const float w = across[offset.x + 1] * down[offset.y + 1];
            sum += (kept == kNoLight ? inner[own.y * 2 + own.x] : denoise_light(kept)) * w;
            shares += w;
        }
        m.slow = clamp(sum / shares, least, most);
    }
    return m;
}

// A young memory begins from what the frame before showed at its place (rt_shown_for).
void memory_shown(Texture2D<uint> shown, Place p, inout RtMemory m) {
    [branch] if (m.frames >= 0.5f && m.frames < kRtShownFrames) {
        const float2 centre = p.at - 0.5f, corner = floor(centre), part = centre - corner;
        float3 sum = float3(0.0f, 0.0f, 0.0f);
        float weight = 0.0f;
        [unroll] for (int tap = 0; tap < 4; ++tap) {
            const int2 offset = int2(tap & 1, tap >> 1);
            const float w = (p.taken >> uint(tap) & 1u) != 0u ? (offset.x != 0 ? part.x : 1.0f - part.x) * (offset.y != 0 ? part.y : 1.0f - part.y) : 0.0f;
            if (w > 0.0f) {
                sum += denoise_light(shown.Load(int3(int2(corner) + offset, 0))) * w;
                weight += w;
            }
        }
        sum /= max(weight, 0.01f);
        m.stands = weight > 0.01f ? rt_shown_for(m, sum) : 0.0f;
        m.slow = lerp(m.slow, sum, m.stands);
        m.stands *= kRtShownFrames;
    }
}

// Where a pixel's surface and its image stood, and what is remembered of each there.
struct Before {
    Place stood, seen;     // seen: where the specular's memory was found, its image's place or, where that shows another surface, the surface's own
    uint image;            // the image's own bits, for the last pass
    RtMemory diffuse, specular;  // `fast` the pixel's own
    float3 plain_d, plain_s;     // the slow averages as the fast ones are read
};
Before before_of(int2 pixel, float4 guide, int2 size) {
    Before b = (Before)0;
    const float4 motion = g_motion.Load(int3(pixel, 0));
    [branch] if (motion.z > 0.0f) {
        b.stood.at = rt_on_pixels(float2(pixel) + 0.5f + motion.xy);
        b.stood.away = motion.z;
        b.stood.taken = rt_footprint(g_guide_before, int2(floor(b.stood.at - 0.5f)), size, guide, motion.z, rt_normal_before(rt_unpack_normal(guide.a)), rt_surface_moves(pixel, guide.r, motion),
                                     kRtSameFacing, b.stood.normal, rt_wanted(b.stood.at));
        b.diffuse = memory_at(0u, b.stood, size, guide, b.plain_d);
        // The image's place: the surface's own where it does not slide over it (most of the picture), else a point of the surface's plane there.
        Place image = b.stood;
        image.at = rt_on_pixels(float2(pixel) + 0.5f + g_move.Load(int3(pixel, 0)));
        [branch] if (any(image.at != b.stood.at) || b.stood.taken == 0u) {
            const float3 on = rt_eye_ray(g_ray_before, b.stood.at) * motion.z;
            const float along = dot(rt_eye_ray(g_ray_before, image.at), b.stood.normal);
            image.away = along < -1e-4f ? dot(on, b.stood.normal) / along : -1.0f;
            image.taken = 0u;
            [branch] if (image.away > 0.0f) {
                float3 faced;
                image.taken = rt_footprint(g_guide_before, int2(floor(image.at - 0.5f)), size, guide, image.away, b.stood.normal, true, 0.9f, faced, rt_wanted(image.at));
            }
        }
        [branch] if (image.taken != 0u) {
            b.specular = memory_at(1u, image, size, guide, b.plain_s);
        }
        b.image = image.taken;
        b.seen = image;
        if (b.specular.frames < 0.5f) {
            b.seen = b.stood;
            b.specular = memory_at(1u, b.stood, size, guide, b.plain_s);
            b.specular.frames = min(b.specular.frames, kRtFreshFrames);
        }
        b.diffuse.frames = rt_revalidated(b.diffuse.frames);
        b.specular.frames = rt_revalidated(b.specular.frames);
    }
    return b;
}
// The fast averages (xy) and the slow ones (zw) where a pixel round the group stood, by the nearest pixel there: a ninth of a mean asks no more.
uint4 averages_round(int2 pixel, int2 size) {
    uint4 kept = uint4(kNoLight, kNoLight, kNoLight, kNoLight);
    [branch] if (all(pixel >= 0) && all(pixel < size)) {
        const float4 guide = g_guide.Load(int3(pixel, 0)), motion = g_motion.Load(int3(pixel, 0));
        [branch] if (guide.a != 0.0f && motion.z > 0.0f) {
            const int2 stood = int2(floor(float2(pixel) + 0.5f + motion.xy)), seen = int2(floor(float2(pixel) + 0.5f + g_move.Load(int3(pixel, 0))));
            const bool one = all(seen == stood);  // its image does not slide over it: one place for both
            uint2 slow = uint2(kNoLight, kNoLight);
            bool there = false;
            [branch] if (all(stood >= 0) && all(stood < size)) {
                there = denoise_same_item(guide, g_guide_before.Load(int3(stood, 0)));
                [branch] if (there) {
                    slow = g_slow_before.Load(int3(stood, 0));
                    kept.xz = uint2(g_diffuse_fast_before.Load(int3(stood, 0)), slow.x);
                }
            }
            [branch] if (one ? there : all(seen >= 0) && all(seen < size) && denoise_same_item(guide, g_guide_before.Load(int3(seen, 0)))) {
                [branch] if (!one) {
                    slow = g_slow_before.Load(int3(seen, 0));
                }
                kept.yw = uint2(g_specular_fast_before.Load(int3(seen, 0)), slow.y);
            }
        }
    }
    return kept;
}

// The two averages of the pixels about one that lie on its plane, summed over the same pixels: what rt_sure holds against each other.
struct Averages {
    float3 fast, slow;
    float count;
};
void averages_add(inout Averages a, uint fast, uint slow) {
    if (fast != kNoLight && slow != kNoLight) {
        a.fast += denoise_light(fast);
        a.slow += denoise_light(slow);
        a.count += 1.0f;
    }
}

// A signal's memory after this frame. `sum` the 3 x 3's samples, `near` the mean of their fast averages (a their number), `both` the two averages on the pixel's
// plane, `own` the pixel's own sample; `smooth` how much of a lone ray its neighbours share; `most` the frames it may hold, `held` how many frames a sample
// stands for (kRtHeldDiffuse, kRtHeldSpecular). `was` its memory (`fast` its own), `changed` how sure its light is another's.
struct Kept {
    RtMemory memory;
    float3 fast;   // its own fast average
    float stray, changed;
};
Kept remembered(RtMemory was, Sums sum, float4 near, Averages both, uint own, float smooth_, float most, float held, float rate) {
    Kept k = (Kept)0;
    k.memory = was;
    k.fast = was.fast;
    About about = sums_about(sum);
    if (about.count > 0.0f) {
        const float3 fast = was.fast;
        if (was.frames >= 0.5f) {
            was.fast = near.rgb / max(near.a, 1.0f);  // (its own is among them)
            about.grain = rt_grain_alone(about.grain, about.middle - rt_perceive(was.fast), about.count);
            const float votes = max(both.count, 1.0f);
            most = rt_frames_sure(most, rt_sure(both.fast / votes, both.slow / votes, both.count, max(was.spread, about.grain.x / 3.0f), was.frames, held, rate), rate);
        }
        const float3 now = own != kNoLight ? lerp(denoise_light(own), about.mean, about.lone * smooth_) : about.mean;
        k.memory = rt_remember(was, now, about.mean, about.middle, about.grain, most, rate, k.changed);
        k.fast = lerp(fast, now, k.memory.taken);
        // Over space and over time at once, never the one for the other.
        k.stray = rt_stray(about.grain, k.memory.spread);
    }
    return k;
}
float light_went(Kept k, RtMemory was) {
    return was.frames >= 1.0f ? rt_light_went(k.memory.slow, was.slow, k.changed) : 0.0f;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_slow.GetDimensions(width, height);
    const int2 size = int2(width, height), pixel = int2(id.xy);
    const int middle = tile_at(local.xy);
    const bool kept = (g_pass.w & 1u) != 0u && g_kept.z != 0u;
    tile_read(group.xy, flat, size, g_guide, g_signals);
    eye_make(flat);
    const bool inside = all(pixel < size);
    const float4 guide = inside ? g_guide.Load(int3(pixel, 0)) : float4(0.0f, 0.0f, 0.0f, 0.0f);
    Before was = (Before)0;
    [branch] if (kept && guide.a != 0.0f) {
        was = before_of(pixel, guide, size);
    }
    s_fast[middle] = uint2(was.diffuse.frames >= 0.5f ? denoise_packed(was.diffuse.fast) : kNoLight, was.specular.frames >= 0.5f ? denoise_packed(was.specular.fast) : kNoLight);
    s_slow[middle] = uint2(was.diffuse.frames >= 0.5f ? denoise_packed(was.plain_d) : kNoLight, was.specular.frames >= 0.5f ? denoise_packed(was.plain_s) : kNoLight);
    if (int(flat) < kRing) {
        const int side = int(flat) / (kTileSide - 1), along = int(flat) % (kTileSide - 1), last = kTileSide - 1;
        const int2 at = side == 0 ? int2(along, 0) : side == 1 ? int2(last, along) : side == 2 ? int2(last - along, last) : int2(0, last - along);
        uint4 averages = uint4(kNoLight, kNoLight, kNoLight, kNoLight);
        [branch] if (kept) {
            averages = averages_round(int2(group.xy) * kTileGroup - 1 + at, size);
        }
        s_fast[at.y * kTileSide + at.x] = averages.xy;
        s_slow[at.y * kTileSide + at.x] = averages.zw;
    }
    GroupMemoryBarrierWithGroupSync();
    [branch] if (guide.a != 0.0f) {
        const float3 normal = rt_unpack_normal(guide.a), place = denoise_place(pixel, guide.r);
        const uint traits = g_traits.Load(int3(pixel, 0));
        Sums sum_d = (Sums)0, sum_s = (Sums)0;
        float4 near_d = float4(0.0f, 0.0f, 0.0f, 0.0f), near_s = near_d;
        Averages both_d = (Averages)0, both_s = (Averages)0;
        [unroll] for (int y = -1; y <= 1; ++y) {
            [unroll] for (int x = -1; x <= 1; ++x) {
                const int at = middle + y * kTileSide + x;
                if (at == middle || tile_same(middle, normal, at)) {
                    const uint2 light = s_light[at], fast = s_fast[at];
                    const uint3 eye = s_eye[at];
                    if (light.x != kNoLight) {
                        sums_add(sum_d, rt_light_of(light.x), f16tof32(uint3(eye.x, eye.x >> 16u, eye.y)), float(x), float(y));
                    }
                    if (light.y != kNoLight) {
                        sums_add(sum_s, rt_light_of(light.y), f16tof32(uint3(eye.y >> 16u, eye.z, eye.z >> 16u)), float(x), float(y));
                    }
                    near_d += fast.x != kNoLight ? float4(denoise_light(fast.x), 1.0f) : float4(0.0f, 0.0f, 0.0f, 0.0f);
                    near_s += fast.y != kNoLight ? float4(denoise_light(fast.y), 1.0f) : float4(0.0f, 0.0f, 0.0f, 0.0f);
                    if (at == middle || tile_on_plane(at, pixel, int2(x, y), place, normal)) {
                        averages_add(both_d, fast.x, s_slow[at].x);
                        averages_add(both_s, fast.y, s_slow[at].y);
                    }
                }
            }
        }
        const uint2 own = s_light[middle];
        const float rate = rt_history_scale(), most = rt_lasts(kRtSlowFrames, rate);
        memory_shown(g_diffuse_shown_before, was.stood, was.diffuse);
        memory_shown(g_specular_shown_before, was.seen, was.specular);
        const Kept d = remembered(was.diffuse, sum_d, near_d, both_d, own.x, 1.0f, rt_frames_changing(most, traits_changes(traits) ? 1.0f : 0.0f, rate), kRtHeldDiffuse, rate);
        const Kept s = remembered(was.specular, sum_s, near_s, both_s, own.y, smoothstep(0.03f, 0.2f, traits_rough(traits)), max(traits_most(traits) * most, 1.0f), kRtHeldSpecular, rate);
        const float3 tosses = denoise_tosses(id.xy, g_more.y), others = frac(tosses + 0.5f);
        const bool have_d = d.memory.frames >= 0.5f, have_s = s.memory.frames >= 0.5f;
        g_slow[id.xy] = uint2(have_d ? denoise_tossed(d.memory.slow, tosses) : kNoLight, have_s ? denoise_tossed(s.memory.slow, others) : kNoLight);
        g_diffuse_fast[id.xy] = have_d ? denoise_tossed(d.fast, tosses) : kNoLight;
        g_specular_fast[id.xy] = have_s ? denoise_tossed(s.fast, others) : kNoLight;
        g_ages[id.xy] = denoise_age(d.memory.frames, d.memory.spread, tosses.x) | (denoise_age(s.memory.frames, s.memory.spread, others.x) << 16u);
        g_told[id.xy] = denoise_told(rt_noise_left(d.stray, d.memory.frames, kRtHeldDiffuse, rate), rt_noise_left(s.stray, s.memory.frames, kRtHeldSpecular, rate), d.memory.frames,
                                     s.memory.frames, was.stood.taken, was.image, max(light_went(d, was.diffuse), light_went(s, was.specular)));
    } else if (inside) {
        g_slow[id.xy] = uint2(kNoLight, kNoLight);
        g_diffuse_fast[id.xy] = kNoLight;
        g_specular_fast[id.xy] = kNoLight;
        g_ages[id.xy] = 0u;
        g_told[id.xy] = 0u;
    }
}
