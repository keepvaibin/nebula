// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The unified denoiser's third pass: how sure the memories still are of the light there is (rt_history.hlsli rt_sure), a texel a block of 3 x 3 pixels, for each of
// the two signals. The samples traced again (rt_denoise_gradient.hlsl) are added up over five by five blocks with their signs, as A-SVGF filters its gradients:
// a sample is one ray, and tells of one lamp and one thing about. The pass over time reads the answer between the blocks and remembers for as long as it says.
// Once the light stands again it comes back over kRtSureFrames, as long as the shortest memory needs to have let the old light go.
// Pass constants: g_pass.w bit 0 the frame before's answer is there, bit 1 this frame's gradients are.
#include "rt_denoise_common.hlsli"

Texture2D<float4> g_gradient : register(t9);
Texture2D<float2> g_sure_before : register(t10);
Texture2D<float4> g_motion : register(t11);
SamplerState g_linear : register(s0);
RT_FORMAT(rg16f) RWTexture2D<float2> g_sure : register(u0);  // 1: whole, 0: not at all; x the diffuse, y the specular

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height, wide, high;
    g_sure.GetDimensions(width, height);
    g_motion.GetDimensions(wide, high);
    if (id.x < width && id.y < height) {
        float2 sure = float2(1.0f, 1.0f);
        const float rate = rt_history_scale();
        [branch] if ((g_pass.w & 2u) != 0u) {
            float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
            float weight = 0.0f;
            [unroll] for (int y = -2; y <= 2; ++y) {
                [unroll] for (int x = -2; x <= 2; ++x) {
                    const int2 at = int2(id.xy) + int2(x, y);
                    if (all(at >= 0) && all(at < int2(width, height))) {
                        const float w = exp(-0.25f * float(x * x + y * y));
                        sum += g_gradient.Load(int3(at, 0)) * w;
                        weight += w;
                    }
                }
            }
            sum /= max(weight, 1e-6f);
            sure = float2(rt_sure(sum.x, sum.y, rate), rt_sure(sum.z, sum.w, rate));
        }
        [branch] if ((g_pass.w & 1u) != 0u && g_kept.z != 0u) {
            const float4 motion = g_motion.Load(int3(min(int2(id.xy) * 3 + 1, int2(wide, high) - 1), 0));
            const float2 stood = (float2(id.xy) * 3.0f + 1.5f + (motion.z > 0.0f ? motion.xy : float2(0.0f, 0.0f))) / (3.0f * float2(width, height));
            const float2 before = g_sure_before.SampleLevel(g_linear, stood, 0.0f);
            sure = min(sure, saturate(before + 1.0f / rt_lasts(kRtSureFrames, rate)));
        }
        g_sure[id.xy] = rt_finite(sure);
    }
}
