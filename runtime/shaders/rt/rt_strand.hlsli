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
static const uint kRtStrandFlame = 1u << 30u;     // of its kind's word: a rod of fire, which has a body (rt_apply.hlsl rod_bodies)
uint rt_strand_count(uint kind_word) {
    return kind_word >> 16u & 0x3FFFu;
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
// way), the line stands y = h + u k over the face there, and the integrand is y / ((u^2 + p^2 + r^2) sqrt(u^2 + p^2)); with m^2 = p^2 + r^2
// and s^2 = u^2 + p^2 the integrals of 1 and u over the same are atanh(r u / (m s)) / (r m) and atan(s / r) / r. It ends at its reach by the
// window from the line's nearest point, and is the lamp's own light as its length goes to 0.
// A line is a body r thick, and where a face cuts that body (|y| < r) the face is lit as by a line that lies on it, y = r: a fire rod sunk into a
// floor glows as strongly there as where it stands clear, until all but an eighth of it is under (y = -3 r / 4), and is gone where none shows
// (y = -r). (By how much of a tube stands over the floor it would be (y + r)^2 / (4 r), a quarter at the middle: a rod that comes down
// into a floor at a slant would lose its light along the way, and by its middle line alone it lay dark over half its length.)
struct RtSegmentLight {
    float share;      // of the strand's colour
    float from, to;   // the lit piece, along the line from its nearest point
    float brightest;  // the place on it that lights the face most
};
// The integral of (a + b u) over (u^2 + m^2) s, from u0 to u1.
float rt_strand_over(float u0, float u1, float a, float b, float p2, float r2) {
    // (The atanh's part alone holds p to a thirtieth of the thickness, so it stays off 1.)
    const float q2 = max(p2, 0.001f * r2), m2 = q2 + r2, r = sqrt(r2), m = sqrt(m2);
    const float x0 = r * u0 / (m * sqrt(u0 * u0 + q2)), x1 = r * u1 / (m * sqrt(u1 * u1 + q2));
    const float across = 0.5f * log((1.0f + x1) * (1.0f - x0) / ((1.0f - x1) * (1.0f + x0)));
    // atan(s1 / r) - atan(s0 / r), with s1 - s0 by the squares: no difference of two near numbers far off.
    const float s0 = sqrt(u0 * u0 + p2), s1 = sqrt(u1 * u1 + p2);
    const float along = atan(r * (u1 - u0) * (u1 + u0) / max((s0 + s1) * (r2 + s0 * s1), 1e-6f));
    return max(a * across / (r * m) + b * along / r, 0.0f);
}
// The piece of a line from u0 to u1 (x, y) that stands between `low` and `high` over the face; none: y is not over x.
float2 rt_strand_between(float u0, float u1, float h, float k, float low, float high) {
    if (abs(k) > 1e-6f) {
        const float a = (low - h) / k, b = (high - h) / k;
        return float2(max(u0, min(a, b)), min(u1, max(a, b)));
    }
    return h >= low && h < high ? float2(u0, u1) : float2(u0, u0);
}
// How far a point of the line's middle, y over a face, is raised to stand in the middle of what the face sees of the body there.
float rt_strand_raised(float y, float r) {
    return max(0.5f * (r - y), 0.0f);
}
RtSegmentLight rt_segment_light(float p2, float h, float k, float s, float half_, float r2, float reach2) {
    RtSegmentLight lit;
    float u0 = s - half_, u1 = s + half_;
    const float nearest = max(u0, min(u1, 0.0f)), r = sqrt(max(r2, 0.0f));
    const float far2 = nearest * nearest + p2;
    lit.share = 0.0f;
    lit.from = u0;
    lit.to = u1;
    lit.brightest = nearest;
    if (!(far2 < reach2) || !(r2 > 0.0f) || !(half_ > 0.0f)) {
        return lit;
    }
    float sum = 0.0f;
    if (min(h + k * u0, h + k * u1) >= r) {  // clear of the face, all of it
        sum = rt_strand_over(u0, u1, h, k, p2, r2);
    } else {
        const float2 shows = rt_strand_between(u0, u1, h, k, -r, 1e9f), clear_ = rt_strand_between(u0, u1, h, k, r, 1e9f);
        const float2 cut = rt_strand_between(u0, u1, h, k, -0.75f * r, r), last = rt_strand_between(u0, u1, h, k, -r, -0.75f * r);
        if (!(shows.y > shows.x)) {
            return lit;
        }
        if (clear_.y > clear_.x) {
            sum += rt_strand_over(clear_.x, clear_.y, h, k, p2, r2);
        }
        if (cut.y > cut.x) {
            sum += rt_strand_over(cut.x, cut.y, r, 0.0f, p2, r2);
        }
        if (last.y > last.x) {
            sum += rt_strand_over(last.x, last.y, 4.0f * (h + r), 4.0f * k, p2, r2);
        }
        u0 = shows.x;
        u1 = shows.y;
    }
    lit.share = min(sum * r2 / (2.0f * half_), 1.0f) * rt_reach_window(far2, reach2);  // (inside its body no more than a lamp's at its middle)
    // The brightest place, by its height over the face, or near its nearest where the face cuts it.
    const float m2 = p2 + r2, high = h + k * nearest < r ? max(h, 0.0f) + r : h;
    const float best = 2.0f * k * m2 / max(3.0f * high + sqrt(9.0f * high * high + 8.0f * k * k * m2), 1e-6f);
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
// The way to its place `u` as a face that faces `facing` sees it: the middle of what stands over the face of its body there.
float3 rt_segment_place(RtSeen seen, float3 facing, float u, float r) {
    const float3 to = seen.foot + seen.way * u;
    return to + facing * rt_strand_raised(dot(facing, to), r);
}
// The straight piece of it a face sees: `cut` 0 where it stands clear of the face, 1 where the face cuts its body, raised to the middle of what
// shows (straight too). None: its half_ is 0.
RtSeen rt_segment_piece(RtSeen seen, float3 facing, float r, uint cut) {
    RtSeen piece = seen;
    piece.half_ = 0.0f;
    const float2 shows = rt_strand_between(seen.s - seen.half_, seen.s + seen.half_, dot(facing, seen.foot), dot(facing, seen.way), cut == 0u ? r : -r, cut == 0u ? 1e9f : r);
    const float u0 = shows.x, u1 = shows.y;
    if (!(u1 - u0 > 1e-3f)) {
        return piece;
    }
    piece.s = 0.5f * (u0 + u1);
    piece.half_ = 0.5f * (u1 - u0);
    if (cut != 0u) {
        const float3 a = rt_segment_place(seen, facing, u0, r), b = rt_segment_place(seen, facing, u1, r), along = b - a;
        const float size = max(length(along), 1e-3f);
        piece.way = along / size;
        piece.half_ = 0.5f * size;
        piece.s = dot(a, piece.way) + piece.half_;
        piece.foot = a - piece.way * dot(a, piece.way);
    }
    return piece;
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
            sum.to = rt_segment_place(seen, facing, lit.brightest, sqrt(r2));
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
            to = rt_segment_place(seen, facing, clamp((lit.from + m * t) / (1.0f - lit.from * t / m), lit.from, lit.to), sqrt(r2));
            if (left <= mine) {
                return to;
            }
            left -= mine;
        }
    }
    return to;
}
// How thick its body is for a shadow ray sent to `to` (rt_strand_point, RtStrandLight::to): no thicker than stands over the face there.
float rt_strand_thick(float3 to, float3 facing, float r) {
    return min(r, max(dot(facing, to), 1.0f));
}

#endif  // NEBULA_RT_STRAND_HLSLI
