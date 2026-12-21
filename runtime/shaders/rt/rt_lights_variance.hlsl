// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The built-in denoiser's second pass (rt_denoiser.h BuiltInDenoiser: temporal, variance, three a-trous steps): the
// noise each pixel of the average over time is known to have, once for the three steps over space that follow.
// The variance of the average: over time by the moments rt_lights_time.hlsl keeps where the history holds four frames or
// more (the colour's second moment less the average's own square, each channel by its share of the luminance: a change of hue
// at one brightness is noise too), else the short average's spread about the pixel (Schied et al. 2017's spatial estimate);
// over the root of the frames behind it, not the frames: the lamps' rays are reused from frame to frame (ReSTIR keeps a
// reservoir's sample for up to twenty), so the frames are not that many draws apart, and over all of them the variance said a
// young average with half its noise left was settled. Here it is smoothed over three by three pixels of the pixel's own surface
// (the same item, distance and facing: rt_same_surface.hlsli, kRtSameFacing) by the 3 x 3 binomial, SVGF's prefilter, and
// written as its square root: the standard deviation, which the a-trous steps weigh their taps by (rt_lights_space.hlsl), less
// at each wider step as each step's taps average it down. A deviation, not a variance, so the half float holds it: a
// lamp's light in light units runs to thousands, its variance past the half float's 65504.
// Run for the lamps' light (full size) and the sky and bounce light (half size): rt_walk.h kRtNodes "lights-variance",
// "indirect-variance". Both layers (g_pass.x): the second layer's pixel without a surface keeps the opaque layer's.
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_same_surface.hlsli"
#include "rt_tile.hlsli"

Texture2D<float4> g_average : register(t9);   // g: the frames behind it, over the most it holds (rt_lights_time.hlsl)
Texture2D<float4> g_moments : register(t10);  // r, g the luminance's moments over time; a the spread about the pixel
Texture2D<float4> g_guide : register(t11);    // eye distance, the object's slot in two parts, the normal packed (0: none)
RT_FORMAT(r16f) RWTexture2D<float> g_deviation : register(u0);

// The binomial's weights by distance from the centre (1 2 1 over 4, each axis).
static const float kNear[2] = {0.5f, 0.25f};
static const float3 kLuminance = float3(0.2126f, 0.7152f, 0.0722f);

float variance_at(int2 at) {
    const float4 m = g_moments.Load(int3(at, 0));
    const float4 average = g_average.Load(int3(at, 0));
    const float most = 32.0f * rt_history_scale();  // rt_lights_time.hlsl most_frames
    const float count = max(average.g * most, 1.0f);
    const float over_time = max(m.g - dot(average.rba * average.rba, kLuminance), 0.0f);
    return (count < 4.0f ? max(over_time, m.a * m.a) : over_time) * rsqrt(count);
}

// The three by three about each pixel from the group's tile: its 16 x 16 pixels and one around (18 x 18, each at the picture's edge
// clamped as the taps are), each one's variance made once, not by the nine whose taps it is (12 bytes a pixel).
static const int kGroupSide = 16, kGroupThreads = kGroupSide * kGroupSide;  // (the walk's dispatch: RtGrid::Tiles and HalfTiles)
static const int kTile = kGroupSide + 2;
groupshared uint s_slot[kTile * kTile];      // the object's slot
groupshared uint s_facing[kTile * kTile];    // its packed normal (0 where no surface)
groupshared float s_variance[kTile * kTile];

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_deviation.GetDimensions(width, height);
    {
        const int2 origin = int2(group.xy) * kGroupSide - 1;
        for (int e = int(flat); e < kTile * kTile; e += kGroupThreads) {
            const int2 at = clamp(origin + int2(e % kTile, e / kTile), int2(0, 0), int2(width, height) - 1);
            const float4 near = g_guide.Load(int3(at, 0));
            s_slot[e] = rt_halves(near.g, near.b);
            s_facing[e] = f32tof16(near.a);
            s_variance[e] = near.a != 0.0f ? variance_at(at) : 0.0f;
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int here = (int(local.y) + 1) * kTile + int(local.x) + 1;
    const uint slot = s_slot[here], facing = s_facing[here];
    if (facing == 0u) {
        if (rt_second_layer()) {
            return;  // the opaque layer's stands
        }
        g_deviation[id.xy] = 0.0f;
        return;
    }
    const float3 normal = rt_unpack_normal(f16tof32(facing));
    float variance = 0.0f, counted = 0.0f;
    [unroll] for (int vy = -1; vy <= 1; ++vy) {
        [unroll] for (int vx = -1; vx <= 1; ++vx) {
            const int e = here + vy * kTile + vx;
            if (s_slot[e] == slot && s_facing[e] != 0u && rt_tile_faces(s_facing[e], facing, normal)) {  // rt_same_surface_now
                const float w = kNear[abs(vx)] * kNear[abs(vy)];
                variance += s_variance[e] * w;
                counted += w;
            }
        }
    }
    g_deviation[id.xy] = rt_finite(sqrt(variance / max(counted, 1e-4f)));
}
