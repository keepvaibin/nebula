// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A glowing line (a ring, a rail, a fence's wire): ONE light, a strand of up to 64 straight segments, whatever its shape, open or
// closed (rt_emitters.h RtStrand). Its light on a body and its highlight are the line's own integrals in closed form, summed over
// the segments: nothing of it is drawn by chance and no point stands for a piece of it, so a ring lies on a floor as a ring. Its
// shadow is that sum times the share one ray finds open, sent to a point drawn where the light comes from (rt_strand_point; the
// ratio estimator of Heitz, Hill and McGuire, "Combining Analytic Direct Illumination and Stochastic Shadows", I3D 2018).
// C++ compiles this text too (rt_emitters_tests.cpp), after rt_falloff.hlsli and surface_closure.hlsli.
#ifndef NEBULA_RT_STRAND_HLSLI
#define NEBULA_RT_STRAND_HLSLI

static const uint kRtEmitterStrand = 5u;          // rt_emitters.h
static const uint kRtStrandBare = 1u << 31u;      // of its kind's word: no ray meets its body (a line the game draws itself, a fence's spark)
uint rt_strand_count(uint kind_word) {
    return kind_word >> 16u & 0x7FFFu;
}
static const float kRtStrandBoundStep = 0.5f;  // its shape word's bits 16-31: its bound, units a step

struct RtSegment {
    float3 middle;  // eye space
    float half_;    // half its length
    float3 way;     // along it, a unit
    float share;    // of the strand's light: the shares of a strand add up to 1
};
// Segment `n` of the list's (its includer's: rt_common.hlsli loads them, the test keeps them).
RtSegment rt_segment(uint n);

// ---- A segment's light on a body. A lamp's (r^2 / (d^2 + r^2) by the face's n.l, r the line's thickness) averaged over it. With
// u along the line from its point nearest the surface's, p how far that point is, h = n . (the way to it) and k = n . (the line's
// way), the integrand is (h + u k) / ((u^2 + p^2 + r^2) sqrt(u^2 + p^2)); its integral is h atanh(r u / (m s)) / (r m) + k atan(s / r) / r,
// m^2 = p^2 + r^2, s^2 = u^2 + p^2. It is cut where the line passes under the face (h + u k <= 0), ends at its reach by the window from
// the line's nearest point, and is the lamp's own light as its length goes to 0.
struct RtSegmentLight {
    float share;      // of the strand's colour
    float from, to;   // the lit piece, along the line from its nearest point
    float brightest;  // the place on it that lights the face most
};
RtSegmentLight rt_segment_light(float p2, float h, float k, float s, float half_, float r2, float reach2) {
    RtSegmentLight lit;
    float u0 = s - half_, u1 = s + half_;
    const float nearest = max(u0, min(u1, 0.0f));
    const float far2 = nearest * nearest + p2;
    lit.share = 0.0f;
    lit.from = u0;
    lit.to = u1;
    lit.brightest = nearest;
    if (!(far2 < reach2) || !(r2 > 0.0f) || !(half_ > 0.0f)) {
        return lit;
    }
    if (k > 0.0f) {
        u0 = max(u0, -h / k);
    } else if (k < 0.0f) {
        u1 = min(u1, -h / k);
    } else if (!(h > 0.0f)) {
        return lit;
    }
    if (!(u1 > u0)) {
        return lit;
    }
    // (The atanh's part alone holds p to a thirtieth of the thickness, so it stays off 1: h is 0 where p is.)
    const float q2 = max(p2, 0.001f * r2), m2 = q2 + r2, r = sqrt(r2), m = sqrt(m2);
    const float x0 = r * u0 / (m * sqrt(u0 * u0 + q2)), x1 = r * u1 / (m * sqrt(u1 * u1 + q2));
    const float across = 0.5f * log((1.0f + x1) * (1.0f - x0) / ((1.0f - x1) * (1.0f + x0)));
    // atan(s1 / r) - atan(s0 / r), with s1 - s0 by the squares: no difference of two near numbers far off.
    const float s0 = sqrt(u0 * u0 + p2), s1 = sqrt(u1 * u1 + p2);
    const float along = atan(r * (u1 - u0) * (u1 + u0) / max((s0 + s1) * (r2 + s0 * s1), 1e-6f));
    lit.share = max(h * across / (r * m) + k * along / r, 0.0f) * r2 / (2.0f * half_) * rt_reach_window(far2, reach2);
    const float best = 2.0f * k * m2 / max(3.0f * h + sqrt(9.0f * h * h + 8.0f * k * k * m2), 1e-6f);
    lit.from = u0;
    lit.to = u1;
    lit.brightest = max(u0, min(u1, best));
    return lit;
}

