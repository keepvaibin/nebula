// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// From the scene's light to the display's: one operator for the traced and the enhanced picture, for every display.
//
// In: scene-linear Rec.709, 1.0 = the stage's white. Out: linear Rec.709 over paper white, 0 to `peak` (the display's peak
// over its paper white; a standard display is peak 1), and the encodings that go to the wire.
//
// The curve is Khronos PBR Neutral's (github.com/KhronosGroup/ToneMapping, PBR_Neutral, 2024): colours are shown as they are
// up to kPbrShoulder, and what is brighter rolls off along one hyperbola, by the brightest channel, all three scaled alike.
// Hue and saturation stay: lava is a deep orange however bright, and no channel is ever cut alone. Its shoulder starts where
// the stage's white, a white wall in full sun, shows at 235 of 255: white looks white, and 20 levels are left for the sun on
// water, metal and crystal. (The curve before left mid grey at once: white stood at 202 and 64 times that light at 255.)
// Its step for the reflection of a glossy face (F90) is left out: it takes 0.04 off every dark colour. Light far past white
// (kPbrBlazing) goes toward white, as film and eyes see it.
//
// A brighter display goes on where the standard one runs out: up to the stage's white both show the same light, above it
// the curve leaves with the same slope and ends at the display's own peak. Its inverse is closed, for a denoiser that takes
// light.
//
// Art is decoded with the sRGB curve once, where a texture is read (pbr_srgb_decode), and the display's signal is
// encoded once, here at the end. No 2.2 power stands anywhere in the chain.
//
// C++ compiles this file too (galaxy/render/pbr/display_transform.h): screenshots, the calibration page and the tests.
#ifndef NEBULA_PBR_DISPLAY_TRANSFORM_HLSLI
#define NEBULA_PBR_DISPLAY_TRANSFORM_HLSLI

static const float kPbrMidGrey = 0.18f;
static const float kPbrSceneMost = 64.0f;     // six stops over white: the most light a shown colour is taken back to
static const float kPbrShoulder = 0.66f;      // up to here a colour shows as it is; white at 1 - (1 - this) / 2 = 0.83: 235 of 255
static const float kPbrBlazing = 12.0f;       // the light past which a colour goes toward white
static const float kPbrWhiten = 0.03f;        // how fast
static const float kPbrHighlight = 0.35f;     // a brighter display's: how soon the light past white takes the room there is
static const float kPbrWidePeak = 8.0f;       // what a target for an HDR display holds (post_process.hlsl kHdrHeadroom brings it to the display's own)
static const float kPbrReferenceNits = 100.0f;

// ---- Curves ----

inline float pbr_srgb_encode1(float v) {
    return v <= 0.0031308f ? v * 12.92f : 1.055f * pow(v, 1.0f / 2.4f) - 0.055f;
}
inline float3 pbr_srgb_encode(float3 c) {
    return float3(pbr_srgb_encode1(saturate(c.x)), pbr_srgb_encode1(saturate(c.y)), pbr_srgb_encode1(saturate(c.z)));
}
inline float pbr_srgb_decode1(float v) {
    return v <= 0.04045f ? v / 12.92f : pow((v + 0.055f) / 1.055f, 2.4f);
}
inline float3 pbr_srgb_decode(float3 c) {
    return float3(pbr_srgb_decode1(saturate(c.x)), pbr_srgb_decode1(saturate(c.y)), pbr_srgb_decode1(saturate(c.z)));
}

// SMPTE ST 2084: cd/m2 to its code and back. The standard's n / d to the power 78.84375 has n / d close to 1, where 32
// bits lose hundredths of a ten-bit code in a dark channel beside a bright one; its logarithm is taken from
// z = (d - n) / (d + n), at most 0.09, whose four terms are whole to the last bit.
inline float pbr_pq_encode1(float nits) {
    const float y = pow(max(nits, 0.0f) / 10000.0f, 0.1593017578125f);
    const float z = 0.1640625f * (1.0f - y) / (1.8359375f + 37.5390625f * y);
    const float z2 = z * z;
    return exp(-157.6875f * z * (1.0f + z2 * (0.33333333f + z2 * (0.2f + z2 * 0.14285714f))));
}
inline float pbr_pq_decode1(float code) {
    const float p = pow(max(code, 0.0f), 1.0f / 78.84375f);
    return 10000.0f * pow(max(p - 0.8359375f, 0.0f) / (18.8515625f - 18.6875f * p), 1.0f / 0.1593017578125f);
}

// ---- Spaces ----

