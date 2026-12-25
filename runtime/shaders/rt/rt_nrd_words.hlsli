// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The forms of the pictures between the tracer and its denoiser's plug-in (render/rt/rt_nrd_abi.h, rt_nrd_pass.h):
//   the surface   the world's normal folded onto a square and turned by an eighth, the roughness and the side of the fold in a third part, a kind of 0 to 3;
//   a light       its brightness and two colours beside it (YCoCg), and how far off what brings it stands, a share of a reach that grows with the distance and shrinks
//                 for a sharp mirror;
//   the sun       how wide the shade's soft edge is at the pixel, what of the sun's colour comes through what stands in its way, and the answer, kept as a square root.
// The unit tests run this text (rt_nrd_tests.cpp).
#ifndef NEBULA_RT_NRD_WORDS_HLSLI
#define NEBULA_RT_NRD_WORDS_HLSLI

static const float kNrdMost = 65504.0f;              // the largest half float
static const float kNrdRoughLeast = 1.5f / 512.0f;   // no roughness of 0: its sign says which side of the fold the normal is on
static const float kNrdSkyZ = -65504.0f;             // past the range that is denoised (rt_nrd_pass.cpp kRange)
// The reach: at the eye, for each unit of distance, and how many times as far for an exact mirror (rt_nrd_pass.cpp gives the plug-in the same three).
static const float kNrdReachNear = 300.0f, kNrdReachGrows = 0.1f, kNrdReachMirror = 20.0f;

float4 nrd_surface(float3 normal, float rough, uint kind) {
    const float3 folded = normal / max(abs(normal.x) + abs(normal.y) + abs(normal.z), 1e-6f);
    const float r = max(saturate(rough), kNrdRoughLeast), half_x = folded.x * 0.5f, up = folded.y * 0.5f + 0.5f;
    return float4(up + half_x, up - half_x, (folded.z < 0.0f ? -r : r) * 0.5f + 0.5f, saturate(float(kind) / 3.0f));
}

// How much of its reach the way `hit` is, for a surface `away` from the eye of this roughness (a body's light: 1).
float nrd_reach(float away, float rough) {
    const float r = saturate(rough), wide = (1.0f - exp(-138.629436f * r * r)) * sqrt(r);
    return (kNrdReachNear + kNrdReachGrows * abs(away)) * lerp(kNrdReachMirror, 1.0f, wide);
}
float nrd_hit_share(float hit, float away, float rough) {
    return saturate(max(hit, 0.0f) / nrd_reach(away, rough));
}

float4 nrd_light(float3 light, float hit_share) {
    const float3 c = min(max(rt_finite(light), float3(0.0f, 0.0f, 0.0f)), float3(kNrdMost, kNrdMost, kNrdMost));
    return float4((c.x + 2.0f * c.y + c.z) * 0.25f, (c.x - c.z) * 0.5f, (2.0f * c.y - c.x - c.z) * 0.25f, hit_share);
}
float3 nrd_light_of(float4 word) {
    const float beside = word.x - word.z;
    return max(rt_finite(float3(beside + word.y, word.x + word.z, beside - word.y)), float3(0.0f, 0.0f, 0.0f));
}

// The half width of the soft edge an occluder `stopped` along the way to a sun of this half angle's tangent throws; kNrdMost: nothing stands on the way (`stopped`
// kNoOccluder), 0: the surface is turned from the sun and has no ray (`stopped` under 0).
float nrd_soft_edge(float stopped, float tangent) {
    return stopped < 0.0f ? 0.0f : stopped >= kNrdMost ? kNrdMost : min(stopped * tangent * 0.5f, 32768.0f);
}
float4 nrd_shade(float3 seen, float stopped) {
    const float3 through = saturate(seen);
    return float4(stopped < 0.0f || stopped >= kNrdMost ? 1.0f : 0.0f, through.x, through.y, through.z);
}
// The sun's V: the denoiser's answer, and a V in its form.
float3 nrd_sun_of(float4 word) {
    return float3(word.y * word.y, word.z * word.z, word.w * word.w);
}
float4 nrd_sun(float3 v) {
    const float3 root = sqrt(saturate(v));
    return float4((root.x + root.y + root.z) * (1.0f / 3.0f), root.x, root.y, root.z);
}

#endif  // NEBULA_RT_NRD_WORDS_HLSLI
