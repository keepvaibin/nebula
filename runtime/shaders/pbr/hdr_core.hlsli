// SPDX-License-Identifier: GPL-3.0-only
// The arithmetic of the picture's last steps, from the scene's light to the display's codes, one text for the shaders
// (hdr_exposure, hdr_post_composite, rcas_sharpen) and for C++ (galaxy/render/pbr/hdr_post.h): what the eye settles to,
// the lens's flare, the sharpening, the interface at paper white and the rounding to the display's steps. The bloom is
// bloom_core.hlsli's and the display's curve display_transform.hlsli's.
//
// Nothing here knows which renderer made the light: the traced picture and the enhanced one take the same numbers.
#ifndef NEBULA_PBR_HDR_CORE_HLSLI
#define NEBULA_PBR_HDR_CORE_HLSLI

#include "display_transform.hlsli"
#include "surface_closure.hlsli"

// ---- What every pass of a frame is given.
struct PostFrame {
    uint2 size;            // the picture's pixels
    uint2 scene_size;      // the light's, before the upscale
    float seconds;         // since the frame before
    uint shot;             // the camera's shot: another number is a cut
    float white_low;       // the stage's range of what the eye takes as white, cd/m2 (Celestial::exposure_low, _high)
    float white_high;
    float3 sun_toward;     // StageLight::sun().toward in the eye's space: x right, y up, the look down -z
    float sun_radius;      // radians; 0: the stage has no disc
    float3 sun_light;      // its illuminance over 100 lux
    float flare;           // the share of the light that the lens scatters
    float2 half_view;      // the view's half size at a distance of one
    float far_depth;       // the depth buffer's value where nothing was drawn
    float sharpen;         // 0 to 1 (rcas_strength)
    float paper;           // cd/m2 of paper white
    float headroom;        // the display's peak over it; 1 for a standard display
    uint signal;           // 0 sRGB, 1 PQ, 2 scRGB (DisplaySignal)
    float steps;           // the output's whole steps a channel (255, 1023); 0: floats, not rounded
    float3 grade_slope;    // the grade, by channel, on the light over white: (v slope + offset) ^ power
    float grade_saturation;
    float3 grade_offset;
    uint number;           // the frame's, for the noise's place
    float3 grade_power;
    float own_exposure;    // a factor of the player's or a script's on the light, 1 for none
};

// What the eye has settled to, kept from frame to frame.
struct PostEye {
    float white;           // cd/m2 that it takes as white; 0: it has seen nothing yet
    float exposure;        // what the scene's light (1 = 100 cd/m2) is times
    float sun_seen;        // how much of the sun's disc it sees, 0 to 1
    uint shot;
};

// ---- Exposure. The luminances of the light lie in 256 steps of a tenth of a stop from 2^-10 to 2^15 cd/m2; what is
// darker is in the first. The eye settles to the mean, by the logarithm, of the pixels between the two shares below, so
// that neither a black sky nor one hot lamp moves it, and takes 1 / kPbrMidGrey of that mean as white.
static const uint kEyeBins = 256u;
static const float kEyeDarkest = -10.0f;       // log2 cd/m2
static const float kEyeStopsABin = 0.1f;
static const float kEyeShareLow = 0.40f;
static const float kEyeShareHigh = 0.95f;
static const float kEyeBrightens = 1.5f;       // seconds in which nine tenths of the way to a darker scene are gone
static const float kEyeDims = 0.7f;            // and to a brighter one
static const float kEyeSunSeconds = 0.08f;     // and of what it sees of the sun

inline uint eye_bin(float nits) {
    const float at = (log2(max(nits, 1e-9f)) - kEyeDarkest) / kEyeStopsABin;
    return uint(min(max(at, 0.0f), float(kEyeBins) - 1.0f));
}
// The middle of a bin, log2 cd/m2.
inline float eye_bin_middle(uint bin) {
    return kEyeDarkest + (float(bin) + 0.5f) * kEyeStopsABin;
}
// How many of a bin's pixels lie between the two shares, `before` of `all` being darker.
inline float eye_counted(float before, float count, float all) {
    return max(min(before + count, kEyeShareHigh * all) - max(before, kEyeShareLow * all), 0.0f);
}
// The share of the way that is left after `seconds`, nine tenths being gone after `whole`.
inline float eye_left(float seconds, float whole) {
    return exp(-2.302585f * max(seconds, 0.0f) / whole);
}
// The eye after a frame whose metered mean is 2^`mean` cd/m2 and that shows `sun_seen` of the sun's disc.
inline PostEye eye_settle(PostEye last, PostFrame f, float mean, float sun_seen) {
    const float target = min(max(exp2(mean) / kPbrMidGrey, f.white_low), f.white_high);
    const bool cut = last.shot != f.shot || !(last.white > 0.0f);
    const float from = log2(cut ? target : last.white);
    const float to = log2(target);
    PostEye o;
    o.white = cut ? target : exp2(lerp(to, from, eye_left(f.seconds, to < from ? kEyeBrightens : kEyeDims)));
    o.exposure = kPbrReferenceNits / o.white * f.own_exposure;
    o.sun_seen = cut ? sun_seen : lerp(sun_seen, last.sun_seen, eye_left(f.seconds, kEyeSunSeconds));
    o.shot = f.shot;
    return o;
}

