// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// How a noisy light's average over time forgets: the filters over time of the lamps, the bounce light, the near field and the
// reflections (rt_lights_time, rt_near_time, rt_reflect_time.hlsl). A long average is held near a SHORT one (the usual way a
// slow history follows a fast): the luminance about the pixel (five by five of its own surface) and its spread, over the
// last kRtShortFrames. Held near one frame's rays alone, as it was, a light few rays find was cut from the average in every
// frame whose rays missed it: a strip that one ray in ten meets at eight times the wall's light kept a third of it.
// A change is followed as far as this frame's rays are sure of it (rt_parted: from two of their mean's own errors off the short
// average's, whole at four): the short average starts again from them, the caller's long one is as young as that
// (rt_moved_frames), and grows old again a frame at a time. All or nothing, at four, a light that changed by three was
// followed as slowly as one that never did, and a still one lost its whole history to one bad frame.
// No pixel's own ray widens what its history is held in: it let any old light through wherever one ray agreed with it.
// Colours move together: the hold is on luminance, the colour goes with it.
// C++ compiles this file too (rt_reuse_tests.cpp): what a still light keeps, and how soon a changed one is followed.
#ifndef NEBULA_RT_HISTORY_HLSLI
#define NEBULA_RT_HISTORY_HLSLI

#ifndef RT_OUT
#define RT_OUT(type) out type
#endif

static const float kRtShortFrames = 6.0f;  // at 60 a second (the caller scales it)
static const float kRtHoldSpread = 0.5f;   // how many spreads of the short average the long one may stand from it

// How many of a 2 x 2 block's four mirror rays a frame casts, by the share of the light the block mirrors: one under 8 %, two
// under 16 %, else all. What a ray's noise shows goes with that share, so a block at 4 % with one ray shows a twelfth of the
// noise a metal with all four does. rt_rays_turn: which of them (bit x + 2 y) at a frame; each is cast in its turn.
uint rt_mirror_rays(float mirrors) {
    return mirrors < 0.08f ? 1u : mirrors < 0.16f ? 2u : 4u;
}
uint rt_rays_turn(uint frame, uint rays) {
    return rays >= 4u ? 15u : rays == 2u ? ((frame & 1u) != 0u ? 6u : 9u) : 1u << ((0x9Cu >> ((frame & 3u) * 2u)) & 3u);
}

struct RtShort {
    float mean, spread;  // of the luminance about the pixel
};

// How sure the rays about the pixel are that its light is another: 0 within twice the error their mean is off by as a rule, 1
// from four times. `was` the short average; `mean`, `spread` theirs now, of `taps` rays: the larger spread tells the error, or
// a few lucky rays after a dull moment were a new light, and a still one that few rays find read too bright.
float rt_parted(float mean, float spread, float taps, RtShort was) {
    const float error = max(was.spread, spread) / sqrt(max(taps, 1.0f)), least = 0.05f * was.mean + 0.01f;
    return saturate((abs(mean - was.mean) - (2.0f * error + least)) / (2.0f * error + least));
}

// This frame's short average. `first`, `square`: the sums of the luminance and its square over the `taps` about the pixel now;
// `was` the surface's short average a frame ago, `frames` how many it holds at most (0: none, start here). `moved`: how
// sure the light is another than it was (rt_parted).
RtShort rt_short(float first, float square, float taps, RtShort was, float frames, RT_OUT(float) moved) {
    const float n = max(taps, 1.0f);
    const float mean = first / n, squares = square / n;
    RtShort s;
    moved = 0.0f;
    float share = 1.0f;
    if (frames >= 1.0f) {
        if (taps < 1.0f) {
            return was;
        }
        moved = rt_parted(mean, sqrt(max(squares - mean * mean, 0.0f)), n, was);
        share = lerp(1.0f / frames, 1.0f, moved);
    }
    s.mean = lerp(was.mean, mean, share);
    s.spread = sqrt(max(lerp(was.mean * was.mean + was.spread * was.spread, squares, share) - s.mean * s.mean, 0.0f));
    if (share >= 1.0f) {  // (nothing of `was`, which may hold nothing)
        s.mean = mean;
        s.spread = sqrt(max(squares - mean * mean, 0.0f));
    }
    return s;
}

