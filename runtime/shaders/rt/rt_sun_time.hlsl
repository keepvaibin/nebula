// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The sun filter's second pass: V averaged with what the same surface point had in the frames before,
// found by where it was (S.motion) and taken only where the pixel there was the same object at the same depth. At
// most 16 frames: a shadow must follow its moving caster (the lights keep 32). The history is held inside what this
// frame's rays saw around the pixel (their mean, give or take 1.25 of their spread, over five by five pixels of the
// same object; the spread never under what 25 rays leave open, rt_toss_error). The pixel's own ray does not widen that: one
// toss let any history through in the half of the frames that agreed with it, a caster's trail in specks.
// A caster that moves: the same 25 places' history against their rays now (rt_toss_moved). As the two part by more than
// the rays' own error, the history goes half way to the rays' mean and its age falls to four frames, so the blur after widens
// for it. One ray that misses is a penumbra's, and changes nothing.
// The occluder's distance is the nearest of the taps that have one (each ray reports its nearest caster: rt_sun.hlsl), so a
// contact stays sharp where a far caster's penumbra meets it, averaged over time: the blur after takes the penumbra's width
// from it. It is followed faster as the history parts, and fades where no ray about the pixel meets a caster any more.
// Between its pixels the history is read by a cubic (rt_cubic) where all four about the place are the surface's own, inside
// those four's range, so a thin shadow keeps its edges while the eye moves. Outside the penumbra tiles (rt_sun_tiles) V is
// copied through.
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_same_surface.hlsli"
#include "rt_tile.hlsli"
#include "rt_history.hlsli"

Texture2D<float4> g_raw : register(t9);             // rgb V, a the occluder's distance (kNoOccluder: none)
Texture2D<float4> g_history : register(t10);        // the frame before's averages: rgb V, a frames / 16
Texture2D<float4> g_guide : register(t11);
Texture2D<float4> g_guide_before : register(t12);
Texture2D<float4> g_motion : register(t13);         // xy the move in pixels, z the distance before (0: not known)
Texture2D<float> g_tiles : register(t14);
Texture2D<float> g_distance_before : register(t15); // the frame before's averaged distance (0: none)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);
RT_FORMAT(r16f) RWTexture2D<float> g_distance : register(u1);


// Whether a tile (a group's 16 x 16 pixels are one) or one beside it has a penumbra.
bool in_penumbra(int2 tile) {
    uint across, down;
    g_tiles.GetDimensions(across, down);
    float most = 0.0f;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const int2 at = clamp(tile + int2(x, y), int2(0, 0), int2(across, down) - 1);
            most = max(most, g_tiles.Load(int3(at, 0)));
        }
    }
    return most > 0.75f;
}

// The rays' spread about a new pixel from which its surface's mean crosses a shadow's edge.
static const float kEdgeSpread = 0.25f;
// The most frames a history holds: 16 at 60 frames a second, as many seconds at any rate.
float most_frames() {
    return 16.0f * rt_history_scale();
}

// How far the point of pixel `p` moved by itself since the frame before, in pixels: where it was, less where the eye's move alone puts it.
float moved_itself(int2 p, float away, float2 motion) {
    const float4 at = float4(rt_eye_ray(g_ray, float2(p) + 0.5f) * away, 1.0f);
    const float3 then = float3(dot(g_before[0], at), dot(g_before[1], at), dot(g_before[2], at));
    const float2 seen = (then.xy / max(-then.z, 1e-3f) - g_ray_before.yw) / g_ray_before.xz;
    return length(float2(p) + motion + 0.5f - seen);
}

// The five by five about each pixel, read from the group's tile: its 16 x 16 pixels and two around (20 x 20, each at the
// picture's edge clamped as the taps are), packed (rt_tile.hlsli: 16 bytes a pixel). Only a group in a penumbra reads it, and whether it
// is in one is asked once for the group: a group is a tile of rt_sun_tiles.hlsl's.
static const int kGroupSide = 16, kGroupThreads = kGroupSide * kGroupSide;  // (the walk's dispatch: RtGrid::Tiles)
static const int kTile = kGroupSide + 4;
groupshared uint s_slot[kTile * kTile];    // the object's slot (the guide's g, b)
groupshared uint s_facing[kTile * kTile];  // its packed normal, 0 where no surface; the history there at the place each point was (its mean of three; -1: none)
groupshared uint2 s_raw[kTile * kTile];    // g_raw there
groupshared uint s_penumbra;