// ---- The flare. A lens sends a small share of a bright body's light astray: most of it into a veil about the body that
// falls as one over the square of the angle (the CIE's law of glare), drawn into spikes by the straight edges of its
// aperture, and some, twice turned back between two faces, into ghosts of the aperture on the line through the middle.
// Every part is an illuminance spread over a solid angle, so it grows with the sun's light and nothing else, and its
// place comes from `sun_toward` alone: the way of the light on the ground.
static const float kFlareCore = 0.012f;        // radians within which the veil is even
static const float kFlareReach = 1.2f;         // and at which it ends
static const uint kFlareGhosts = 5u;

// A direction of the eye's space on the picture, the view's half height as 1.
inline float2 flare_place(float3 d) {
    const float over = 1.0f / max(-d.z, 1e-4f);
    return float2(d.x * over, d.y * over);
}
// One ghost: its place along the line from the sun through the middle (1 at the sun), its radius and its share of the
// light, in the view's half height and a ten-thousandth.
inline float3 flare_ghost(uint n) {
    return n == 0u ? float3(0.55f, 0.030f, 1.2f) : n == 1u ? float3(0.28f, 0.055f, 2.0f) : n == 2u ? float3(-0.22f, 0.020f, 0.8f)
         : n == 3u ? float3(-0.52f, 0.110f, 3.0f) : float3(-1.05f, 0.180f, 4.5f);
}
// The coatings' tints, each one's brightest channel 1.
inline float3 flare_tint(uint n) {
    return n == 0u ? float3(1.0f, 0.78f, 0.46f) : n == 1u ? float3(0.45f, 1.0f, 0.62f) : n == 2u ? float3(0.62f, 0.72f, 1.0f)
         : n == 3u ? float3(0.36f, 0.62f, 1.0f) : float3(0.82f, 0.50f, 1.0f);
}
// The veil for an illuminance of 1 at the square of an angle, spread so that the whole of it is `share`.
inline float flare_veil(float angle2, float share) {
    const float core2 = kFlareCore * kFlareCore, reach2 = kFlareReach * kFlareReach;
    const float whole = kPbrPi * log2(1.0f + reach2 / core2) * 0.6931472f;
    const float inside = saturate((reach2 - angle2) / (0.2f * reach2));
    return share * inside / (whole * (angle2 + core2));
}
// Six spikes about the sun: `along` a unit way from it on the picture. Their mean round the sun is 1.
inline float flare_spikes(float2 along) {
    const float c = along.x;
    const float c3 = abs(4.0f * c * c * c - 3.0f * c);  // the cosine of three times the angle
    const float narrow = pow(min(c3, 1.0f), 64.0f) * 10.04f;
    return lerp(1.0f, narrow, 0.3f);
}
// The flare's light at a pixel's direction `d` (unit, the eye's space) where `seen` of the sun is seen.
inline float3 flare_light(PostFrame f, float3 d, float seen) {
    const float3 off = d - f.sun_toward;
    const float angle2 = dot(off, off);
    const float2 sun = flare_place(f.sun_toward), here = flare_place(d);
    const float2 way = here - sun;
    const float length2 = dot(way, way);
    const float2 along = length2 > 1e-10f ? way * (1.0f / sqrt(max(length2, 1e-10f))) : float2(1.0f, 0.0f);
    // The spikes grow out of the veil's middle and are never brighter than it.
    const float out_ = saturate((sqrt(angle2) - f.sun_radius) / (3.0f * kFlareCore));
    const float veil = flare_veil(angle2, f.flare) * lerp(1.0f, flare_spikes(along), out_);
    float3 ghosts = float3(0.0f, 0.0f, 0.0f);
    for (uint n = 0u; n < kFlareGhosts; ++n) {
        const float3 ghost = flare_ghost(n);
        const float radius = ghost.y * f.half_view.y;
        const float2 to = here - sun * ghost.x;
        const float away = sqrt(dot(to, to)) / radius;
        const float shape = saturate((1.0f - away) * 8.0f) * (0.7f + 0.3f * min(away * away, 1.0f));  // a little brighter at its rim
        ghosts = ghosts + flare_tint(n) * (shape * ghost.z * 1e-4f / (kPbrPi * radius * radius));
    }
    const float ahead = f.sun_toward.z < 0.0f && f.sun_radius > 0.0f ? 1.0f : 0.0f;
    return f.sun_light * ((float3(veil, veil, veil) + ghosts * (f.flare * 100.0f)) * (seen * ahead));
}
// How much of the sun's light the lens takes by where it stands: all of it inside the picture, none from a tenth of its
// height outside.
inline float flare_edge(PostFrame f) {
    const float2 at = flare_place(f.sun_toward);
    const float out_ = max(abs(at.x) - f.half_view.x, abs(at.y) - f.half_view.y) / f.half_view.y;
    return f.sun_toward.z < 0.0f && f.sun_radius > 0.0f ? saturate(1.0f - out_ * 10.0f) : 0.0f;
}
// Sixteen places on the sun's disc, evenly by area (a sunflower's): across and up in its radii.
inline float2 sun_sample(uint n) {
    const float r = sqrt((float(n) + 0.5f) / 16.0f);
    const float turn = float(n) * 2.3999632f;
    return float2(r * cos(turn), r * cos(turn - 0.5f * kPbrPi));
}

