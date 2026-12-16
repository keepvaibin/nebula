// SPDX-License-Identifier: GPL-3.0-only
// The near field's filter over time: V_near averaged with what the same surface point had in the frames
// before, found by where it was (S.motion) and taken only where the pixel there was the same object at the same depth,
// at most 16 frames (a contact follows its caster as a shadow does), the history held inside what this frame's rays
// saw over five by five pixels of the same object (their mean give or take 1.25 of their spread: rt_sun_time.hlsl's
// rule, so a caster that moves leaves no trail). The near light (the light the blocked rays met, rgb) the same way,
// by the same taps and frames, each channel held by its own spread. rt_indirect_up.hlsl averages both over three by
// three pixels. A pixel Medium's and Low's checkerboard left out (rt_near.hlsl: a -1) takes the mean of the traced
// pixels of its surface over those five by five as its own this frame (none: open, and its history as it was).
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_same_surface.hlsli"

Texture2D<float4> g_raw : register(t9);            // raw (rt_near.hlsl): rgb the near light, a V_near
Texture2D<float2> g_history : register(t10);       // the frame before's: x V_near, y frames / most
Texture2D<float4> g_guide : register(t11);
Texture2D<float4> g_guide_before : register(t12);
Texture2D<float4> g_motion : register(t13);        // xy the move in pixels, z the distance before (0: not known)
Texture2D<float4> g_light_before : register(t14);  // the frame before's near light (rgb)
RT_FORMAT(rg16f) RWTexture2D<float2> g_out : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_light : register(u1);  // the near light over time (rgb)
// Pass constants: g_pass.w 1: the near field ran the frame before (its history images hold it).

float most_frames() {
    return 16.0f * rt_history_scale();
}

bool same_surface(float4 guide, float4 before, float away) {
    return rt_same_surface_before(guide, before, away);  // the same item, distance and facing (rt_same_surface.hlsli)
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_out.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const float4 guide = g_guide.Load(int3(pixel, 0));
    const float4 raw_both = g_raw.Load(int3(pixel, 0));
    const bool left_out = raw_both.a < 0.0f;  // the checkerboard's (rt_near.hlsl)
    float raw = raw_both.a;
    float3 raw_light = raw_both.rgb;
    if (left_out && guide.a == 0.0f) {
        raw = 1.0f;  // no surface: open, as rt_near.hlsl writes it
    }
    if (guide.a == 0.0f || ((g_more.z & 2048u) != 0u && !left_out)) {  // raw signals: copied through
        g_out[id.xy] = rt_finite(float2(raw, 1.0f / most_frames()));
        g_light[id.xy] = rt_finite(float4(raw_light, 1.0f));
        return;
    }
    float first = 0.0f, square = 0.0f, taps = 0.0f;
    float3 light_first = float3(0.0f, 0.0f, 0.0f), light_square = float3(0.0f, 0.0f, 0.0f);
    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            const int2 at = clamp(pixel + int2(x, y), int2(0, 0), int2(width, height) - 1);
            const float4 near = g_guide.Load(int3(at, 0));
            const float4 both = g_raw.Load(int3(at, 0));
            if (both.a >= 0.0f && rt_same_surface_now(guide, near)) {
                const float value = both.a;
                first += value;
                square += value * value;
                light_first += both.rgb;
                light_square += both.rgb * both.rgb;
                taps += 1.0f;
            }
        }
    }
    const float mean = first / max(taps, 1.0f);
    const float spread = sqrt(max(square / max(taps, 1.0f) - mean * mean, 0.0f));
    const float3 light_mean = light_first / max(taps, 1.0f);
    const bool lone = left_out && taps == 0.0f;  // no traced pixel of its surface about it: its history alone, unheld
    if (left_out) {
        raw = taps > 0.0f ? mean : 1.0f;
        raw_light = light_mean;
        if ((g_more.z & 2048u) != 0u) {  // raw signals: the fill alone, copied through
            g_out[id.xy] = rt_finite(float2(raw, 1.0f / most_frames()));
            g_light[id.xy] = rt_finite(float4(raw_light, 1.0f));
            return;
        }
    }
    const float low = lone ? 0.0f : min(raw, mean - 1.25f * spread - 0.02f), high = lone ? 1.0f : max(raw, mean + 1.25f * spread + 0.02f);
    const float3 light_spread = sqrt(max(light_square / max(taps, 1.0f) - light_mean * light_mean, 0.0f));
    const float3 light_low = lone ? float3(0.0f, 0.0f, 0.0f) : min(raw_light, max(light_mean - 1.25f * light_spread, 0.0f));
    const float3 light_high = lone ? float3(65504.0f, 65504.0f, 65504.0f) : max(raw_light, light_mean + 1.25f * light_spread);
    float sum = 0.0f, frames = 0.0f, weight = 0.0f;
    float3 light_sum = float3(0.0f, 0.0f, 0.0f);
    if (rt_history() && g_pass.w != 0u) {
        const float4 motion = g_motion.Load(int3(pixel, 0));
        if (motion.z > 0.0f) {
            const float2 at = float2(id.xy) + motion.xy;
            const float2 corner = floor(at);
            const float2 part = at - corner;
            for (int tap = 0; tap < 4; ++tap) {
                const int2 offset = int2(tap & 1, tap >> 1);
                const int2 from = int2(corner) + offset;
                if (from.x < 0 || from.y < 0 || from.x >= int(width) || from.y >= int(height)) {
                    continue;
                }
                if (!same_surface(guide, g_guide_before.Load(int3(from, 0)), motion.z)) {
                    continue;
                }
                const float w = (offset.x != 0 ? part.x : 1.0f - part.x) * (offset.y != 0 ? part.y : 1.0f - part.y);
                const float2 history = g_history.Load(int3(from, 0));
                sum += history.x * w;
                frames += history.y * w;
                light_sum += g_light_before.Load(int3(from, 0)).rgb * w;
                weight += w;
            }
        }
    }
    if (weight < 0.01f) {
        g_out[id.xy] = rt_finite(float2(raw, 1.0f / most_frames()));
        g_light[id.xy] = rt_finite(float4(raw_light, 1.0f));
        return;
    }
    // The history's age scaled by how much of the reprojected footprint is the same surface (the matched taps' weight,
    // 1 where all four are): a pixel next to a disocclusion, a sliver of its footprint matched, takes an age in
    // proportion (twice the matched share) rather than the sliver's whole age, which held the ghost a moving edge
    // trails. Half the footprint or more keeps the whole age.
    const float count = min(frames / weight * most_frames() * saturate(weight * 2.0f) + 1.0f, most_frames());
    const float share = max(1.0f / count, 1.0f / most_frames());
    g_out[id.xy] = rt_finite(float2(lerp(clamp(sum / weight, low, high), raw, share), count / most_frames()));
    g_light[id.xy] = rt_finite(float4(lerp(clamp(light_sum / weight, light_low, light_high), raw_light, share), 1.0f));
}
