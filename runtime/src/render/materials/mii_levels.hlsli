// SPDX-License-Identifier: GPL-3.0-only
// A Mii's face with its smaller levels in one picture (Game/Mii/MiiFaceTexture.cpp makeFaceTexture): the face's S by S
// texels on top, and in a strip of S / 2 rows under them its halves, quarters and so on side by side, down to 8 texels.
// Colours are times their alpha, so neither a filter nor a level takes the nothing around an eye into the eye's edge.

#ifndef MII_LEVELS_HLSLI
#define MII_LEVELS_HLSLI

static const float kFaceLeast = 8.0;  // the smallest level's side
static const float kFaceTaps = 4.0;   // the most looks along a slanted face

// The face at `uv` on level `level`, the picture's size and the face's side given.
float4 face_on_level(float2 uv, float level, float2 size, float side) {
    const float wide = side * exp2(-level);
    const float2 first = level < 0.5 ? float2(0.0, 0.0) : float2(side - 2.0 * wide, side);
    return TEX(0).SampleLevel(SAMP(0), (first + clamp(uv * wide, 0.5, wide - 0.5)) / size, 0.0);
}

// The face at `uv` over the pixel: between the two levels whose texels are as large as the pixel is short, at so many
// places along its long side as it is longer. The colour divided by its alpha again.
float4 face_at(float2 uv) {
    float2 size;
    TEX(0).GetDimensions(size.x, size.y);
    const float side = size.x;
    const float2 across = ddx(uv) * side, down = ddy(uv) * side;
    const float a = dot(across, across), b = dot(down, down);
    const float2 along = a > b ? across : down;
    const float longest = max(sqrt(max(a, b)), 1.0e-6);
    const float shortest = max(abs(across.x * down.y - across.y * down.x) / longest, longest / kFaceTaps);
    const float most = log2(side / kFaceLeast);
    const float level = clamp(log2(max(shortest, 1.0e-6)), 0.0, most);
    const float low = min(floor(level), most - 1.0);
    const float taps = clamp(ceil(longest / max(shortest, 1.0) - 0.01), 1.0, kFaceTaps);
    float4 sum = 0.0;
    [loop] for (float n = 0.0; n < taps; n += 1.0) {
        const float2 at = uv + along / side * ((n + 0.5) / taps - 0.5);
        sum += lerp(face_on_level(at, low, size, side), face_on_level(at, low + 1.0, size, side), level - low);
    }
    sum /= taps;
    return float4(sum.a > 0.0 ? sum.rgb / sum.a : float3(0.0, 0.0, 0.0), sum.a);
}

#endif  // MII_LEVELS_HLSLI