// ---- The grade: the light over white, channel by channel, then its saturation.
inline float3 post_grade(PostFrame f, float3 c) {
    const float3 v = max(c * f.grade_slope + f.grade_offset, float3(0.0f, 0.0f, 0.0f));
    const float3 p = pow(v, f.grade_power);
    const float grey = pbr_luminance(p);
    return max(lerp(float3(grey, grey, grey), p, f.grade_saturation), float3(0.0f, 0.0f, 0.0f));
}

// ---- The signal: a display's light over paper white (0 to its headroom) as the wire has it, and back.
inline float3 post_signal(PostFrame f, float3 shown) {
    return f.signal == 1u ? pbr_encode_pq(shown, f.paper) : f.signal == 2u ? pbr_encode_scrgb(shown, f.paper) : pbr_encode_sdr(shown);
}
// What the sharpening works on, and what goes from one pass to the next: steps that look even, PQ's with paper white at
// 100 cd/m2 on every display, so that a standard and an HDR one are sharpened alike.
inline float3 post_perceptual(float3 shown) {
    return pbr_encode_pq(shown, kPbrReferenceNits);
}
inline float3 post_shown(float3 perceptual) {
    const float3 nits = float3(pbr_pq_decode1(perceptual.x), pbr_pq_decode1(perceptual.y), pbr_pq_decode1(perceptual.z));
    return max(pbr_rec2020_to_rec709(nits / kPbrReferenceNits), float3(0.0f, 0.0f, 0.0f));
}
// The light at a pixel, exposed, graded and through the display's curve.
inline float3 post_tone(PostFrame f, PostEye eye, float3 scene, float3 flare) {
    return post_perceptual(pbr_display(post_grade(f, (scene + flare) * eye.exposure), f.headroom));
}

// ---- Sharpening: RCAS (Lottes 2021) on the perceptual signal. What it takes from the four neighbours is held so that
// no channel leaves 0 to 1, and the pixel is then held between the least and the most of the five: an edge gets no halo.
inline float rcas_strength(float upscale) {  // by the output's lines over the light's
    return lerp(0.25f, 0.9f, saturate(upscale - 1.0f));
}
inline float rcas_lobe(float least, float most) {
    const float low = -least / max(4.0f * most, 1e-4f);
    const float high = (1.0f - most) / min(4.0f * least - 4.0f, -1e-4f);
    return max(low, high);
}
inline float3 rcas_sharpen(float3 up, float3 left, float3 here, float3 right, float3 down, float strength) {
    const float3 least = min(min(up, left), min(right, down)), most = max(max(up, left), max(right, down));
    const float widest = max(max(rcas_lobe(least.x, most.x), rcas_lobe(least.y, most.y)), rcas_lobe(least.z, most.z));
    const float lobe = max(-0.1875f, min(widest, 0.0f)) * strength;
    const float3 sharp = ((up + left + right + down) * lobe + here) / (4.0f * lobe + 1.0f);
    return min(max(sharp, min(least, here)), max(most, here));
}

// ---- The interface: premultiplied sRGB art over the picture. It is mixed in sRGB's own steps, where the game mixed it,
// its white is paper white on every display, and neither the exposure nor the curve touches it.
inline float post_open1(float v) {  // sRGB's curve past 1 as well
    return pbr_srgb_encode1(max(v, 0.0f));
}
inline float3 post_interface(PostFrame f, float3 perceptual, float3 art, float cover) {
    const float3 shown = post_shown(perceptual);
    const float3 mixed = art + float3(post_open1(shown.x), post_open1(shown.y), post_open1(shown.z)) * (1.0f - saturate(cover));
    const float3 light = float3(pbr_srgb_decode1(mixed.x), pbr_srgb_decode1(mixed.y), pbr_srgb_decode1(mixed.z));
    const bool plain = cover <= 0.0f && max(max(art.x, art.y), art.z) <= 0.0f;
    return post_signal(f, plain ? shown : light);
}

// ---- The display's steps. Blue noise of two tiles (hdr_post.h blue_noise_tile) makes the rounding fall either way by
// what is left over: a slow sky has no bands, and the noise lies where the eye sees the least of it. Its spread is one
// step either way, and less near black and white, which stay whole.
inline float post_round1(float v, float a, float b, float steps) {
    const float at = saturate(v) * steps;
    const float spread = min(1.0f, min(at, steps - at));
    return floor(at + 0.5f + (a + b - 1.0f) * spread) / steps;
}
inline float3 post_round(PostFrame f, float3 signal, float3 a, float3 b) {
    const float3 whole = float3(post_round1(signal.x, a.x, b.x, f.steps), post_round1(signal.y, a.y, b.y, f.steps), post_round1(signal.z, a.z, b.z, f.steps));
    return f.steps > 0.0f ? whole : signal;
}

#endif
