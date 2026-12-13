// SPDX-License-Identifier: GPL-3.0-only
// From the scene's light to the display's: one operator for the traced and the enhanced picture, for every display.
//
// In: scene-linear Rec.709 after exposure, 1.0 = reference white (100 cd/m2). Out: linear Rec.709 over paper white, 0 to
// `peak` (the display's peak over its paper white; a standard display is peak 1), and the encodings that go to the wire.
//
// The intensity is compressed in ICtCp (BT.2100), where equal steps look equal and hue stays when the intensity moves.
// Up to mid grey the operator is the identity, whatever the display: a standard and an HDR display show the same shade
// there, to the code. Above it the curve leaves mid grey with slope 1 and reaches the peak at kPbrSceneMost. A colour
// the display cannot hold gives up saturation until it fits and never clips one channel alone: lava goes to white on a
// standard display and stays orange longer on a bright one.
//
// Art is decoded with the sRGB curve once, where a texture is read (pbr_srgb_decode), and the display's signal is
// encoded once, here at the end. No 2.2 power stands anywhere in the chain.
//
// C++ compiles this file too (galaxy/render/pbr/display_transform.h): screenshots, the calibration page and the tests.
#ifndef NEBULA_PBR_DISPLAY_TRANSFORM_HLSLI
#define NEBULA_PBR_DISPLAY_TRANSFORM_HLSLI

static const float kPbrMidGrey = 0.18f;
static const float kPbrSceneMost = 64.0f;     // six stops over reference white: the peak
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

// Linear Rec.709, 1 = reference white, to ICtCp and back.
inline float3 pbr_to_ictcp(float3 c) {
    const float3 w = pbr_rec709_to_rec2020(c) * kPbrReferenceNits;
    const float l = pbr_pq_encode1(dot(w, float3(1688.0f / 4096.0f, 2146.0f / 4096.0f, 262.0f / 4096.0f)));
    const float m = pbr_pq_encode1(dot(w, float3(683.0f / 4096.0f, 2951.0f / 4096.0f, 462.0f / 4096.0f)));
    const float s = pbr_pq_encode1(dot(w, float3(99.0f / 4096.0f, 309.0f / 4096.0f, 3688.0f / 4096.0f)));
    return float3(0.5f * l + 0.5f * m, (6610.0f * l - 13613.0f * m + 7003.0f * s) / 4096.0f,
                  (17933.0f * l - 17390.0f * m - 543.0f * s) / 4096.0f);
}
inline float3 pbr_from_ictcp(float3 i) {
    const float l = pbr_pq_decode1(i.x + 0.00860904f * i.y + 0.11102963f * i.z);
    const float m = pbr_pq_decode1(i.x - 0.00860904f * i.y - 0.11102963f * i.z);
    const float s = pbr_pq_decode1(i.x + 0.56003134f * i.y - 0.32062717f * i.z);
    const float3 lms = float3(l, m, s);
    const float3 w = float3(dot(lms, float3(3.43660669f, -2.50645212f, 0.06984542f)), dot(lms, float3(-0.79132956f, 1.98360045f, -0.19227090f)),
                            dot(lms, float3(-0.02594990f, -0.09891371f, 1.12486361f)));
    return pbr_rec2020_to_rec709(w / kPbrReferenceNits);
}

// ---- The operator ----

// The intensity's curve, scene over reference white to display over paper white: the identity to mid grey, then a
// shoulder that meets it with slope 1 and stands at `peak` at kPbrSceneMost (Reinhard's extended curve over what is
// left above mid grey).
inline float pbr_shoulder(float x, float peak) {
    if (x <= kPbrMidGrey) {
        return x;
    }
    const float room = peak - kPbrMidGrey;
    const float u = (min(x, kPbrSceneMost) - kPbrMidGrey) / room;
    const float most = (kPbrSceneMost - kPbrMidGrey) / room;
    return kPbrMidGrey + room * (u * (1.0f + u / (most * most)) / (1.0f + u));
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
    const float3 seen = pbr_to_ictcp(c);
    const float x = pbr_pq_decode1(seen.x) / kPbrReferenceNits;
    if (x <= kPbrMidGrey) {
        return pbr_fit(c, x, peak);
    }
    const float y = pbr_shoulder(x, peak);
    const float i = pbr_pq_encode1(y * kPbrReferenceNits);
    // Saturation falls with the intensity that was taken off.
    const float keep = i / max(seen.x, 1e-6f);
    return pbr_fit(pbr_from_ictcp(float3(i, seen.y * keep, seen.z * keep)), y, peak);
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