// A long average held near the short one. `hue`: the light about the pixel
// now, whose colour a dark history brought up takes.
float3 rt_hold(float3 history, float3 hue, RtShort s) {
    const float3 weigh = float3(0.2126f, 0.7152f, 0.0722f);
    const float has = dot(history, weigh);
    const float low = s.mean - kRtHoldSpread * s.spread - 0.01f, high = s.mean + kRtHoldSpread * s.spread + 0.01f;
    if (has > high) {
        return history * (high / has);
    }
    if (has < low) {
        const float lum = dot(hue, weigh);
        return history + (lum > 1e-6f ? hue * ((low - has) / lum) : float3(0.0f, 0.0f, 0.0f));
    }
    return history;
}

// ---- A spike, one ray in hundreds that meets a lamp's core: every signal's one limit, its colour scaled whole.
// The light of a ray that does meet a light here, as a rule: the squares' sum over the light's (a light one ray in forty meets
// at forty times the mean is forty by this, not one), from the rays about the pixel or the short average, the larger.
float rt_ray_light(float first, float square, RtShort was) {
    return max(first > 1e-6f ? square / first : 0.0f, was.mean > 1e-6f ? (was.mean * was.mean + was.spread * was.spread) / was.mean : 0.0f);
}
// The most a ray may bring where one brings `usual`: kRtOutlier more of log(headroom + usual), headroom - 1 more again. The
// headroom is a white's worth (log1p: twice and more again of a bright light, so a light one ray in a hundred meets is kept whole)
// down to kRtOutlierFloor, a thousandth of white, as the usual light falls to none (kRtOutlierDark of it: a quarter of white and up
// keeps the whole). In the picture's own white (the composite gives the light as it is: no exposure). With a white's headroom in
// a pitch-black place (usual 0) one stray ray brought 2.0, a hundred and fifty times the light about it, and the steps over space
// kept it as a red or blue speck on Mario's gloves.
static const float kRtOutlier = 1.1f, kRtOutlierFloor = 0.001f, kRtOutlierDark = 4.0f;
float rt_outlier(float usual) {
    const float u = max(usual, 0.0f), headroom = clamp(kRtOutlierDark * u, kRtOutlierFloor, 1.0f);
    return (u + headroom) * exp(kRtOutlier) - headroom;
}

