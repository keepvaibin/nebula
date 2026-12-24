// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The unified denoiser's third pass: each signal over space, by a disc of eight taps laid in the surface's plane and turned every
// frame (denoise_turn_wide). Its radius is what the light allows: the diffuse's by how far off its source stands, 4 pixels at a contact and 40 for a
// far bounce (rt_diffuse_radius); the specular's by its lobe's footprint on the image it shows, under two pixels on a mirror and up to 28
// on a brushed metal (rt_specular_radius); each drawn in as its noise is averaged away. A tap counts by its plane, its facing (round a ring or
// a glove, never past a corner) and its light, luma and both chromas perceived, against the noise left there: a shadow in the dark is kept as a
// bright one is. Every pixel is filtered, whatever its roughness.
// A pixel new on the picture (uncovered, or its light just changed) has a frame or two of rays behind it and would show their grain. Until it has four its
// disc is wider, up to sixteen pixels, and has sixteen taps, which count by the frames behind them, and it itself for less. By its light a tap is then
// asked against what one frame strays by there (rt_noise_root): where a ray in forty brings the light its first frame is black, and its neighbours' is no other.
// NEBULA_RT_BLUR_LAST: the short denoiser's (rt_denoise_blur_last.hlsl), which writes what the composite takes as the last pass does. No pass after it steadies
// the disc's turns, so there it stands still.
#include "rt_denoise_common.hlsli"

Texture2D<uint2> g_slow : register(t9);     // the two averages (rt_denoise_packed.hlsli)
Texture2D<float4> g_guide : register(t10);
Texture2D<float4> g_normals : register(t11);
Texture2D<uint> g_told : register(t12);     // denoise_told: the noise left in the two, the frames behind them
Texture2D<uint> g_traits : register(t13);   // denoise_traits: the lobe's roughness, how wide the diffuse's disc goes, how far off the specular's image is
#ifdef NEBULA_RT_BLUR_LAST
Texture2D<uint> g_diffuse_fast : register(t14);
Texture2D<uint> g_ages : register(t15);
RT_FORMAT(r32ui) RWTexture2D<uint> g_diffuse_out : register(u0);
RT_FORMAT(r32ui) RWTexture2D<uint> g_specular_out : register(u1);
RT_FORMAT(r32ui) RWTexture2D<uint> g_seen : register(u2);  // denoise_seen_light
#else
RT_FORMAT(rg32ui) RWTexture2D<uint2> g_signals_out : register(u0);
#endif

static const uint kTaps = 8u, kTapsYoung = 16u;
static const float kAnyLight = 1.0e3f;  // the noise of a pixel with nothing behind it: whatever light its surface has is its own
// How far a young pixel's disc goes at the least, pixels: sixteen with nothing behind it, eight when it is nearly done.
float young_reach(float frames) {
    return 2.0f * lerp(8.0f, 4.0f, saturate(frames / kRtYoungFrames));
}

