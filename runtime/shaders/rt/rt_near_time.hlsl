// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The near field's filter over time: V_near averaged with what the same surface point had in the frames
// before, found by where it was (S.motion) and taken only where the pixel there was the same object at the same depth,
// at most 16 frames (a contact follows its caster as a shadow does), the history held near a short average over five by
// five pixels of the same object (rt_history.hlsli), so a caster that moves leaves no trail and the light of a small thing
// few rays meet stays whole. The near light (the light the blocked rays met, rgb) the same way, by the same taps and frames. rt_indirect_up.hlsl averages both over three by
// three pixels. A pixel Medium's and Low's checkerboard left out (rt_near.hlsl: a -1) takes the mean of the traced
// pixels of its surface over those five by five as its own this frame (none: open, and its history as it was).
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_same_surface.hlsli"
#include "rt_tile.hlsli"
#include "rt_history.hlsli"

Texture2D<float4> g_raw : register(t9);            // raw (rt_near.hlsl): rgb the near light, a V_near
Texture2D<float4> g_history : register(t10);       // the frame before's g_out
Texture2D<float4> g_guide : register(t11);
Texture2D<float4> g_guide_before : register(t12);
Texture2D<float4> g_motion : register(t13);        // xy the move in pixels, z the distance before (0: not known)
Texture2D<float4> g_light_before : register(t14);  // the frame before's g_light
// x V_near, y frames / most; z, w the near light's short average (RtShort)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_light : register(u1);  // the near light over time (rgb), a V_near's short average
// Pass constants: g_pass.w 1: the near field ran the frame before (its history images hold it).

float most_frames() {
    return 16.0f * rt_history_scale();
}

float rt_luminance(float3 c) {
    return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}
// V_near's short average: its rays are open or blocked, so its spread follows from its mean.
RtShort short_open(float mean) {
    RtShort s;
    s.mean = saturate(mean);
    s.spread = sqrt(s.mean * (1.0f - s.mean));
    return s;
}

