// SPDX-License-Identifier: GPL-3.0-only
// How a noisy light's average over time forgets: the filters over time of the lamps, the bounce light, the near field and the
// reflections (rt_lights_time, rt_near_time, rt_reflect_time.hlsl). A long average is held near a SHORT one (the usual way a
// slow history follows a fast): the luminance about the pixel (five by five of its own surface) and its spread, over the
// last kRtShortFrames. Held near one frame's rays alone, as it was, a light few rays find was cut from the average in every
// frame whose rays missed it: a strip that one ray in ten meets at eight times the wall's light kept a third of it.
// A change is followed at once where this frame's rays leave no doubt (their mean is four of its own errors from the short
// average's): the short average starts again from them, and the caller's long one is soon young again too.
// Colours move together: the hold is on luminance, the colour goes with it.
// C++ compiles this file too (rt_reuse_tests.cpp): what a still light keeps, and how soon a changed one is followed.
#ifndef NEBULA_RT_HISTORY_HLSLI
#define NEBULA_RT_HISTORY_HLSLI

#ifndef RT_OUT
#define RT_OUT(type) out type
#endif

static const float kRtShortFrames = 6.0f;  // at 60 a second (the caller scales it)
static const float kRtHoldSpread = 0.5f;   // how many spreads of the short average the long one may stand from it

struct RtShort {
    float mean, spread;  // of the luminance about the pixel
};

// This frame's short average. `first`, `square`: the sums of the luminance and its square over the `taps` about the pixel now;
// `was` the surface's short average a frame ago, `frames` how many it holds at most (0: none, start here). `changed`: the light
// is another than it was.
RtShort rt_short(float first, float square, float taps, RtShort was, float frames, RT_OUT(bool) changed) {
    const float n = max(taps, 1.0f);
    const float mean = first / n, squares = square / n;
    RtShort s;
    changed = false;
    float share = 1.0f;
    if (frames >= 1.0f) {
        if (taps < 1.0f) {
            return was;
        }
        changed = abs(mean - was.mean) > 4.0f * was.spread / sqrt(n) + 0.1f * was.mean + 0.02f;
        share = changed ? 1.0f : 1.0f / frames;
    }
    s.mean = lerp(was.mean, mean, share);
    s.spread = sqrt(max(lerp(was.mean * was.mean + was.spread * was.spread, squares, share) - s.mean * s.mean, 0.0f));
    if (share >= 1.0f) {  // (nothing of `was`, which may hold nothing)
        s.mean = mean;
        s.spread = sqrt(max(squares - mean * mean, 0.0f));
    }
    return s;
}

// A long average held near the short one, and never off what the pixel's own ray says now. `hue`: the light about the pixel
// now, whose colour a dark history brought up takes.
float3 rt_hold(float3 history, float3 own, float3 hue, RtShort s) {
    const float3 weigh = float3(0.2126f, 0.7152f, 0.0722f);
    const float has = dot(history, weigh), ray = dot(own, weigh);
    const float low = min(ray, s.mean - kRtHoldSpread * s.spread - 0.01f), high = max(ray, s.mean + kRtHoldSpread * s.spread + 0.01f);
    if (has > high) {
        return history * (high / has);
    }
    if (has < low) {
        const float lum = dot(hue, weigh);
        return history + (lum > 1e-6f ? hue * ((low - has) / lum) : float3(0.0f, 0.0f, 0.0f));
    }
    return history;
}

// ---- A reflection's history while the eye or the surface moves.
// The part of a lobe's half angle within which two places of the history show the same blurred image.
static const float kRtLobePart = 0.25f;
// How far apart, pixels, the history's two places (the surface's, the mirror image's) may lie and still show one image: half
// the rays of a GGX lobe turn by less than twice its alpha, seen from the eye past the surface. `away` the surface's distance,
// `image` the ray's length, `pixel` a pixel's size at a distance of 1.
float rt_lobe_hides(float rough, float away, float image, float pixel) {
    return kRtLobePart * 2.0f * rough * rough * image / ((away + image) * max(pixel, 1e-6f));
}
// The frames a history of `frames` holds where they lie `parallax` pixels apart.
float rt_frames_moving(float frames, float parallax, float hides, float least) {
    return max(frames / (1.0f + max(parallax - hides, 0.0f) * 0.5f), min(least, frames));
}

// ---- A history read between its pixels.
// The shares of the four pixels in a row about a place `t` past the second (Catmull-Rom). Two pixels' straight mix, taken again
// each frame the picture moves, softens what it holds a little each time: a shadow line three pixels wide kept less than
// two thirds of its depth in a slow turn of the eye, and came back when the eye stood still.
float4 rt_cubic(float t) {
    const float a = t * t, b = a * t;
    return float4(a - 0.5f * (t + b), 1.0f - 2.5f * a + 1.5f * b, 0.5f * t + 2.0f * a - 1.5f * b, 0.5f * (b - a));
}

#endif  // NEBULA_RT_HISTORY_HLSLI
