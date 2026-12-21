// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The local lights' light (red, green, blue in r, b, a; g the frames averaged) over space, after the average over time
// (rt_lights_time.hlsl): an a-trous step, the twelve taps of the 5 by 5 within two steps of the pixel, `step` pixels apart, run with steps 1, 2 and 4. A neighbour counts
// by how surely it is the same surface and the same light: the same object; in the pixel's own plane (its place against
// the pixel's normal); facing within kSpaceFacing, weighed by the cosine's sixteenth power; and a light no farther from the
// pixel's than the noise the pixel is known to have (the deviation the variance pass made of rt_lights_time.hlsl's variance,
// smoothed once over three by three pixels: rt_lights_variance.hlsl; the weight of Schied et al. 2017), by its luminance or by
// half its colour's distance, the larger, so a red light's tap does not count on a blue-lit face of one brightness. Each step's
// noise is the deviation over the root of its spacing: the step before averaged the noise over its taps, but those taps were
// themselves averages of overlapping neighbours, and over the whole spacing a third step was told a fifth of the noise there
// still was, and left Toad's cap and the street's stones speckled. The last step writes red, green, blue as the programs read them. Steps three to five of the built-in
// denoiser (rt_denoiser.h BuiltInDenoiser), run for the lamps' light and for the sky and bounce light (rt_walk.h
// kRtNodes).
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_same_surface.hlsli"
#include "rt_tile.hlsli"

Texture2D<float4> g_guide : register(t11);  // eye distance, the object's slot in two parts, the normal packed (0: no surface)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);
Texture2D<float4> g_in : register(t9);
Texture2D<float> g_deviation : register(t10);  // the luminance's deviation, smoothed (rt_lights_variance.hlsl)
static const float3 kLuminance = float3(0.2126f, 0.7152f, 0.0722f);
// The noise at a step's reach, against the light, at or under which a pixel is settled and keeps its own value: three in a
// thousand, a step of a 10-bit display's under a lamp; 0.02 left a speckle of a fiftieth of the light that the eye reads on a
// still picture (Star Festival's street at dusk).
static const float kSettled = 0.003f;
// The least cosine between the pixel's normal and a tap's (28 degrees): a curve's neighbours at step 4 (Toad's cap, a ball) turn
// further than kRtSameFacing's 16 degrees, and the taps left were too few to average its noise. The tap is weighed by the cosine's
// sixteenth power (a half at 17 degrees, 0.13 at 28), so a bevel beside a lit face takes little of its light (RTAAA-050).
static const float kSpaceFacing = 0.88f;

// The step (b1, rt_frame.hlsli): g_pass.y pixels between taps; g_pass.z 1 the last step.

// What the taps of steps 1 and 2 read, once for a group of 16 x 16 pixels and as far about it as they go, only where a pixel of it is not
// settled (s_wanted), packed (rt_tile.hlsli: 12 bytes a pixel). Step 4's reach is too wide a margin to gather: its taps read the
// images, in groups of the same size.
static const int kGroupSide = 16, kGroupThreads = kGroupSide * kGroupSide;  // (the walk's dispatch: RtGrid::Tiles and HalfTiles)
static const int kWidestKept = 2;
static const int kTileMost = (kGroupSide + 4 * kWidestKept) * (kGroupSide + 4 * kWidestKept);
groupshared uint s_wanted;
groupshared uint s_light[kTileMost];  // g_in's light
groupshared uint s_slot[kTileMost];   // the object's slot
groupshared uint s_place[kTileMost];  // its packed normal (0 where no surface), its distance

