// SPDX-License-Identifier: GPL-3.0-only
// The picture's last steps, the same for the traced scene and the enhanced one (hdr_core.hlsli has the arithmetic).
//
// Two programs. `tone`, after the bloom: the lens's flare, the exposure, the grade and the display's curve, out as the
// perceptual signal that rcas_sharpen.hlsl takes. `finish`, after that: the interface at paper white, the display's own
// signal, and blue noise before its whole steps.
#include "hdr_core.hlsli"

#ifdef __spirv__
#define PBR_RGBA16F [[vk::image_format("rgba16f")]]
#define PBR_ANY [[vk::image_format("unknown")]]
#else
#define PBR_RGBA16F
#define PBR_ANY
#endif

ConstantBuffer<PostFrame> frame_ : register(b0);
Texture2D<float4> picture_ : register(t0);   // tone: the light with its bloom; finish: the sharpened signal
StructuredBuffer<PostEye> eye_ : register(t1);
Texture2D<float4> interface_ : register(t2); // premultiplied, sRGB's codes as they are
Texture2D<float> noise_ : register(t3);      // blue_noise_tile
PBR_RGBA16F RWTexture2D<float4> signal_ : register(u0);
PBR_ANY RWTexture2D<float4> out_ : register(u1);

[numthreads(8, 8, 1)]
void tone(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size)) {
        const float2 p = (float2(id.xy) + 0.5f) / float2(frame_.size) * 2.0f - 1.0f;
        const float3 d = normalize(float3(p.x * frame_.half_view.x, -p.y * frame_.half_view.y, -1.0f));
        const PostEye eye = eye_[0];
        const float4 scene = picture_.Load(int3(id.xy, 0));
        const float3 light = all(isfinite(scene.rgb)) ? max(scene.rgb, 0.0f) : float3(0.0f, 0.0f, 0.0f);
        signal_[id.xy] = float4(post_tone(frame_, eye, light, flare_light(frame_, d, eye.sun_seen)), scene.a);
    }
}

// Two tiles' values at a pixel for each channel, moved from frame to frame by the golden ratio's share.
float3 noise(uint2 at, uint which) {
    uint width, height;
    noise_.GetDimensions(width, height);
    const uint2 tile = uint2(width, height);
    const float3 v = float3(noise_.Load(int3((at + uint2(which * 37u, which * 17u)) % tile, 0)), noise_.Load(int3((at + uint2(11u + which * 5u, 23u)) % tile, 0)),
                            noise_.Load(int3((at + uint2(29u, 7u + which * 13u)) % tile, 0)));
    return frac(v + float(frame_.number & 63u) * 0.61803399f + float(which) * 0.5f);
}

[numthreads(8, 8, 1)]
void finish(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size)) {
        const float4 art = interface_.Load(int3(id.xy, 0));
        const float4 picture = picture_.Load(int3(id.xy, 0));
        const float3 whole = post_interface(frame_, picture.rgb, art.rgb, art.a);
        out_[id.xy] = float4(post_round(frame_, whole, noise(id.xy, 0u), noise(id.xy, 1u)), 1.0f);
    }
}