// ---- A shadow's history (rt_sun_time.hlsl): each ray a coin toss, lit or not.
// The share `mean` of `tosses` that came up lit, off by this much as a rule: never 0, for tosses that all fell one way may
// still hide a seldom one (the mean drawn toward a half by two more tosses, Agresti and Coull).
float rt_toss_error(float mean, float tosses) {
    const float n = max(tosses, 1.0f);
    const float p = (mean * n + 1.0f) / (n + 2.0f);
    return sqrt(p * (1.0f - p) / n);
}
// How far the history about a pixel (`was`, the mean of its surface's taps) has fallen behind the rays there now (`now`, the
// same taps' mean of `tosses` rays): 0 while they agree within kRtTossSure of the rays' own errors, 1 from kRtTossGone. One
// ray's miss never says so, 25 taps together do: a shadow that has moved on.
static const float kRtTossSure = 2.0f, kRtTossGone = 5.0f;
float rt_toss_moved(float was, float now, float tosses) {
    return saturate((abs(was - now) / rt_toss_error(now, tosses) - kRtTossSure) / (kRtTossGone - kRtTossSure));
}
// How far a history of `frames` that has lately changed goes to the rays' own answer where all of them agree (`spread` none): whole up to
// kRtToldFrames, not at all a frame later (longer, and a still shadow's thin edge lost the few rays that cross it). Only an old history can say that a ray in thirty finds another light; a young one
// was what the edge left as it passed, and held within the rays' error it stayed in the new shadow as a grey floor, a ring for
// each step the edge had taken.
static const float kRtToldFrames = 4.0f;
float rt_toss_told(float spread, float frames, float scale) {
    return spread < 1e-3f ? 1.0f - saturate((frames / scale - kRtToldFrames) / (0.25f * kRtToldFrames)) : 0.0f;
}
// Light that fades bit by bit (a walking leg turning into shade) falls under the rays' error before it is gone, and then nothing says it
// moved: a V of 0.002 to 0.1 stayed for half a second where no ray of a thousand sees the sun, and skin, whose curve lifts the faintest light
// (pbr_scattered_shadow), showed it as brown bars. What tells it from a still shadow's thin edge is how many rays have missed in a row:
// kRtDarkRays do so one time in 60 where a fiftieth of the sun is seen, and always in full shade. The run is kept with the age, in
// steps of kRtDarkStep rays: whole twos over the age's 0 to 1.
static const float kRtDarkRays = 200.0f, kRtDarkStep = 12.5f;
float rt_dark_run(float run, float tosses, bool dark) {
    return dark ? min(run + floor(tosses / kRtDarkStep), kRtDarkRays / kRtDarkStep) : 0.0f;
}
bool rt_dark_gone(float run) {
    return run >= kRtDarkRays / kRtDarkStep;
}
float rt_age_with(float age, float run) {
    return age + 2.0f * run;
}
float rt_age_run(float kept) {
    return floor(0.5f * kept);
}
float rt_age_of(float kept) {
    return kept - 2.0f * rt_age_run(kept);
}
// Whether a pixel whose history holds `was` (under 0: none) is worth two tosses this frame (Ultra's: rt_sun.hlsl): in a penumbra or a
// tint. Where every ray of many frames fell one way a second one falls the same way. By the history alone, never by this frame's
// first toss: the two then bring the same light on average.
static const float kRtTossSettled = 0.004f;
bool rt_toss_twice(float was) {
    return was < 0.0f || (was > kRtTossSettled && was < 1.0f - kRtTossSettled);
}
// The frames a shadow's history may hold once it has moved so far: `most`, down to kRtMovedFrames (both at any rate:
// `scale`, rt_history_scale).
static const float kRtMovedFrames = 4.0f;
// How much of that a surface asks for by its own move (`pixels` a frame, past what the eye's move explains): a walking body carries a shadow
// that moves on it, so its history is short before any ray has told of a change: 0 under an eighth of a pixel, 1 from half of one.
float rt_moves_itself(float pixels) {
    return saturate((pixels - 0.125f) / 0.375f);
}
float rt_moved_frames(float most, float moved, float scale) {
    return lerp(most, min(kRtMovedFrames * scale, most), moved);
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
// The frames a history may hold that is read `parallax` pixels a frame off where its image went (a reflection's history taken
// at its surface's place while the image moves as if behind the surface): an average of n frames lags by n - 1 of those slides,
// so it holds no more than keeps that lag within what the lobe hides (`hides` pixels), and at least `least`. Judged a frame at a
// time, a slide of 6 pixels hid in a 0.14 metal's lobe and its 16 frames dragged the Observatory's lamps and Mario 90 pixels
// behind themselves round the gold rings whenever he walked (gold6, the owner's pictures 12-21).
float rt_frames_drifting(float frames, float parallax, float hides, float least) {
    return parallax > 0.0f ? min(frames, max(min(least, frames), 1.0f + hides / parallax)) : frames;
}

// How far behind a surface the image stands that a ray of `length` finds in it, seen along the view: as far as the ray is long in
// a plane, nearer in a bulge of curvature `curve` (one over its radius), a convex mirror's small near image: 1 / i = 1 / t + 2 / r.
// A ball's image taken for a plane's was looked for far off where it had stood, and none was found, or another's.
float rt_image_distance(float length_, float curve) {
    return length_ / (1.0f + 2.0f * max(curve, 0.0f) * length_);
}
// How much a surface bulges between two of its points `apart`, their normals `turn` apart: 0 for a hollow, and for a turn under
// what the stored normals can say (kRtTurnLeast), or a flat floor's rounding were a ball.
static const float kRtTurnLeast = 0.004f;
float rt_bulge(float3 apart, float3 turn) {
    const float along = dot(apart, turn);
    return dot(turn, turn) > kRtTurnLeast * kRtTurnLeast && along > 0.0f ? along / max(dot(apart, apart), 1e-6f) : 0.0f;
}
// A surface's bulge for its mirror image from its two ways on the screen (rt_bulge each; 0 where a way is not read): the flatter.
// The image stands far along a flat way as in a plane and slides with the eye as a plane's does, whatever the other way bends: a
// ring's face, round across and flat along it, read by the mean of its two ways put the image half its radius behind it, the history
// was taken where the surface stood, and the lamps and Mario it mirrored dragged round the Observatory's gold rings as he walked.
float rt_bulge_of(float one, float other) {
    return min(one, other);
}
// The mirror image of the point `seen` in a surface through `on` facing `normal` with a bulge of `curve`: the plane's image, drawn
// toward the surface as it is nearer there (rt_image_distance).
float3 rt_mirrored(float3 seen, float3 on, float3 normal, float curve) {
    const float3 to = seen - on;
    const float far_ = length(to);
    return on + (to - normal * (2.0f * dot(to, normal))) * (rt_image_distance(far_, curve) / max(far_, 1e-6f));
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
