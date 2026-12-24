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
#include "rt_denoise_common.hlsli"

Texture2D<float4> g_diffuse : register(t9);    // rgb, a the frames (rt_frames_with)
Texture2D<float4> g_specular : register(t10);
Texture2D<float4> g_guide : register(t11);
Texture2D<float4> g_normals : register(t12);
Texture2D<float4> g_move : register(t13);      // z the lobe's roughness
Texture2D<float4> g_noise : register(t14);     // x, y the noise left in the two, perceived
Texture2D<float4> g_diffuse_hit : register(t15);   // a how far off the diffuse's source is
Texture2D<float4> g_specular_hit : register(t16);  // a how far off the specular's image is
RT_FORMAT(rgba16f) RWTexture2D<float4> g_diffuse_out : register(u0);   // rgb, a the frames
RT_FORMAT(rgba16f) RWTexture2D<float4> g_specular_out : register(u1);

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
    const float4 guide = g_guide.Load(here), diffuse = g_diffuse.Load(here), specular = g_specular.Load(here);
    const float3 normal = rt_unpack_normal(guide.a), place = denoise_place(pixel, guide.r);
    const float pixel_wide = abs(g_ray.x) * guide.r, rough = g_move.Load(here).z;
    const float frames_d = floor(diffuse.a), frames_s = floor(specular.a), rate = rt_history_scale();
    const bool young_d = frames_d < kRtYoungFrames, young_s = frames_s < kRtYoungFrames;
    const float3 own_d = rt_perceive(diffuse.rgb), own_s = rt_perceive(specular.rgb);
    const float2 left = g_noise.Load(here).xy;
    const float left_d = frames_d < 0.5f ? kAnyLight : left.x, left_s = frames_s < 0.5f ? kAnyLight : left.y;
    // Whole from noise of a twenty-fifth of the light on.
    float radius_d = rt_diffuse_radius(max(g_diffuse_hit.Load(here).a, 0.0f), pixel_wide, 0.25f + 25.0f * left_d / (own_d.x + 0.002f));
    float radius_s = rt_specular_radius(rough, guide.r, max(g_specular_hit.Load(here).a, 0.0f), abs(g_ray.x), 25.0f * left_s / (own_s.x + 0.002f));
    radius_d = young_d ? max(radius_d, young_reach(frames_d)) : radius_d;
    radius_s = young_s ? max(radius_s, young_reach(frames_s) * smoothstep(0.0f, 0.25f, rough)) : radius_s;
    float3 side, up;
    denoise_sides(rt_unoct(g_normals.Load(here).rg), side, up);
    const float curve = denoise_lay(g_guide, pixel, guide, size, normal, pixel_wide, side, up);
    const float across_d = rt_across_bend(radius_d * pixel_wide, curve, 0.4f, pixel_wide);
    const float across_s = rt_across_bend(radius_s * pixel_wide, curve, 0.02f + 0.75f * rough * rough, pixel_wide);
    const float turn = denoise_turn_wide(g_more.y + 2u);
    float weight_d = young_d ? (0.25f + frames_d) / kRtYoungFrames : 1.0f, weight_s = young_s ? (0.25f + frames_s) / kRtYoungFrames : 1.0f;
    float3 sum_d = diffuse.rgb * weight_d, sum_s = specular.rgb * weight_s;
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
            if (signal == 0u) {
                w *= rt_diffuse_facing(facing);
                if (w > 0.0f) {
                    const float4 d = g_diffuse.Load(int3(at, 0));
                    const float frames = floor(d.a), theirs = g_noise.Load(int3(at, 0)).x * (young ? rt_noise_root(frames, kRtHeldDiffuse, rate) : 1.0f);
                    w *= rt_light_weight(rt_apart(rt_perceive(d.rgb), own_d), max(left_d, theirs), own_d.x) * min(frames / kRtYoungFrames, 1.0f);
                    sum_d += d.rgb * w;
                    weight_d += w;
                }
            } else {
                w *= rt_specular_facing(facing, rough) * rt_lobes_alike(rough, g_move.Load(int3(at, 0)).z);
                if (w > 0.0f) {
                    const float4 s = g_specular.Load(int3(at, 0));
                    const float frames = floor(s.a), theirs = g_noise.Load(int3(at, 0)).y * (young ? rt_noise_root(frames, kRtHeldSpecular, rate) : 1.0f);
                    w *= rt_light_weight(rt_apart(rt_perceive(s.rgb), own_s), max(left_s, theirs), own_s.x) * min(frames / kRtYoungFrames, 1.0f);
                    sum_s += s.rgb * w;
                    weight_s += w;
                }
            }
        }
    }
    g_diffuse_out[id] = rt_finite(float4(sum_d / weight_d, frames_d));
    g_specular_out[id] = rt_finite(float4(sum_s / weight_s, frames_s));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_diffuse_out.GetDimensions(width, height);
    if (id.x < width && id.y < height) {
        if (g_guide.Load(int3(id.xy, 0)).a != 0.0f) {
            blur_pixel(id.xy, int2(width, height));
        } else {
            g_diffuse_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            g_specular_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        }
    }
}