// A pixel of a surface: both signals over one turned disc.
void blur_pixel(uint2 id, int2 size) {
    const int2 pixel = int2(id);
    const int3 here = int3(pixel, 0);
    const float4 guide = g_guide.Load(here);
    const uint2 kept = g_slow.Load(here);
    const uint told = g_told.Load(here), traits = g_traits.Load(here);
    const float3 diffuse = denoise_light(kept.x), specular = denoise_light(kept.y);
    const float3 normal = rt_unpack_normal(guide.a), place = denoise_place(pixel, guide.r);
    const float pixel_wide = abs(g_ray.x) * guide.r, rough = traits_rough(traits);
    const float frames_d = told_frames(told, 0u), frames_s = told_frames(told, 1u), rate = rt_history_scale();
    const bool young_d = frames_d < kRtYoungFrames, young_s = frames_s < kRtYoungFrames;
    const float3 own_d = rt_perceive(diffuse), own_s = rt_perceive(specular);
    const float left_d = frames_d < 0.5f ? kAnyLight : told_left(told, 0u), left_s = frames_s < 0.5f ? kAnyLight : told_left(told, 1u);
    // Whole from noise of a twenty-fifth of the light on.
    float radius_d = rt_diffuse_radius(traits_wide(traits), 0.25f + 25.0f * left_d / (own_d.x + 0.002f));
    float radius_s = rt_specular_radius(rough, guide.r, traits_hit(traits), abs(g_ray.x), 25.0f * left_s / (own_s.x + 0.002f));
    radius_d = young_d ? max(radius_d, young_reach(frames_d)) : radius_d;
    radius_s = young_s ? max(radius_s, young_reach(frames_s) * smoothstep(0.0f, 0.25f, rough)) : radius_s;
    float3 side, up;
    denoise_sides(rt_unoct(g_normals.Load(here).rg), side, up);
    const float curve = denoise_lay(g_guide, pixel, guide, size, normal, pixel_wide, side, up);
    const float across_d = rt_across_bend(radius_d * pixel_wide, curve, 0.4f, pixel_wide);
    const float across_s = rt_across_bend(radius_s * pixel_wide, curve, 0.02f + 0.75f * rough * rough, pixel_wide);
#ifdef NEBULA_RT_BLUR_LAST
    const float turn = denoise_turn_wide(2u);
#else
    const float turn = denoise_turn_wide(g_more.y + 2u);
#endif
    float weight_d = young_d ? (0.25f + frames_d) / kRtYoungFrames : 1.0f, weight_s = young_s ? (0.25f + frames_s) / kRtYoungFrames : 1.0f;
    float3 sum_d = diffuse * weight_d, sum_s = specular * weight_s;
    const uint taps = young_d || young_s ? kTapsYoung : kTaps;
    [loop] for (uint k = 0u; k < taps; ++k) {
        [unroll] for (uint signal = 0u; signal < 2u; ++signal) {
            const bool young = signal == 0u ? young_d : young_s;
            const uint count = young ? kTapsYoung : kTaps;
            const float radius = signal == 0u ? radius_d : radius_s;
            if (radius < 0.5f || k >= count) {
                continue;
            }
            const float2 disc = denoise_tap(k, count, turn);
            const float fall = 1.0f - 0.6f * float(k) / float(count);  // the outer taps for less
            const float3 aim = place + side * (disc.x * radius * pixel_wide) + up * (disc.y * (signal == 0u ? across_d : across_s));
            const int2 at = int2(floor(denoise_seen(aim)));
            if (any(at < 0) || any(at >= size) || all(at == pixel)) {
                continue;
            }
            const float4 there = g_guide.Load(int3(at, 0));
            if (!denoise_same_item(guide, there)) {
                continue;
            }
            const float facing = dot(rt_unpack_normal(there.a), normal);
            // The plane's room grows with the reach, or a curve's own bend would end it.
            const float room = 0.002f * guide.r + 0.5f + 0.35f * radius * pixel_wide;
            float w = fall * denoise_plane(denoise_place(at, there.r), place, normal, room);
            w *= signal == 0u ? rt_diffuse_facing(facing) : rt_specular_facing(facing, rough);
            if (signal == 1u && w > 0.0f) {
                w *= rt_lobes_alike(rough, traits_rough(g_traits.Load(int3(at, 0))));
            }
            if (w > 0.0f) {
                const float3 light = denoise_light(g_slow.Load(int3(at, 0))[signal]);
                const uint theirs = g_told.Load(int3(at, 0));
                const float behind = told_frames(theirs, signal), strays = told_left(theirs, signal) * (young ? rt_noise_root(behind, signal == 0u ? kRtHeldDiffuse : kRtHeldSpecular, rate) : 1.0f);
                const float3 own = signal == 0u ? own_d : own_s;
                w *= rt_light_weight(rt_apart(rt_perceive(light), own), max(signal == 0u ? left_d : left_s, strays), own.x) * min(behind / kRtYoungFrames, 1.0f);
                sum_d += light * (signal == 0u ? w : 0.0f);
                sum_s += light * (signal == 0u ? 0.0f : w);
                weight_d += signal == 0u ? w : 0.0f;
                weight_s += signal == 0u ? 0.0f : w;
            }
        }
    }
#ifdef NEBULA_RT_BLUR_LAST
    const float3 shown = sum_d / weight_d, tosses = denoise_tosses(id, g_more.y);
    g_diffuse_out[id] = denoise_tossed(shown, tosses);
    g_specular_out[id] = denoise_tossed(sum_s / weight_s, frac(tosses + 0.5f));
    g_seen[id] = denoise_seen_light(shown, g_diffuse_fast.Load(here), g_ages.Load(here), tosses);
#else
    g_signals_out[id] = uint2(denoise_packed(sum_d / weight_d), denoise_packed(sum_s / weight_s));
#endif
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
#ifdef NEBULA_RT_BLUR_LAST
    g_diffuse_out.GetDimensions(width, height);
#else
    g_signals_out.GetDimensions(width, height);
#endif
    if (id.x < width && id.y < height) {
        if (g_guide.Load(int3(id.xy, 0)).a != 0.0f) {
            blur_pixel(id.xy, int2(width, height));
        } else {
#ifdef NEBULA_RT_BLUR_LAST
            g_diffuse_out[id.xy] = kNoLight;
            g_specular_out[id.xy] = kNoLight;
            g_seen[id.xy] = kNoLight;
#else
            g_signals_out[id.xy] = uint2(kNoLight, kNoLight);
#endif
        }
    }
}