inline float3 pbr_rec709_to_rec2020(float3 c) {
    return float3(dot(c, float3(0.6274038959f, 0.3292830384f, 0.0433130657f)),
                  dot(c, float3(0.0690972894f, 0.9195403951f, 0.0113623156f)),
                  dot(c, float3(0.0163914389f, 0.0880133079f, 0.8955952532f)));
}
inline float3 pbr_rec2020_to_rec709(float3 c) {
    return float3(dot(c, float3(1.6604910021f, -0.5876411388f, -0.0728498633f)),
                  dot(c, float3(-0.1245504745f, 1.1328998971f, -0.0083494226f)),
                  dot(c, float3(-0.0181507634f, -0.1005788980f, 1.1187296614f)));
}

// Linear Rec.2020, 1 = reference white, to ICtCp and back; then Rec.709 the same way.
inline float3 pbr_ictcp_of_2020(float3 wide) {
    const float3 w = wide * kPbrReferenceNits;
    const float l = pbr_pq_encode1(dot(w, float3(1688.0f / 4096.0f, 2146.0f / 4096.0f, 262.0f / 4096.0f)));
    const float m = pbr_pq_encode1(dot(w, float3(683.0f / 4096.0f, 2951.0f / 4096.0f, 462.0f / 4096.0f)));
    const float s = pbr_pq_encode1(dot(w, float3(99.0f / 4096.0f, 309.0f / 4096.0f, 3688.0f / 4096.0f)));
    return float3(0.5f * l + 0.5f * m, (6610.0f * l - 13613.0f * m + 7003.0f * s) / 4096.0f,
                  (17933.0f * l - 17390.0f * m - 543.0f * s) / 4096.0f);
}
inline float3 pbr_2020_of_ictcp(float3 i) {
    const float l = pbr_pq_decode1(i.x + 0.00860904f * i.y + 0.11102963f * i.z);
    const float m = pbr_pq_decode1(i.x - 0.00860904f * i.y - 0.11102963f * i.z);
    const float s = pbr_pq_decode1(i.x + 0.56003134f * i.y - 0.32062717f * i.z);
    const float3 lms = float3(l, m, s);
    const float3 w = float3(dot(lms, float3(3.43660669f, -2.50645212f, 0.06984542f)), dot(lms, float3(-0.79132956f, 1.98360045f, -0.19227090f)),
                            dot(lms, float3(-0.02594990f, -0.09891371f, 1.12486361f)));
    return w / kPbrReferenceNits;
}
inline float3 pbr_to_ictcp(float3 c) {
    return pbr_ictcp_of_2020(pbr_rec709_to_rec2020(c));
}
inline float3 pbr_from_ictcp(float3 i) {
    return pbr_rec2020_to_rec709(pbr_2020_of_ictcp(i));
}

// ---- The operator ----

// The brightest channel's curve, scene to display over paper white: the identity to kPbrShoulder, a hyperbola to 1 above it.
// `peak` over 1: the same up to white; past it one that leaves white with the same slope, a quarter, and ends at `peak`.
inline float pbr_shoulder(float x, float peak) {
    if (x <= kPbrShoulder) {
        return x;
    }
    const float room = 1.0f - kPbrShoulder;
    if (x <= 1.0f || peak <= 1.0f) {
        return 1.0f - room * room / (x - kPbrShoulder + room);
    }
    const float white = 1.0f - 0.5f * room, left = peak - white;
    const float past = x - 1.0f, u = 0.25f / left * past * (1.0f + kPbrHighlight * past);
    return white + left * u / (1.0f + u);
}

// The curve back: the scene's light for a display's, kPbrSceneMost at the peak and past it.
inline float pbr_shoulder_inverse(float y, float peak) {
    if (y <= kPbrShoulder) {
        return y;
    }
    const float room = 1.0f - kPbrShoulder, white = 1.0f - 0.5f * room;
    if (y <= white || peak <= 1.0f) {
        return min(room * room / max(1.0f - y, 1e-6f) + kPbrShoulder - room, kPbrSceneMost);
    }
    const float left = peak - white, r = (y - white) / left;
    const float c = 4.0f * left * r / max(1.0f - r, 1e-6f);
    return min(1.0f + 2.0f * c / (1.0f + sqrt(1.0f + 4.0f * kPbrHighlight * c)), kPbrSceneMost);
}

// How much of its colour a light keeps: all of it up to kPbrBlazing times white.
inline float pbr_colour_kept(float x) {
    return 1.0f / (1.0f + kPbrWhiten * max(x - kPbrBlazing, 0.0f));
}

// A colour brought into the display's box toward the grey of its own intensity.
inline float3 pbr_fit(float3 c, float grey, float peak) {
    const float high = max(max(c.x, c.y), c.z);
    const float low = min(min(c.x, c.y), c.z);
    float keep = 1.0f;
    if (high > peak) {
        keep = min(keep, (peak - grey) / max(high - grey, 1e-6f));
    }
    if (low < 0.0f) {
        keep = min(keep, grey / max(grey - low, 1e-6f));
    }
    const float3 g = float3(grey, grey, grey);
    return g + (c - g) * saturate(keep);
}