// The five by five about each pixel, read from the group's tile: its 16 x 16 pixels and two around (20 x 20, each at the
// picture's edge clamped as the taps are), packed (rt_tile.hlsli: 16 bytes a pixel). Where every pixel of the tile is open and dark, as
// most of the screen is, the taps say so without being read (s_blocked): their mean is 1 and their light none, whichever of them count.
static const float kYoungFrames = 4.0f;  // at 60 a second
static const float kHueHold = 1.5f;      // the spreads each channel of the near light's history may stand from its mean about the pixel
static const int kGroupSide = 16, kGroupThreads = kGroupSide * kGroupSide;  // (the walk's dispatch: RtGrid::Tiles)
static const int kTile = kGroupSide + 4;
groupshared uint s_slot[kTile * kTile];    // the object's slot (the guide's g, b)
groupshared uint s_facing[kTile * kTile];  // its packed normal (0 where no surface)
groupshared uint2 s_raw[kTile * kTile];    // g_raw there
groupshared uint s_blocked;                // a pixel of the tile met something, or was left out

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_out.GetDimensions(width, height);
    if (flat == 0u) {
        s_blocked = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    {
        const int2 origin = int2(group.xy) * kGroupSide - 2;
        for (int e = int(flat); e < kTile * kTile; e += kGroupThreads) {
            const int2 at = clamp(origin + int2(e % kTile, e / kTile), int2(0, 0), int2(width, height) - 1);
            const float4 near = g_guide.Load(int3(at, 0));
            const float4 met = g_raw.Load(int3(at, 0));
            s_slot[e] = rt_halves(near.g, near.b);
            s_facing[e] = f32tof16(near.a);
            s_raw[e] = rt_halves4(met);
            if (near.a != 0.0f && any(met != float4(0.0f, 0.0f, 0.0f, 1.0f))) {
                s_blocked = 1u;  // any writer: the same value
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const float4 guide = g_guide.Load(int3(pixel, 0));
    const int here = (int(local.y) + 2) * kTile + int(local.x) + 2;
    const float4 raw_both = rt_whole4(s_raw[here]);
    const bool left_out = raw_both.a < 0.0f;  // the checkerboard's (rt_near.hlsl)
    float raw = raw_both.a;
    float3 raw_light = raw_both.rgb;
    if (left_out && guide.a == 0.0f) {
        raw = 1.0f;  // no surface: open, as rt_near.hlsl writes it
    }
    if (guide.a == 0.0f || ((g_more.z & 2048u) != 0u && !left_out)) {  // raw signals: copied through
        g_out[id.xy] = rt_finite(float4(raw, 1.0f / most_frames(), rt_luminance(raw_light), 0.0f));
        g_light[id.xy] = rt_finite(float4(raw_light, raw));
        return;
    }
    float first = 0.0f, square = 0.0f, taps = 0.0f;
    float3 light_first = float3(0.0f, 0.0f, 0.0f), light_square = float3(0.0f, 0.0f, 0.0f);
    float lum_first = 0.0f, lum_square = 0.0f;
    // Every surface's rays about it, for a spike's bound alone where its own surface has too few (a finger or a bevel one to three
    // pixels wide, a tight curve: its ray was let through whole, and a bounce off Mario's red shirt or blue overalls stood on his
    // glove as a speck in the Observatory's dark). No light of theirs is taken into its own.
    float any_first = 0.0f, any_square = 0.0f;
    const float3 normal = rt_unpack_normal(guide.a);
    const uint slot = rt_halves(guide.g, guide.b), facing = f32tof16(guide.a);
    [branch] if (s_blocked == 0u) {
        first = square = taps = 24.0f;
    } else {
        for (int y = -2; y <= 2; ++y) {
            for (int x = -2; x <= 2; ++x) {
                // The tap's clamped place lies in the tile where its unclamped one does: a pixel past the picture's edge
                // clamps to the edge pixel, as the tile's element there did.
                const int e = here + y * kTile + x;
                if ((x == 0 && y == 0) || s_facing[e] == 0u) {
                    continue;
                }
                if (taps < 3.0f) {  // (all a bound needs: past three taps of its own surface it is not read)
                    const float4 any_rays = rt_whole4(s_raw[e]);
                    if (any_rays.a >= 0.0f) {
                        const float any_lum = rt_luminance(any_rays.rgb);
                        any_first += any_lum;
                        any_square += any_lum * any_lum;
                    }
                }
                // rt_same_surface_now: a surface, the same object, facing the same way.
                if (s_slot[e] != slot || !rt_tile_faces(s_facing[e], facing, normal)) {
                    continue;
                }
                const float4 both = rt_whole4(s_raw[e]);
                if (both.a >= 0.0f) {
                    const float value = both.a;
                    first += value;
                    square += value * value;
                    light_first += both.rgb;
                    light_square += both.rgb * both.rgb;
                    const float lum = rt_luminance(both.rgb);
                    lum_first += lum;
                    lum_square += lum * lum;
                    taps += 1.0f;
                }
            }
        }
    }
    const bool lone = left_out && taps == 0.0f;  // no traced pixel of its surface about it: its history alone, unheld
    if (left_out) {
        raw = taps > 0.0f ? first / taps : 1.0f;
        raw_light = light_first / max(taps, 1.0f);
        if ((g_more.z & 2048u) != 0u) {  // raw signals: the fill alone, copied through
            g_out[id.xy] = rt_finite(float4(raw, 1.0f / most_frames(), rt_luminance(raw_light), 0.0f));
            g_light[id.xy] = rt_finite(float4(raw_light, raw));
            return;
        }
    }
    float sum = 0.0f, frames = 0.0f, weight = 0.0f;
    float4 light_sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float2 light_was = float2(0.0f, 0.0f);
    if (rt_history() && g_pass.w != 0u) {
        const float4 motion = g_motion.Load(int3(pixel, 0));
        if (motion.z > 0.0f) {
            const float2 at = float2(id.xy) + motion.xy;
            const float2 corner = floor(at);
            const float2 part = at - corner;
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
                sum += history.x * w;
                frames += history.y * w;
                light_was += history.zw * w;
                light_sum += g_light_before.Load(int3(from, 0)) * w;
                weight += w;
            }
        }
    }
    const bool known = weight >= 0.01f;
    const float behind = known ? rt_revalidated(frames / weight * most_frames()) : 0.0f, short_most = min(behind, kRtShortFrames * rt_history_scale());
    RtShort was;
    was.mean = known ? light_was.x / weight : 0.0f;
    was.spread = known ? light_was.y / weight : 0.0f;
    if (!left_out) {  // the pixel's own ray, first held to what a ray brings there (a filled pixel is its neighbours' mean already)
        if (taps >= 3.0f || known) {
            raw_light *= min(1.0f, rt_outlier(rt_ray_light(lum_first, lum_square, was)) / max(rt_luminance(raw_light), 1e-6f));
        } else {
            raw_light *= min(1.0f, rt_outlier(rt_ray_light(any_first, any_square, was)) / max(rt_luminance(raw_light), 1e-6f));
        }
        const float lum = rt_luminance(raw_light);
        first += raw;
        square += raw * raw;
        light_first += raw_light;
        light_square += raw_light * raw_light;
        lum_first += lum;
        lum_square += lum * lum;
        taps += 1.0f;
    }
    float light_moved, open_moved;  // how sure each is another than it was
    const RtShort light_about = rt_short(lum_first, lum_square, taps, was, short_most, light_moved);
    const RtShort open_about = rt_short(first, square, taps, short_open(known ? light_sum.a / weight : 0.0f), short_most, open_moved);
    // A young pixel's frame is for the most part its surface's mean about it (as the sun's and the highlights': no pass over space
    // comes after), less of it as its frames come, none from kYoungFrames.
    const float young = taps >= 3.0f ? 0.75f * saturate(1.0f - behind * saturate(weight * 2.0f) / (kYoungFrames * rt_history_scale())) : 0.0f;
    raw = lerp(raw, first / max(taps, 1.0f), young);
    raw_light = lerp(raw_light, light_first / max(taps, 1.0f), young);
    if (!known) {
        g_out[id.xy] = rt_finite(float4(raw, 1.0f / most_frames(), light_about.mean, light_about.spread));
        g_light[id.xy] = rt_finite(float4(raw_light, taps > 0.0f ? open_about.mean : raw));
        return;
    }
    // The history's age scaled by how much of the reprojected footprint is the same surface (the matched taps' weight,
    // 1 where all four are): a pixel next to a disocclusion, a sliver of its footprint matched, takes an age in
    // proportion (twice the matched share) rather than the sliver's whole age, which held the ghost a moving edge
    // trails. Half the footprint or more keeps the whole age. A light that changed is young, as far as that is sure.
    const float count = min(behind * saturate(weight * 2.0f) + 1.0f,
                            rt_moved_frames(most_frames(), max(light_moved, open_moved), rt_history_scale()));
    const float share = 1.0f / count;
    const float open_was = sum / weight;
    const float3 light = light_sum.rgb / weight;
    const float open_hold = kRtHoldSpread * short_open(open_about.mean).spread + 0.01f;
    const float open_held = lone ? open_was : clamp(open_was, open_about.mean - open_hold, open_about.mean + open_hold);
    float3 light_held = lone ? light : rt_hold(light, light_first / max(taps, 1.0f), light_about);
    if (!lone && taps >= 3.0f) {
        // Each channel too within kHueHold of its spread about the pixel: the hold above is the luminance's, and a near thing's
        // colour that left (a red Star Bit gone by, a blue one come) stayed on the wall beside it at one brightness for a second.
        const float3 hue_mean = light_first / taps;
        const float3 hue_reach = kHueHold * sqrt(max(light_square / taps - hue_mean * hue_mean, 0.0f)) + 0.01f;
        light_held = clamp(light_held, hue_mean - hue_reach, hue_mean + hue_reach);
    }
    g_out[id.xy] = rt_finite(float4(lerp(open_held, raw, share), count / most_frames(), light_about.mean, light_about.spread));
    g_light[id.xy] = rt_finite(float4(lerp(light_held, raw_light, share), open_about.mean));
}
