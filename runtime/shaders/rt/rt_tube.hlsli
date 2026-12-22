// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A line light: a link of a glowing part's chain (rt_common.hlsli emitter_light; the host's test compiles this text too,
// after rt_falloff.hlsli). Its light is a lamp's (r^2 / (d^2 + r^2) by the face's n.l, r the tube's thickness) averaged
// over its line, in closed form; points on the line at its two ends or a middle one made a ring a row of pools on a floor.
// With u along the line from its point nearest the surface's point, p how far that point is, h = n . (the way to it)
// and k = n . (the line's way), the integrand is (h + u k) / ((u^2 + p^2 + r^2) sqrt(u^2 + p^2)); its integral is
// h atanh(r u / (m s)) / (r m) + k atan(s / r) / r, m^2 = p^2 + r^2, s^2 = u^2 + p^2. It is cut where the line passes
// under the face (h + u k <= 0), ends at its reach by the window from the line's nearest point, and is the lamp's own
// light as its length goes to 0.
#ifndef NEBULA_RT_TUBE_HLSLI
#define NEBULA_RT_TUBE_HLSLI

static const uint kRtEmitterTube = 5u;       // rt_emitters.h kRtEmitterTube
static const float kRtTubeHalfStep = 0.0625f;  // its kind word's bits 16-31: half its length, units a step

struct RtTubeLight {
    float share;  // of the emitter's colour: a lamp's falloff times its facing, averaged over the line
    float at;     // the line's brightest point for the face, from its middle along its way: its shadow ray's, its highlight's
};

// `p2`, `h`, `k` as above; `s` how far along the way the line's middle lies from that nearest point; `half_` half its length;
// `r2` its thickness squared; `reach2` its reach squared.
RtTubeLight rt_tube_light(float p2, float h, float k, float s, float half_, float r2, float reach2) {
    RtTubeLight tube;
    float u0 = s - half_, u1 = s + half_;
    const float nearest = max(u0, min(u1, 0.0f));
    const float far2 = nearest * nearest + p2;
    tube.share = 0.0f;
    tube.at = nearest - s;
    if (!(far2 < reach2) || !(r2 > 0.0f) || !(half_ > 0.0f)) {
        return tube;
    }
    if (k > 0.0f) {
        u0 = max(u0, -h / k);
    } else if (k < 0.0f) {
        u1 = min(u1, -h / k);
    } else if (!(h > 0.0f)) {
        return tube;
    }
    if (!(u1 > u0)) {
        return tube;
    }
    // (The atanh's part alone holds p to a thirtieth of the thickness, so it stays off 1: h is 0 where p is.)
    const float q2 = max(p2, 0.001f * r2), m2 = q2 + r2, r = sqrt(r2), m = sqrt(m2);
    const float x0 = r * u0 / (m * sqrt(u0 * u0 + q2)), x1 = r * u1 / (m * sqrt(u1 * u1 + q2));
    const float across = 0.5f * log((1.0f + x1) * (1.0f - x0) / ((1.0f - x1) * (1.0f + x0)));
    // atan(s1 / r) - atan(s0 / r), with s1 - s0 by the squares: no difference of two near numbers far off.
    const float s0 = sqrt(u0 * u0 + p2), s1 = sqrt(u1 * u1 + p2);
    const float along = atan(r * (u1 - u0) * (u1 + u0) / max((s0 + s1) * (r2 + s0 * s1), 1e-6f));
    tube.share = max(h * across / (r * m) + k * along / r, 0.0f) * r2 / (2.0f * half_) * rt_reach_window(far2, reach2);
    const float best = 2.0f * k * m2 / max(3.0f * h + sqrt(9.0f * h * h + 8.0f * k * k * m2), 1e-6f);
    tube.at = max(u0, min(u1, best)) - s;
    return tube;
}

#endif
