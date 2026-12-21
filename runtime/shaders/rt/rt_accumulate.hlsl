// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The reference picture's mean (--diagnostics rt-reference, core/rt_walk.cpp): the sun pass's raw visibility, run again
// with the next sample of its sequence, added into a running mean with no filter, so the frame's factor is the same model
// as the real-time passes' at 1024 samples a pixel. g_pass.y: the samples already in the mean (0: it starts here, and the
// mean before is not read).
#include "rt_common.hlsli"

Texture2D<float4> g_raw : register(t9);          // rt_sun.hlsl's V, this sample
Texture2D<float4> g_mean_before : register(t10);  // rgb the mean so far, a its samples
RT_FORMAT(rgba32f) RWTexture2D<float4> g_mean : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_mean.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int3 pixel = int3(id.xy, 0);
    const float count = float(g_pass.y);
    const float3 raw = g_raw.Load(pixel).rgb;
    const float3 before = count > 0.0f ? g_mean_before.Load(pixel).rgb : float3(0.0f, 0.0f, 0.0f);
    g_mean[id.xy] = rt_finite(float4((before * count + raw) / (count + 1.0f), count + 1.0f));
}
