// SPDX-License-Identifier: GPL-3.0-only
// The traced colour into the scene's target: the exposure, the display's key over it, the shoulder that keeps the hue,
// sRGB's encode. One for every pass that writes a colour the renderer puts in place of the scene's (rt_apply.hlsl, the
// opaque layer; rt_clear.hlsl, water and glass), so the two layers meet at one brightness.
#ifndef NEBULA_RT_TONE_HLSLI
#define NEBULA_RT_TONE_HLSLI

// The display key over the exposure (which shows a face square to the sun, in full sun and open sky, at its colour),
// and how much of the exposure follows the sun's height over the player's ground (0 none, 1 the ground in full sun
// always at its colour), the height held at 17.5 degrees at least: a camera exposes for the ground the player stands
// on, so a low sun (Dusty Dune's 19 degrees) does not leave the sand at half its painted brightness, and the bound
// and the shoulder keep a face square to a low sun from burning white (at most 1.8 times the key).
static const float kDisplayKey = 0.95f, kGroundExposure = 0.75f, kGroundLowest = 0.3f;
// The display curve's shoulder: a colour whose brightest channel is under kShoulder shows as it is; past it the
// brightest channel bends to 1 along an exponential (slope 1 where it starts), the colour scaled with it so its hue
// and saturation stay, and it loses a little saturation toward white as the light past white grows.
static const float kShoulder = 0.6f, kShoulderWhitening = 0.15f;

// sRGB's encode, unclamped above 1 (the wide scene keeps light past white).
float3 rt_display(float3 c) {
    c = max(c, 0.0f);
    return lerp(1.055f * pow(c, 1.0f / 2.4f) - 0.055f, c * 12.92f, step(c, 0.0031308f));
}

// Linear light into the display's range, linear out: lit sand, white stone and snow past white keep their hue and
// their texture's steps (the shoulder's slope at twice the start is still a third) and never clip.
float3 rt_shoulder(float3 c) {
    c = max(c, 0.0f);
    const float peak = max(c.r, max(c.g, c.b));
    if (peak <= kShoulder) {
        return c;
    }
    const float span = 1.0f - kShoulder;
    const float top = kShoulder + span * (1.0f - exp(-(peak - kShoulder) / span));
    const float whiten = 1.0f - 1.0f / (kShoulderWhitening * (peak - top) + 1.0f);
    return lerp(c * (top / peak), float3(top, top, top), whiten);
}

// The traced colour as the scene's target takes it, by the display key: the shoulder into the display's range, or in
// the wide scene (g_more.z bit 19) the light past white as it is.
float3 rt_tone(float3 c, float key) {
    c *= key;
    return (g_more.z & 524288u) != 0u ? rt_display(c) : rt_display(rt_shoulder(c));
}

// The exposure that shows a surface square to the sun, in full sun and open sky, at its colour (`sun` 0 where none is
// traced).
float rt_exposure(float3 sun, float3 sky) {
    return 1.0f / max(dot(sun, kLuminance) + dot(sky, kLuminance), 1e-4f);
}

// The display's key: the exposure lifted toward the one that shows the player's ground in full sun at its colour.
float rt_display_key(float3 sun, float3 sky) {
    const float up_length = length(g_up.xyz);
    const float rise = up_length > 0.5f ? max(dot(g_sun.xyz, g_up.xyz) / up_length, kGroundLowest) : 1.0f;
    const float sun_luma = dot(sun, kLuminance), sky_luma = dot(sky, kLuminance);
    return kDisplayKey * (sun_luma + sky_luma) /
           max(sun_luma * (1.0f - kGroundExposure + kGroundExposure * min(rise, 1.0f)) + sky_luma, 1e-4f);
}

#endif
