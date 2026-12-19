// SPDX-License-Identifier: GPL-3.0-only
// The local lights' light (red, green, blue in r, b, a; g the frames averaged) over space, after the average over time
// (rt_lights_time.hlsl): an a-trous step, 5 by 5 taps `step` pixels apart, run with steps 1, 2 and 4. A neighbour counts
// by how surely it is the same surface and the same light: the same object; in the pixel's own plane (its place against
// the pixel's normal); facing the same way; and a luminance no farther from the pixel's than the noise the pixel is
// known to have (the deviation the variance pass made of rt_lights_time.hlsl's variance, smoothed once over three by
// three pixels: rt_lights_variance.hlsl; halved in reach by each step as the noise itself is: the weight of Schied et
// al. 2017). The last step writes red, green, blue as the programs read them. Steps three to five of the built-in
// denoiser (rt_denoiser.h BuiltInDenoiser), run for the lamps' light and for the sky and bounce light (rt_walk.h
// kRtNodes).
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_same_surface.hlsli"

Texture2D<float4> g_guide : register(t11);  // eye distance, the object's slot in two parts, the normal packed (0: no surface)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);
Texture2D<float4> g_in : register(t9);
Texture2D<float> g_deviation : register(t10);  // the luminance's deviation, smoothed (rt_lights_variance.hlsl)
static const float3 kLuminance = float3(0.2126f, 0.7152f, 0.0722f);
// The noise at a step's reach, against the light, at or under which a pixel is settled and keeps its own value.
static const float kSettled = 0.02f;

// The step (b1, rt_frame.hlsli): g_pass.y pixels between taps; g_pass.z 1 the last step.

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_out.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const float4 guide = g_guide.Load(int3(pixel, 0));
    const float4 centre = g_in.Load(int3(pixel, 0));
    const float frames = g_pass.z != 0u ? 1.0f : centre.g;
    if (guide.a == 0.0f) {
        if (rt_second_layer()) {
            return;  // the added light there is the opaque layer's
        }
        g_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    if ((g_more.z & 2048u) != 0u) {
        // Raw signals for an outside denoiser: the centre alone, written before the taps' set-up (the pass then costs a
        // copy, not 24 skipped taps a pixel).
        g_out[id.xy] = rt_finite(g_pass.z != 0u ? float4(centre.r, centre.b, centre.a, 1.0f) : float4(centre.r, frames, centre.b, centre.a));
        return;
    }
    static const float kTap[3] = {6.0f / 16.0f, 4.0f / 16.0f, 1.0f / 16.0f};
    const int step_ = int(g_pass.y);
    const float3 normal = rt_unpack_normal(guide.a);
    const float3 place = rt_eye_ray(g_ray, float2(pixel) + 0.5f) * guide.r;
    // How far a neighbour may stand off the pixel's plane: a pixel's width there, and the depth's own steps.
    const float off_plane = 1.5f * abs(g_ray.x) * guide.r + 0.002f * guide.r + 0.25f;
    // The pixel's noise: the variance pass's deviation (its own and its neighbours' of the same surface, three by three).
    const float unsure = max(g_deviation.Load(int3(pixel, 0)), 0.0f) / float(g_pass.y);
    const float like = 1.0f / (4.0f * unsure + 0.004f);
    const float bright = dot(centre.rba, kLuminance);
    if (unsure <= kSettled * bright) {
        // Settled: the noise left at this step's reach is at most a fiftieth of the light (the average over time holds
        // it). The taps would only soften real detail (a light's edge, a texture's shading) and cost 24 reads; the pixel
        // keeps its own value. The deviation halves with each step, so each wider step leaves more pixels alone. This
        // holds the case of no light and no noise about it too (a lamp's light steadily none: past its reach, or
        // shadowed), where the taps would weigh a lit neighbour by exp(-250 x its luminance), light leaked into the dark.
        g_out[id.xy] = rt_finite(g_pass.z != 0u ? float4(centre.r, centre.b, centre.a, 1.0f) : float4(centre.r, frames, centre.b, centre.a));
        return;
    }
    float3 sum = centre.rba * (kTap[0] * kTap[0]);
    float weight = kTap[0] * kTap[0];
    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            if (x == 0 && y == 0) {
                continue;
            }
            const int2 at = pixel + int2(x, y) * step_;
            if (at.x < 0 || at.y < 0 || at.x >= int(width) || at.y >= int(height)) {
                continue;
            }
            const float4 near = g_guide.Load(int3(at, 0));
            if (!rt_same_surface_now(guide, near)) {
                continue;  // another item, or the same one facing another way (a bevel beside its face: RTAAA-050)
            }
            const float3 there = rt_eye_ray(g_ray, float2(at) + 0.5f) * near.r;
            const float apart = abs(dot(normal, there - place));
            const float facing = saturate(dot(normal, rt_unpack_normal(near.a)));
            // Facing: SVGF's order of strictness (cos^32: a half at 12 degrees). The fourth power kept a quarter at 45
            // degrees, and a bevel took its face's rail light through it.
            const float same = saturate(1.0f - apart / (off_plane * float(step_))) * pow(facing, 32.0f);
            if (same <= 0.0f) {
                continue;
            }
            const float3 value = g_in.Load(int3(at, 0)).rba;
            const float w = kTap[abs(x)] * kTap[abs(y)] * same * exp(-abs(dot(value, kLuminance) - bright) * like);
            sum += value * w;
            weight += w;
        }
    }
    const float3 now = sum / weight;
    g_out[id.xy] = rt_finite(g_pass.z != 0u ? float4(now.x, now.y, now.z, 1.0f) : float4(now.x, frames, now.y, now.z));
}
