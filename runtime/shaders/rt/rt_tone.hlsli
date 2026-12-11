// SPDX-License-Identifier: GPL-3.0-only
// The traced colour into the scene's target: the display's key, the shoulder that keeps the hue, sRGB's encode. One
// for every pass that writes a colour the renderer puts in place of the scene's (rt_apply.hlsl, the opaque layer;
// rt_clear.hlsl, water and glass), so the two layers meet at one brightness.
//
// No exposure: the stage's light is the raster's own in linear light (rt_glue.cpp: the sun lin(sat(A + K)) - lin(A),
// the sky lin(A)), so a white face square to the sun under open sky shows what the game shows it, and a dark stage
// (Ghostly's, a night's, a cave's) stays as dark against a day's as the game made it. A camera that metered each stage
// to the same grey would lift a dim key to daylight (the old 1 / (sun + sky)) and a low sun to a high one's.
#ifndef NEBULA_RT_TONE_HLSLI
#define NEBULA_RT_TONE_HLSLI

// The display's key: a white face in full light a little under white, so the shoulder has room for a highlight.
static const float kDisplayKey = 0.95f;
// The display curve's shoulder, a filmic one that keeps the hue (as AgX's and ACES's hue-preserving forms do): a
// colour whose brightest channel is under kShoulder (linear; 0.906 encoded) shows as it is, midtones and saturated
// colours untouched; past it the brightest channel rolls toward white along Reinhard's extended curve over its excess
// (slope 1 where it starts, white kFilmWhite spans past it: 8.8 x linear white, some three stops of highlight), the
// colour scaled with it so its hue and saturation stay. Only light past white loses saturation toward white, as a
// film's highlights do, slowly (kShoulderWhitening per unit past white). The light reaches it unclamped
// (rt_apply.hlsl), the path-traced reference's too (it is composited by the same pass).
static const float kShoulder = 0.8f, kShoulderWhitening = 0.15f, kFilmWhite = 40.0f;

// sRGB's encode, unclamped above 1 (the wide scene keeps light past white).
float3 rt_display(float3 c) {
    c = max(c, 0.0f);
    return lerp(1.055f * pow(c, 1.0f / 2.4f) - 0.055f, c * 12.92f, step(c, 0.0031308f));
}

// The wide scene's encode (HDR output, g_more.z bit 19): the inverse of the 2.2 power its last write decodes the scene
// by (post_process.hlsl FinalWriteHdr), unclamped above 1. By sRGB's encode the traced shade a 2.2 power then decoded
// read 0.27 of its light near black (linear 0.003): HDR10's shadows crushed where the raster's are not (C15).
float3 rt_display_wide(float3 c) {
    return pow(max(c, 0.0f), 1.0f / 2.2f);
}

// Linear light into the display's range, linear out: lit sand, white stone and snow past white keep their hue and
// their texture's steps and never clip.
float3 rt_shoulder(float3 c) {
    c = max(c, 0.0f);
    const float peak = max(c.r, max(c.g, c.b));
    if (peak <= kShoulder) {
        return c;
    }
    const float span = 1.0f - kShoulder;
    const float excess = (peak - kShoulder) / span;
    const float top = min(kShoulder + span * excess * (1.0f + excess / (kFilmWhite * kFilmWhite)) / (1.0f + excess), 1.0f);
    const float whiten = 1.0f - 1.0f / (kShoulderWhitening * max(peak - 1.0f, 0.0f) + 1.0f);
    return lerp(c * (top / peak), float3(top, top, top), whiten);
}

// The traced colour (linear light) as the scene's target takes it, by the display's key: the shoulder into the
// display's range, or in the wide scene (g_more.z bit 19) the light past white as it is.
float3 rt_tone(float3 c) {
    c *= kDisplayKey;
    return (g_more.z & 524288u) != 0u ? rt_display_wide(c) : rt_display(rt_shoulder(c));
}

#endif
