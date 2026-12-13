// SPDX-License-Identifier: GPL-3.0-only
// Sharpening after the display's curve and before the interface (hdr_core.hlsli rcas_sharpen), by how much the picture
// was enlarged. It works on the perceptual signal and never leaves what a pixel and its four neighbours hold.
#include "hdr_core.hlsli"

#ifdef __spirv__
#define PBR_RGBA16F [[vk::image_format("rgba16f")]]
#else
#define PBR_RGBA16F
#endif

ConstantBuffer<PostFrame> frame_ : register(b0);
Texture2D<float4> picture_ : register(t0);
PBR_RGBA16F RWTexture2D<float4> signal_ : register(u0);

float3 at(int2 p) {
    return picture_.Load(int3(clamp(p, int2(0, 0), int2(frame_.size) - 1), 0)).rgb;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size)) {
        const int2 p = int2(id.xy);
        const float4 here = picture_.Load(int3(p, 0));
        const float3 sharp = rcas_sharpen(at(p - int2(0, 1)), at(p - int2(1, 0)), here.rgb, at(p + int2(1, 0)), at(p + int2(0, 1)), frame_.sharpen);
        signal_[id.xy] = float4(sharp, here.a);
    }
}