// The history's V at a pixel's own place in the frame before (the nearest pixel, the filter's own test), -1 where it has none.
float was_at(int2 at, float4 near, int2 size) {
    const float4 motion = g_motion.Load(int3(at, 0));
    const int2 from = int2(floor(float2(at) + motion.xy + 0.5f));
    if (motion.z <= 0.0f || any(from < 0) || any(from >= size) || !rt_same_surface_before(near, g_guide_before.Load(int3(from, 0)), motion.z)) {
        return -1.0f;
    }
    const float4 was = g_history.Load(int3(from, 0));
    return was.a > 0.0f ? dot(was.rgb, (1.0f / 3.0f).xxx) : -1.0f;
}

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_out.GetDimensions(width, height);
    if (flat == 0u) {
        s_penumbra = (g_more.z & 2048u) == 0u && in_penumbra(int2(group.xy)) ? 1u : 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    const bool penumbra = s_penumbra != 0u;
    if (penumbra) {
        const int2 origin = int2(group.xy) * kGroupSide - 2;
        for (int e = int(flat); e < kTile * kTile; e += kGroupThreads) {
            const int2 at = clamp(origin + int2(e % kTile, e / kTile), int2(0, 0), int2(width, height) - 1);
            const float4 near = g_guide.Load(int3(at, 0));
            const float4 asked = g_raw.Load(int3(at, 0));
            s_slot[e] = rt_halves(near.g, near.b);
            s_raw[e] = rt_halves4(asked);
            // (A face turned from the sun, kSunUnasked, is no sample: as where no surface is.)
            s_facing[e] = rt_halves(near.a != 0.0f && asked.a >= 0.0f ? near.a : 0.0f, near.a != 0.0f && rt_history() ? was_at(at, near, int2(width, height)) : -1.0f);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const float4 guide = g_guide.Load(int3(pixel, 0));
    const float4 raw = g_raw.Load(int3(pixel, 0));
    const float own_distance = raw.a >= 0.0f && raw.a < kNoOccluder ? raw.a : 0.0f;
    // Raw signals: copied through. A face turned from the sun keeps an age of 0: no history for the frame after, no tap for the blur.
    if (guide.a == 0.0f || raw.a < 0.0f || !penumbra) {
        g_out[id.xy] = rt_finite(float4(raw.rgb, raw.a < 0.0f ? 0.0f : 1.0f));
        g_distance[id.xy] = rt_finite(own_distance);
        return;
    }
    // This frame's rays around the pixel, on the same object.
    float3 first = float3(0.0f, 0.0f, 0.0f), square = float3(0.0f, 0.0f, 0.0f);
    float taps = 0.0f, nearest = kNoOccluder, hits = 0.0f;
    float was_sum = 0.0f, now_sum = 0.0f, both = 0.0f, tosses = 0.0f;  // over the taps that have a history
    float lit_about = 0.0f, rays_about = 0.0f;  // over the object's taps whichever way they face: a leg's narrow faces have few that face theirs
    const float3 normal = rt_unpack_normal(guide.a);
    const uint slot = rt_halves(guide.g, guide.b), facing = f32tof16(guide.a);
    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            const int e = (int(local.y) + 2 + y) * kTile + int(local.x) + 2 + x;
            const uint face = s_facing[e];
            if (s_slot[e] != slot || (face & 0xFFFFu) == 0u) {
                continue;  // another object, or no sample
            }
            const float4 value = rt_whole4(s_raw[e]);
            const float was_there = f16tof32(face >> 16u);
            lit_about += value.r + value.g + value.b;
            rays_about += rt_part_ultra(kPartSun) && was_there >= 0.0f && rt_toss_twice(was_there) ? 2.0f : 1.0f;
            if (rt_tile_faces(face & 0xFFFFu, facing, normal)) {
                first += value.rgb;
                square += value.rgb * value.rgb;
                taps += 1.0f;
                if (was_there >= 0.0f) {
                    was_sum += was_there;
                    now_sum += dot(value.rgb, (1.0f / 3.0f).xxx);
                    both += 1.0f;
                    tosses += rt_part_ultra(kPartSun) && rt_toss_twice(was_there) ? 2.0f : 1.0f;  // the rays it took (rt_sun.hlsl)
                }
                if (value.a < kNoOccluder) {
                    nearest = min(nearest, value.a);
                    hits += 1.0f;
                }
            }
        }
    }
    const float3 mean = first / max(taps, 1.0f);
    const float3 spread = sqrt(max(square / max(taps, 1.0f) - mean * mean, 0.0f));
    const float open_ = rt_toss_error(dot(mean, (1.0f / 3.0f).xxx), max(taps, 1.0f)) * sqrt(max(taps, 1.0f));  // one toss's spread
    const float3 room = 1.25f * max(spread, open_) + 0.02f;
    const float3 low = mean - room, high = mean + room;
    const float moved = both >= 9.0f ? rt_toss_moved(was_sum / both, now_sum / both, tosses) : 0.0f;
    const float distance_now = hits > 0.0f ? nearest : 0.0f;
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float stirred = 0.0f;  // how short its history is kept for its own move
    float run = 1.0e9f;  // the rays that had missed in a row (rt_history.hlsli rt_dark_run): the least of the places it comes from
    float frames = 0.0f, weight = 0.0f, distance_was = 0.0f, distance_weight = 0.0f;
    if (rt_history()) {
        const float4 motion = g_motion.Load(int3(pixel, 0));
        if (motion.z > 0.0f) {
            stirred = rt_moves_itself(moved_itself(pixel, guide.r, motion.xy));
            const float2 at = float2(id.xy) + motion.xy;
            const float2 corner = floor(at);
            const float2 part = at - corner;
            const float4 across = rt_cubic(part.x), down = rt_cubic(part.y);
            float3 cubic = float3(0.0f, 0.0f, 0.0f), least = float3(1.0e9f, 1.0e9f, 1.0e9f), most = -least;
            uint same = 0u;
            float3 then;
            const uint taken = rt_footprint(g_guide_before, int2(corner), int2(width, height), guide, motion.z, rt_normal_before(normal),
                                            rt_surface_moves(pixel, guide.r, motion), kRtSameFacing, then);
            for (int tap = 0; tap < 4; ++tap) {
                if ((taken >> uint(tap) & 1u) == 0u) {
                    continue;  // not its surface (rt_same_surface.hlsli)
                }
                const int2 offset = int2(tap & 1, tap >> 1);
                const int2 from = int2(corner) + offset;
                const float w = (offset.x != 0 ? part.x : 1.0f - part.x) * (offset.y != 0 ? part.y : 1.0f - part.y);
                const float4 history = g_history.Load(int3(from, 0));
                if (!(history.a > 0.0f)) {
                    continue;  // turned from the sun then
                }
                sum += history.rgb * w;
                cubic += history.rgb * (across[1 + offset.x] * down[1 + offset.y]);
                least = min(least, history.rgb);
                most = max(most, history.rgb);
                ++same;
                frames += rt_age_of(history.a) * w;
                run = w > 0.01f ? min(run, rt_age_run(history.a)) : run;
                weight += w;
                const float was = g_distance_before.Load(int3(from, 0));
                if (was > 0.0f) {
                    distance_was += was * w;
                    distance_weight += w;
                }
            }
            // The eight beside the four (the corners' shares are next to nothing). Whatever they show, the result stays in
            // the four's own range.
            if (same == 4u && any(least != most) && any(part > 0.01f)) {
                for (int side = 0; side < 8; ++side) {
                    const int along = 1 + (side & 1), end = (side & 2) != 0 ? 3 : 0;
                    const int2 k = side < 4 ? int2(along, end) : int2(end, along);
                    cubic += g_history.Load(int3(clamp(int2(corner) + k - 1, int2(0, 0), int2(width, height) - 1), 0)).rgb * (across[k.x] * down[k.y]);
                }
                const float ends_x = across[0] + across[3], ends_y = down[0] + down[3];
                sum = clamp(cubic / (1.0f - ends_x * ends_y), least, most) * weight;
            }
        }
    }
    if (weight < 0.01f) {
        // New on the picture: its surface's mean for most of it, until it has frames of its own. But a ray that met a caster beside
        // lit ones (a hard shadow's side of its edge) says so for itself: three quarters of the mean there were light in full shade, and
        // skin, whose curve lifts a faint light (pbr_scattered_shadow), showed it as a brown rim on a walking leg.
        const bool edge = max(spread.r, max(spread.g, spread.b)) > kEdgeSpread && all(raw.rgb < 0.05f);
        g_out[id.xy] = rt_finite(float4(lerp(mean, raw.rgb, edge ? 1.0f : 0.25f), 1.0f / most_frames()));
        g_distance[id.xy] = rt_finite(distance_now);
        return;
    }
    // The history's age scaled by how much of the reprojected footprint is the same surface (the matched taps' weight,
    // 1 where all four are): a pixel next to a disocclusion, a sliver of its footprint matched, takes an age in
    // proportion (twice the matched share) rather than the sliver's whole age, which held the ghost a moving edge
    // trails. Half the footprint or more keeps the whole age.
    const float count = min(rt_revalidated(frames / weight * most_frames()) * saturate(weight * 2.0f) + 1.0f,
                            rt_moved_frames(most_frames(), max(moved, stirred), rt_history_scale()));
    const float share = max(1.0f / count, 1.0f / most_frames());
    const float3 held = clamp(sum / weight, low, high);
    const float told = taps >= 9.0f ? rt_toss_told(max(spread.r, max(spread.g, spread.b)), count, rt_history_scale()) : 0.0f;
    run = rt_dark_run(run < 1.0e8f ? run : 0.0f, rays_about, lit_about <= 0.0f);
    const float3 now = rt_dark_gone(run) ? float3(0.0f, 0.0f, 0.0f) : lerp(lerp(held, mean, max(0.5f * moved, told)), raw.rgb, share);
    g_out[id.xy] = rt_finite(float4(now, rt_age_with(count / most_frames(), run)));
    const float before = distance_weight > 0.01f ? distance_was / distance_weight : 0.0f;
    // No caster met by any of the rays about it: gone, as fast as the shadow's own history goes, else slowly (the thin edge of
    // a wide penumbra has frames like that).
    const float gone = hits > 0.0f || taps < 9.0f ? 0.0f : max(moved, 0.1f / rt_history_scale());
    g_distance[id.xy] = rt_finite(before > 0.0f && distance_now > 0.0f ? lerp(before, distance_now, max(max(share, 0.2f), moved))
                                                                       : max(before * (1.0f - gone), distance_now));
}