// The light as the next step, or the programs, read it.
float4 stored(float3 light, float frames) {
    return g_pass.z != 0u ? float4(light, 1.0f) : float4(light.x, frames, light.y, light.z);
}

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_out.GetDimensions(width, height);
    if (flat == 0u) {
        s_wanted = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    const int step_ = int(g_pass.y);
    const bool kept = step_ <= kWidestKept;
    const int2 pixel = int2(id.xy);
    const float4 guide = g_guide.Load(int3(pixel, 0));
    const float4 centre = g_in.Load(int3(pixel, 0));
    const float bright = dot(centre.rba, kLuminance);
    float unsure = 0.0f;
    bool wanted = false;
    if (id.x < width && id.y < height) {
        if (guide.a == 0.0f) {
            if (!rt_second_layer()) {  // (the added light there is the opaque layer's)
                g_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            }
        } else if ((g_more.z & 2048u) != 0u) {
            g_out[id.xy] = rt_finite(stored(centre.rba, centre.g));  // raw signals for an outside denoiser: the centre alone
        } else {
            // The pixel's noise: the variance pass's deviation (its own and its neighbours' of the same surface, three by three),
            // over the root of the step (above).
            unsure = max(g_deviation.Load(int3(pixel, 0)), 0.0f) * rsqrt(float(g_pass.y));
            if (unsure <= kSettled * bright) {
                // Settled: the noise left at this step's reach is at most kSettled of the light (the average over time holds
                // it). The taps would only soften real detail (a light's edge, a texture's shading); the pixel
                // keeps its own value. The deviation falls with each step, so each wider step leaves more pixels alone. This
                // holds the case of no light and no noise about it too (a lamp's light steadily none: past its reach, or
                // shadowed), where the taps would weigh a lit neighbour by exp(-200 x its luminance), light leaked into the dark.
                g_out[id.xy] = rt_finite(stored(centre.rba, centre.g));
            } else {
                wanted = true;
                s_wanted = 1u;  // any writer: the same value
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    const int margin = 2 * step_, side = kGroupSide + 2 * margin;
    if (kept && s_wanted != 0u) {
        const int2 corner = int2(group.xy) * kGroupSide - margin;
        [loop] for (int e = int(flat); e < side * side; e += kGroupThreads) {
            const int2 at = clamp(corner + int2(e % side, e / side), int2(0, 0), int2(width, height) - 1);
            const float4 near = g_guide.Load(int3(at, 0));
            s_light[e] = rt_pack_light(g_in.Load(int3(at, 0)).rba);
            s_slot[e] = rt_halves(near.g, near.b);
            s_place[e] = rt_halves(near.a, near.r);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (!wanted) {
        return;
    }
    const int here = (int(local.y) + margin) * side + int(local.x) + margin;
    static const float kTap[3] = {6.0f / 16.0f, 4.0f / 16.0f, 1.0f / 16.0f};
    const float3 normal = rt_unpack_normal(guide.a);
    const uint slot = rt_halves(guide.g, guide.b);
    const float3 place = rt_eye_ray(g_ray, float2(pixel) + 0.5f) * guide.r;
    // How far a neighbour may stand off the pixel's plane: a pixel's width there, and the depth's own steps.
    const float off_plane = 1.5f * abs(g_ray.x) * guide.r + 0.002f * guide.r + 0.25f;
    // How far a tap's light may stand from the pixel's: four of its noise, and a fiftieth of its light (a lit face's own
    // shading, which no noise is), and a floor (a dark pixel's).
    const float like = 1.0f / (4.0f * unsure + 0.02f * bright + 0.005f);
    float3 sum = centre.rba * (kTap[0] * kTap[0]);
    float weight = kTap[0] * kTap[0];
    [loop] for (int y = -2; y <= 2; ++y) {
        [loop] for (int x = -2; x <= 2; ++x) {
            if (x == 0 && y == 0) {
                continue;
            }
            const int2 at = pixel + int2(x, y) * step_;
            if (at.x < 0 || at.y < 0 || at.x >= int(width) || at.y >= int(height)) {
                continue;
            }
            const int e = here + (y * side + x) * step_;
            uint there_slot, far_;
            [branch] if (kept) {
                there_slot = s_slot[e];
                far_ = s_place[e];
            } else {
                const float4 near = g_guide.Load(int3(at, 0));
                there_slot = rt_halves(near.g, near.b);
                far_ = rt_halves(near.a, near.r);
            }
            if ((far_ & 0xFFFFu) == 0u || there_slot != slot) {
                continue;
            }
            const float faces = dot(normal, rt_unpack_normal(f16tof32(far_ & 0xFFFFu)));
            if (faces < kSpaceFacing) {
                continue;  // the same item facing another way (a bevel beside its face: RTAAA-050)
            }
            const float3 there = rt_eye_ray(g_ray, float2(at) + 0.5f) * f16tof32(far_ >> 16u);
            const float apart = abs(dot(normal, there - place));
            // Facing: cos^16 (above). The fourth power kept a quarter at 45 degrees, and a bevel took its face's rail light through it.
            float facing = saturate(faces);
            [unroll] for (int twice = 0; twice < 4; ++twice) {
                facing *= facing;
            }
            const float same = saturate(1.0f - apart / (off_plane * float(step_))) * facing;
            if (same <= 0.0f) {
                continue;
            }
            float3 value;
            [branch] if (kept) {
                value = rt_light_of(s_light[e]);
            } else {
                value = g_in.Load(int3(at, 0)).rba;
            }
            const float off = max(abs(dot(value, kLuminance) - bright), 0.5f * length(value - centre.rba));
            const float w = kTap[abs(x)] * kTap[abs(y)] * same * exp(-off * like);
            sum += value * w;
            weight += w;
        }
    }
    g_out[id.xy] = rt_finite(stored(sum / weight, centre.g));
}
