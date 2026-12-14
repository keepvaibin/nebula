// SPDX-License-Identifier: GPL-3.0-only
// The traced colour on its way to the scene's target. Every pass that writes a colour in place of the scene's comes
// through rt_tone (rt_apply.hlsl, the opaque layer; rt_clear.hlsl, water and glass), so the layers meet at one
// brightness, and the curve is the one every picture goes through (pbr/display_transform.hlsli).
//
// Where the scene's target holds light (kRtSceneLinear, the post chain of galaxy/render/pbr/hdr_post.h) the colour goes
// on untouched: exposure, bloom, the display transform and the encode are the chain's, once, after every layer. Where it
// still holds the display's values, this is the display transform at a paper white of peak 1.
#ifndef NEBULA_RT_TONE_HLSLI
#define NEBULA_RT_TONE_HLSLI

#include "../pbr/display_transform.hlsli"

// g_more.z: the scene's target holds linear light (bit 22), or the display's values with light past white kept (bit 19);
// bit 11 (2048, rt_walk.h kRtRawSignals) an outside denoiser takes the picture: DLSS Ray Reconstruction denoises and
// upscales linear HDR light alone (Streamline's DLSS-RR guide), so a frame for it writes the light untouched, as a
// linear target takes it, and the display transform runs once after it (audit 05 5.4 R1).
static const uint kRtSceneLinear = 1u << 22u, kRtSceneWide = 1u << 19u, kRtToneRaw = 1u << 11u;

// sRGB's encode, unclamped above 1.
float3 rt_display(float3 c) {
    return float3(pbr_srgb_encode1(max(c.x, 0.0f)), pbr_srgb_encode1(max(c.y, 0.0f)), pbr_srgb_encode1(max(c.z, 0.0f)));
}

// The wide target's encode: the inverse of what its last write decodes it by (post_process.hlsl FinalWriteHdr).
float3 rt_display_wide(float3 c) {
    return pow(max(c, 0.0f), 1.0f / 2.2f);
}

// Scene light to the colour the target takes.
float3 rt_tone(float3 c) {
    const float3 light = max(c, 0.0f);
    float3 shown = light;
    if ((g_more.z & (kRtSceneLinear | kRtToneRaw)) == 0u) {
        shown = (g_more.z & kRtSceneWide) != 0u ? rt_display_wide(light) : pbr_encode_sdr(pbr_display(light, 1.0f));
    }
    return shown;
}

#endif
