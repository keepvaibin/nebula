// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The unified denoiser's third pass: a pixel new on the picture (uncovered, or its light just changed) has a frame or two of rays behind it
// and would show their grain. Until it has four it takes the older averages of its own surface from as far as sixteen pixels about it, by eight taps, less
// of them with each frame of its own. A tap counts by its light too, and its lobe, as in the blur: without, a metal's images ran into each other while they slid.
// A pixel with four or more is handed on as it is: nearly all of a picture, for a load and a store.
// Each signal's a turns here from its age into the noise left in it, which the blur asks of every tap (rt_denoise_blur.hlsl).
#include "rt_denoise_common.hlsli"

Texture2D<float4> g_diffuse : register(t9);   // rgb, a the frames (rt_frames_with)
Texture2D<float4> g_specular : register(t10);
Texture2D<float4> g_guide : register(t11);
Texture2D<float4> g_move : register(t12);     // z the lobe's roughness
Texture2D<float4> g_noise : register(t13);    // x, y the noise left in the two, perceived
RT_FORMAT(rgba16f) RWTexture2D<float4> g_diffuse_out : register(u0);   // rgb, a the noise left
RT_FORMAT(rgba16f) RWTexture2D<float4> g_specular_out : register(u1);

static const float kYoung = kRtYoungFrames;
static const uint kTaps = 8u;
static const float kAnyLight = 1.0e3f;  // the noise of a pixel with nothing behind it: whatever light its neighbours have is its own

// A pixel: its young signals filled, the others handed on.
void fix_pixel(uint2 id, int2 size) {
    const int2 pixel = int2(id);
    const int3 here = int3(pixel, 0);
    float4 diffuse = g_diffuse.Load(here), specular = g_specular.Load(here);
    diffuse.a = floor(diffuse.a);  // (the rest are the votes: rt_frames_with)
    specular.a = floor(specular.a);
    const float2 left = g_noise.Load(here).xy;
    const bool young_d = diffuse.a < kYoung, young_s = specular.a < kYoung;
    [branch] if (young_d || young_s) {
        const float4 guide = g_guide.Load(here);
        if (guide.a != 0.0f) {
            const float3 normal = rt_unpack_normal(guide.a), place = denoise_place(pixel, guide.r);
            const float rough = g_move.Load(here).z, turn = denoise_turn_wide(g_more.y);
            // The step between taps, pixels: eight for a pixel with nothing behind it, four for one that is nearly done.
            const float reach_d = 2.0f * lerp(8.0f, 4.0f, saturate(diffuse.a / kYoung));
            const float reach_s = 2.0f * lerp(8.0f, 4.0f, saturate(specular.a / kYoung)) * smoothstep(0.0f, 0.25f, rough);
            const float room = 0.004f * guide.r + 1.0f, wide = abs(g_ray.x) * guide.r;
            // Along a bend, and across it as far as the lobe goes (denoise_lay); on a flat round, in the picture.
            float3 side = float3(0.0f, 0.0f, 0.0f), up = side;
            const float curve = denoise_lay(g_guide, pixel, guide, size, normal, wide, side, up);
            const float2 centre = float2(pixel) + 0.5f;
            const float2 step_x = curve > 0.0f ? denoise_seen(place + side * wide) - centre : float2(1.0f, 0.0f);
            const float2 step_y = curve > 0.0f ? denoise_seen(place + up * wide) - centre : float2(0.0f, 1.0f);
            const float across_d = rt_across_bend(reach_d * wide, curve, 0.4f, wide) / wide;
            const float across_s = rt_across_bend(reach_s * wide, curve, 0.02f + 0.75f * rough * rough, wide) / wide;
            // Its own light counts for the frames behind it, a neighbour's for a share of its.
            float weight_d = 0.25f + diffuse.a, weight_s = 0.25f + specular.a;
            float3 sum_d = diffuse.rgb * weight_d, sum_s = specular.rgb * weight_s;
            // What parts a tap from the pixel may be the pixel's few rays' noise, as much as the tap's own frames stray by (rt_noise_root): where a ray in
            // forty brings the light its first frame is black, and its neighbours' light is no other's.
            const float3 own_d = rt_perceive(diffuse.rgb), own_s = rt_perceive(specular.rgb);
            const float room_d = diffuse.a < 0.5f ? kAnyLight : left.x, room_s = specular.a < 0.5f ? kAnyLight : left.y, rate = rt_history_scale();
            [loop] for (uint k = 0u; k < kTaps; ++k) {
                const float2 disc = denoise_tap(k, kTaps, turn);
                [unroll] for (uint signal = 0u; signal < 2u; ++signal) {
                    if (signal == 0u ? !young_d : !young_s) {
                        continue;
                    }
                    const float2 tap = step_x * (disc.x * (signal == 0u ? reach_d : reach_s)) + step_y * (disc.y * (signal == 0u ? across_d : across_s));
                    const int2 at = pixel + int2(floor(tap + 0.5f));
                    if (any(at < 0) || any(at >= size) || all(at == pixel)) {
                        continue;
                    }
                    const float4 there = g_guide.Load(int3(at, 0));
                    if (!denoise_same_item(guide, there)) {
                        continue;
                    }
                    const float facing = dot(rt_unpack_normal(there.a), normal);
                    const float w = denoise_plane(denoise_place(at, there.r), place, normal, room) *
                                    (signal == 0u ? rt_diffuse_facing(facing) : rt_specular_facing(facing, rough) * rt_lobes_alike(rough, g_move.Load(int3(at, 0)).z));
                    if (!(w > 0.0f)) {
                        continue;
                    }
                    const float2 theirs = g_noise.Load(int3(at, 0)).xy;
                    if (signal == 0u) {
                        const float4 d = g_diffuse.Load(int3(at, 0));
                        const float stray = theirs.x * rt_noise_root(floor(d.a), kRtHeldDiffuse, rate);
                        const float by = w * min(floor(d.a), 8.0f) * 0.5f * rt_light_weight(rt_apart(rt_perceive(d.rgb), own_d), max(room_d, stray), own_d.x);
                        sum_d += d.rgb * by;
                        weight_d += by;
                    } else {
                        const float4 s = g_specular.Load(int3(at, 0));
                        const float stray = theirs.y * rt_noise_root(floor(s.a), kRtHeldSpecular, rate);
                        const float by = w * min(floor(s.a), 8.0f) * 0.5f * rt_light_weight(rt_apart(rt_perceive(s.rgb), own_s), max(room_s, stray), own_s.x);
                        sum_s += s.rgb * by;
                        weight_s += by;
                    }
                }
            }
            diffuse.rgb = young_d ? sum_d / weight_d : diffuse.rgb;
            specular.rgb = young_s ? sum_s / weight_s : specular.rgb;
        }
    }
    g_diffuse_out[id] = rt_finite(float4(diffuse.rgb, left.x));
    g_specular_out[id] = rt_finite(float4(specular.rgb, left.y));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_diffuse_out.GetDimensions(width, height);
    if (id.x < width && id.y < height) {
        fix_pixel(id.xy, int2(width, height));
    }
}
