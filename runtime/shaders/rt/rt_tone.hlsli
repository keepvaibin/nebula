// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The traced colour on its way to the scene's target. Every pass that writes a colour in place of the scene's comes
// through rt_tone (rt_apply.hlsl, the opaque layer; rt_clear.hlsl, water and glass), so the layers meet at one
// brightness, and the curve is the one every picture goes through (pbr/display_transform.hlsli).
//
// Where the scene's target holds light (kRtSceneLinear, the post chain of galaxy/render/pbr/hdr_post.h) the colour goes
// on untouched: exposure, bloom, the display transform and the encode are the chain's, once, after every layer. Where it
// still holds the display's values, this is the display transform: one encoding for the traced picture, the raster's sky and
// everything blended over them, whichever denoiser takes the picture after. A standard display's target ends at white, an
// HDR display's at kPbrWidePeak times paper white; up to the stage's white both hold the same light.
#ifndef NEBULA_RT_TONE_HLSLI
#define NEBULA_RT_TONE_HLSLI

#include "../pbr/display_transform.hlsli"

// g_more.z: the scene's target holds linear light (bit 22), or the display's values with light past white kept (bit 19); an
// outside denoiser takes the signals as traced (bit 11, rt_walk.h kRtRawSignals).
// Where an outside denoiser takes the picture as light (DLSS Ray Reconstruction), rt_light_boundary.hlsl turns the target
// back into light, the sky's with it, right before the denoiser, and shows it once right after.
static const uint kRtSceneLinear = 1u << 22u, kRtSceneWide = 1u << 19u, kRtToneOpen = 1u << 11u;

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
    if ((g_more.z & kRtSceneLinear) != 0u) {
        return light;
    }
    if ((g_more.z & kRtSceneWide) != 0u) {
        return rt_display_wide(pbr_display(light, kPbrWidePeak));
    }
    return (g_more.z & kRtToneOpen) != 0u ? pbr_encode_open(light) : pbr_encode_sdr(pbr_display(light, 1.0f));
}

#endif