// A segment as a place sees it: its point nearest the place (`foot`, the way to it) and how far along the way its middle lies.
struct RtSeen {
    float3 foot, way;
    float s, half_, share;
};
RtSeen rt_segment_seen(uint n, float3 at) {
    const RtSegment segment = rt_segment(n);
    RtSeen seen;
    const float3 middle = segment.middle - at;
    seen.way = segment.way;
    seen.s = dot(middle, segment.way);
    seen.foot = middle - segment.way * seen.s;
    seen.half_ = segment.half_;
    seen.share = segment.share;
    return seen;
}

// The strand's light on a body that faces `facing`, and the way to the place on it that lights it most.
struct RtStrandLight {
    float share;
    float3 to;
};
RtStrandLight rt_strand_light(uint first, uint count, float3 at, float3 facing, float r2, float reach2) {
    RtStrandLight sum;
    sum.share = 0.0f;
    sum.to = float3(0.0f, 0.0f, 0.0f);
    float most = 0.0f;
    for (uint n = 0u; n < count; ++n) {
        const RtSeen seen = rt_segment_seen(first + n, at);
        const RtSegmentLight lit = rt_segment_light(dot(seen.foot, seen.foot), dot(facing, seen.foot), dot(facing, seen.way), seen.s, seen.half_, r2, reach2);
        const float mine = lit.share * seen.share;
        sum.share += mine;
        if (mine > most) {
            most = mine;
            sum.to = seen.foot + seen.way * lit.brightest;
        }
    }
    return sum;
}
// Its light in the air, which faces no way: r^2 / (d^2 + r^2) averaged over the line. `to`: the way to its nearest place.
RtStrandLight rt_strand_air(uint first, uint count, float3 at, float r2, float reach2) {
    RtStrandLight sum;
    sum.share = 0.0f;
    sum.to = float3(0.0f, 0.0f, 0.0f);
    float least = 1e30f;
    for (uint n = 0u; n < count; ++n) {
        const RtSeen seen = rt_segment_seen(first + n, at);
        const float u0 = seen.s - seen.half_, u1 = seen.s + seen.half_, nearest = max(u0, min(u1, 0.0f)), p2 = dot(seen.foot, seen.foot);
        const float far2 = nearest * nearest + p2, m = sqrt(p2 + r2);
        if (far2 < least) {
            least = far2;
            sum.to = seen.foot + seen.way * nearest;
        }
        sum.share += seen.share * atan2(m * (u1 - u0), m * m + u0 * u1) * r2 / (m * 2.0f * seen.half_) * rt_reach_window(far2, reach2);
    }
    return sum;
}
// A point of the strand, drawn as often as it lights the face (`share`: the sum rt_strand_light gives; `u` from 0 to 1): the way to it.
float3 rt_strand_point(uint first, uint count, float3 at, float3 facing, float r2, float reach2, float share, float u) {
    float left = u * share;
    float3 to = float3(0.0f, 0.0f, 0.0f);
    for (uint n = 0u; n < count; ++n) {
        const RtSeen seen = rt_segment_seen(first + n, at);
        const float p2 = dot(seen.foot, seen.foot);
        const RtSegmentLight lit = rt_segment_light(p2, dot(facing, seen.foot), dot(facing, seen.way), seen.s, seen.half_, r2, reach2);
        const float mine = lit.share * seen.share;
        if (mine > 0.0f) {
            // Even in the angle the segment is seen under: as its light falls off.
            const float m = sqrt(p2 + r2), t = tan(saturate(left / mine) * atan2(m * (lit.to - lit.from), m * m + lit.from * lit.to));
            to = seen.foot + seen.way * clamp((lit.from + m * t) / (1.0f - lit.from * t / m), lit.from, lit.to);
            if (left <= mine) {
                return to;
            }
            left -= mine;
        }
    }
    return to;
}

#endif  // NEBULA_RT_STRAND_HLSLI
