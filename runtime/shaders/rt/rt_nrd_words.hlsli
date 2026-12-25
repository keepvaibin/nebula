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
static const float kNrdSkyZ = -1.0e6f;               // past the range that is denoised (rt_nrd_pass.cpp kRange)
static const float kNrdFarthest = 4.9e5f;            // and every surface within it, however far: one past it would get no answer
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

// What part of a light is another than a frame ago: 0 to 1, and 0 where either is not known (under 0).
float nrd_went(float now, float before) {
    return now < 0.0f || before < 0.0f ? 0.0f : saturate(abs(now - before) / max(max(now, before), 1e-6f));
}
// The trust in the history of a light of which this part is another in every frame. A trust of c keeps the last 1 / (1 - c) frames, whose mean is then never more
// than kNrdLag of the light behind. A light that changes by less than kNrdStill holds: all of its history.
static const float kNrdLag = 0.025f, kNrdStill = 0.0005f;
float nrd_trust(float went) {
    return saturate(1.0f - max(went - kNrdStill, 0.0f) / kNrdLag);
}

// How much a change of the lamps counts in a light of which `lamps` is theirs and `others` the rest: whole wherever any of theirs arrives (the rest is in part their
// light come back from what they lay it on, and changes with them), nothing on a surface that lies wholly in their shadow.
float nrd_theirs(float lamps, float others) {
    return saturate(100000.0f * max(lamps, 0.0f) / max(max(lamps, 0.0f) + max(others, 0.0f), 1e-6f));
}

// The trust in what a face mirrors where its thing turns so far (radians) in every frame: the last frames in which it turned by no more than kNrdTurn of its lobe's
// half angle, or of kNrdFine for a mirror finer than that. The denoiser follows a mirror's image by where the surface stood and by the eye, not by how it faced.
static const float kNrdTurn = 0.04f, kNrdFine = 0.01f, kNrdTurnStill = 0.00002f, kNrdImageStill = 0.0015f;
float nrd_trust_turned(float turned, float rough, float still) {
    const float r = saturate(rough);
    return saturate(1.0f - max(turned - still, 0.0f) / (kNrdTurn * max(1.7320508f * r * r, kNrdFine)));
}

#endif  // NEBULA_RT_NRD_WORDS_HLSLI
