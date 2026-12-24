// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Where every random number of the tracer comes from: 64 slices of 128 x 128 texels of four numbers, blue over the picture in
// every slice (at its whole, half and quarter grids), so a pass's error is spread as fine grain the filters take out, and even over
// each pixel's 64, so the frames' errors differ and an average over time converges (rt_noise_fill.hlsl makes them,
// tools/dev/make_blue_noise.py the volume and its check). The slices stand eight by eight in one image, for a texture of
// layers is another binding on every API. A frame takes the next slice; a use takes its own place in it (a fixed offset) and
// its own slice, so two uses at one pixel do not move together. rt_hash stays for integer picks that need many numbers (a
// reservoir's choice).
#ifndef NEBULA_RT_SAMPLE_HLSLI
#define NEBULA_RT_SAMPLE_HLSLI

#include "rt_frame.hlsli"

Texture2D<float4> g_blue_noise : register(t20);  // bound by every pass that samples (rt_walk.cpp rt_pass_binds)

// The uses. Add one here (and an offset below) for a new kind of number; a use from 16 up takes the texel's second
// pair (zw) at the same place as use - 16.
static const uint kSampleSun = 0u;          // a point of the sun's disc
static const uint kSampleSunPixel = 1u;     // the place within the pixel a sun ray leaves from
static const uint kSampleIndirectNear = 2u; // where the sky and bounce light's neighbour lies
static const uint kSampleLightTry = 3u;     // the local lights' draw (x) and which of them are tried at Medium (y)
static const uint kSampleLightNear = 4u;    // the frame before's neighbour reservoirs (xy one, zw the other)
static const uint kSampleBlur = 5u;         // the turn of the sun filter's disc
static const uint kSampleIndirect = 6u;     // the sky and bounce light's direction
static const uint kSampleReflect = 7u;      // a reflection's lobe
static const uint kSampleVolume = 8u;       // the light volume's place along a ray
static const uint kSampleLightDisc = 9u;    // the point of a large light's disc its shadow ray aims at
static const uint kSampleNear = 10u;        // the near field's directions (rt_near.hlsl)
static const uint kSampleBedCell = 11u;     // the light cache's cell read for a bed under water (rt_transmit.hlsl)
static const uint kSampleMirrorCell = 12u;  // and for what the water mirrors (rt_clear.hlsl)
static const uint kSampleCoat = 13u;        // which of a coated surface's two faces a mirror ray leaves by (rt_mirror.hlsli mirror_choose)
static const uint kSampleSecond = 16u;      // added to a use: the second pair
static const uint2 kSampleOffsets[16] = {
    uint2(0u, 0u), uint2(61u, 37u), uint2(23u, 101u), uint2(89u, 13u), uint2(47u, 71u), uint2(113u, 59u),
    uint2(7u, 83u), uint2(97u, 109u), uint2(31u, 19u), uint2(67u, 3u), uint2(11u, 47u), uint2(79u, 91u),
    uint2(53u, 29u), uint2(103u, 67u), uint2(17u, 117u), uint2(41u, 53u)};

static const uint kSampleSlices = 64u, kSampleAcross = 128u;  // rt_noise_fill.hlsl's

// The four numbers of a use at a pixel this frame, in (0, 1): the middles of 256 steps.
float4 rt_sample_texel(uint2 pixel, uint frame, uint use) {
    const uint slice = (frame + (use & 15u) * 11u) & (kSampleSlices - 1u);
    const uint2 tile = uint2(slice & 7u, slice >> 3u) * kSampleAcross;
    const float4 texel = g_blue_noise.Load(int3(tile + ((pixel + kSampleOffsets[use & 15u]) & (kSampleAcross - 1u)), 0));
    return texel * (255.0f / 256.0f) + 0.5f / 256.0f;
}

// Two numbers in [0, 1) for pixel `pixel`, frame `frame`, use `use` (both layers: each has its filter after it).
float2 rt_sample(uint2 pixel, uint frame, uint use) {
    const float4 four = rt_sample_texel(pixel, frame, use);
    return (use & kSampleSecond) != 0u ? four.zw : four.xy;
}

// Three: the use's pair and the first of its other pair.
float3 rt_sample3(uint2 pixel, uint frame, uint use) {
    const float4 four = rt_sample_texel(pixel, frame, use);
    return (use & kSampleSecond) != 0u ? four.zwx : four.xyz;
}

#endif
