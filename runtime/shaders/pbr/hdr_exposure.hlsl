// SPDX-License-Identifier: GPL-3.0-only
// What the eye settles to: a histogram of the scene's luminances by their logarithm, then one step of the eye toward the
// mean of its middle, held to the stage's range and started anew at a cut (hdr_core.hlsli eye_settle). The second program
// also sees how much of the sun's disc stands clear, for the flare.
//
// Two programs: `histogram` over the light before the upscale, `settle` once.
#include "hdr_core.hlsli"

ConstantBuffer<PostFrame> frame_ : register(b0);
Texture2D<float4> scene_ : register(t0);
Texture2D<float> depth_ : register(t1);
RWStructuredBuffer<uint> bins_ : register(u0);
RWStructuredBuffer<PostEye> eye_ : register(u1);

// A group counts its own pixels first: a picture's pixels fall into a few bins, and eight million of them adding to the same
// few words wait for each other.
groupshared uint g_own[kEyeBins];

[numthreads(16, 16, 1)]
void histogram(uint3 id : SV_DispatchThreadID, uint at : SV_GroupIndex) {
    g_own[at] = 0u;  // as many threads as bins
    GroupMemoryBarrierWithGroupSync();
    if (all(id.xy < frame_.scene_size)) {
        const float3 c = scene_.Load(int3(id.xy, 0)).rgb;
        const float nits = all(isfinite(c)) ? pbr_luminance(max(c, 0.0f)) * kPbrReferenceNits : 0.0f;
        InterlockedAdd(g_own[eye_bin(nits)], 1u);
    }
    GroupMemoryBarrierWithGroupSync();
    if (g_own[at] != 0u) {
        InterlockedAdd(bins_[at], g_own[at]);
    }
}

// The share of the sun's disc that nothing stands before and that the lens takes.
float sun_seen() {
    const float3 toward = frame_.sun_toward;
    const float3 across = normalize(cross(toward, abs(toward.y) < 0.9f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f)));
    const float3 up = cross(across, toward);
    float open = 0.0f;
    for (uint n = 0u; n < 16u; ++n) {
        const float2 s = sun_sample(n) * frame_.sun_radius;
        const float2 at = flare_place(normalize(toward + across * s.x + up * s.y)) / frame_.half_view;
        const float2 uv = float2(0.5f + 0.5f * at.x, 0.5f - 0.5f * at.y);
        // A place just outside the picture is as open as the picture's edge beside it.
        const int2 pixel = clamp(int2(uv * float2(frame_.scene_size)), int2(0, 0), int2(frame_.scene_size) - 1);
        open += depth_.Load(int3(pixel, 0)) == frame_.far_depth ? 1.0f / 16.0f : 0.0f;
    }
    return open * flare_edge(frame_);
}

[numthreads(1, 1, 1)]
void settle() {
    float all_ = 0.0f;
    for (uint n = 0u; n < kEyeBins; ++n) {
        all_ += float(bins_[n]);
    }
    float before = 0.0f, counted = 0.0f, sum = 0.0f;
    for (uint k = 0u; k < kEyeBins; ++k) {
        const float count = float(bins_[k]);
        const float part = eye_counted(before, count, all_);
        sum += part * eye_bin_middle(k);
        counted += part;
        before += count;
        bins_[k] = 0u;  // for the next frame
    }
    eye_[0] = eye_settle(eye_[0], frame_, counted > 0.0f ? sum / counted : log2(frame_.white_low * kPbrMidGrey), sun_seen());
}