// The scene's colour as the display shows it: linear Rec.709 over paper white, 0 to `peak`.
inline float3 pbr_display(float3 scene, float peak) {
    const float3 c = max(scene, float3(0.0f, 0.0f, 0.0f));
    const float most = max(max(c.x, c.y), c.z);
    if (most <= kPbrShoulder) {
        return c;
    }
    const float y = pbr_shoulder(most, peak), kept = pbr_colour_kept(most);
    return lerp(float3(y, y, y), c * (y / most), kept);
}
// The scene's colour a display's was: pbr_display's inverse. A colour deeper than any light that bright keeps (a pure red at the
// peak, drawn by the raster) is taken for the brightest light that shows as deep a colour.
inline float3 pbr_display_inverse(float3 shown, float peak) {
    const float3 c = max(shown, float3(0.0f, 0.0f, 0.0f));
    const float y = max(max(c.x, c.y), c.z);
    if (y <= kPbrShoulder) {
        return c;
    }
    const float pale = min(min(c.x, c.y), c.z) / y;
    const float deepest = kPbrBlazing + pale / max(kPbrWhiten * (1.0f - pale), 1e-6f);
    const float most = min(pbr_shoulder_inverse(y, peak), deepest), kept = pbr_colour_kept(most);
    const float3 hue = (c * (1.0f / y) - float3(1.0f - kept, 1.0f - kept, 1.0f - kept)) / kept;
    return max(hue, float3(0.0f, 0.0f, 0.0f)) * most;
}
// Light in Rec.2020: what lies outside Rec.709 gives up saturation at its own luminance until it fits, before the curve.
inline float3 pbr_display_2020(float3 scene, float peak) {
    const float3 w = max(scene, float3(0.0f, 0.0f, 0.0f));
    const float grey = dot(w, float3(0.2627002120f, 0.6779980715f, 0.0593017165f));
    return pbr_display(pbr_fit(pbr_rec2020_to_rec709(w), grey, 3.0e38f), peak);
}

// ---- Through a denoiser that takes the scene's light ----
//
// A picture denoised and upscaled as light (DLSS Ray Reconstruction) holds the tracer's light and what the raster drew over
// it or beside it in the display's values: the sky, effects, overlays. Both lie in the target in the display's encoding (a
// half float target), so every blend is the one the display's picture makes; pbr_scene_2020 gives the light of either back.
// A standard display's code ends at 1, whose last steps in a half float are far apart in light: a noisy pixel, twenty times too
// bright one frame in twenty, came back a third off. So the tracer writes light past kPbrOpenFrom a tenth over that code for
// each doubling (pbr_encode_open); what the raster draws ends at 1, a light a little over kPbrOpenFrom and under kPbrBlazing, so
// its deepest colours stay. Light is carried in Rec.2020.
static const float kPbrOpenFrom = 11.0f, kPbrOpenStep = 0.1f;
inline float pbr_open_code() {
    return pbr_srgb_encode1(pbr_shoulder(kPbrOpenFrom, 1.0f));
}
// Light as a standard display's target takes it where such a denoiser follows: the display's code, going on past 1.
inline float3 pbr_encode_open(float3 scene) {
    const float3 c = max(scene, float3(0.0f, 0.0f, 0.0f));
    const float most = max(max(c.x, c.y), c.z), over = max(most / kPbrOpenFrom, 1.0f);
    return pbr_srgb_encode(pbr_display(c / over, 1.0f)) * (1.0f + kPbrOpenStep * log2(over));
}

// The target's colour as the light that shows so: linear Rec.2020, 1 = the stage's white.
inline float3 pbr_scene_2020(float3 code, float peak) {
    const float past = peak > 1.0f ? 1.0f : max(max(max(code.x, code.y), code.z) / pbr_open_code(), 1.0f);
    const float3 light = pbr_display_inverse(pbr_srgb_decode(code / past), peak) * exp2((past - 1.0f) / kPbrOpenStep);
    return max(pbr_rec709_to_rec2020(light), float3(0.0f, 0.0f, 0.0f));
}

// ---- The wire ----

// A standard display's code, 0 to 1.
inline float3 pbr_encode_sdr(float3 display) {
    return pbr_srgb_encode(display);
}
// HDR10: Rec.2020 and ST 2084, paper white at `paper` cd/m2.
inline float3 pbr_encode_pq(float3 display, float paper) {
    const float3 w = max(pbr_rec709_to_rec2020(display), float3(0.0f, 0.0f, 0.0f)) * paper;
    return float3(pbr_pq_encode1(w.x), pbr_pq_encode1(w.y), pbr_pq_encode1(w.z));
}
// Windows' linear float output: 1.0 is 80 cd/m2.
inline float3 pbr_encode_scrgb(float3 display, float paper) {
    return display * (paper / 80.0f);
}

#endif
