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

#include "rt_sampling.hlsli"  // RT_INOUT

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
    float3 way;     // along it, a unit; a joint's longer by how far, units, what it stands for strays from it
    float share;    // of the strand's light: the shares of a strand's pieces add up to 1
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
    float s, half_, share, stray;
};
RtSeen rt_segment_seen(uint n, float3 at) {
    const RtSegment segment = rt_segment(n);
    RtSeen seen;
    const float3 middle = segment.middle - at;
    const float size = length(segment.way);
    seen.stray = size - 1.0f;
    seen.way = segment.way / size;
    seen.s = dot(middle, seen.way);
    seen.foot = middle - seen.way * seen.s;
    seen.half_ = segment.half_;
    seen.share = segment.share;
    return seen;
}
// The same segment as it is seen from `by` further on.
RtSeen rt_segment_moved(RtSeen seen, float3 by) {
    const float along = dot(by, seen.way);
    seen.s = seen.s - along;
    seen.foot = seen.foot - (by - seen.way * along);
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

// ---- A strand as finely as a place needs it. Behind its pieces the list holds their joints (rt_emitters.cpp join_segments): each two, four, eight
// ... neighbours as one segment with their middle and their spread, a tree in heap order. A walk takes a joint where what it stands for
// strays from it by no more than kRtStrandFine of how far it is, and goes down to its halves elsewhere: a ring of 64 pieces is some thirteen, small
// ones only by the place itself. A highlight asks for more, by how narrow its lobe is and how far off its middle the segment lies.
static const float kRtStrandFine = 0.02f;    // of the distance
static const float kRtStrandRayFine = 0.1f;  // where a ray lands (a hundredth of the light off, for under half the segments)
static const float kRtStrandSharp = 0.03f;   // of the lobe's own scale there
static const float kRtStrandWindow = 0.25f;  // of the reach: no longer half a joint, or its falloff's end is one number for too much of it
struct RtStrandWalk {
    uint first, count, top, piece, level;
    uint at;        // the segment rt_strand_next gave, in the list
    float3 mirror;  // where the lobe points, and how wide it is (kRtStrandDull: a body's light)
    float wide, fine;
    float room;     // the place is a ball so wide: fine enough for all of it
    uint least;     // the row it goes down to at most
};
static const float kRtStrandDull = 1e3f;
RtStrandWalk rt_strand_walk(uint first, uint count, float3 mirror, float wide, float fine) {
    RtStrandWalk walk;
    walk.first = first;
    walk.at = first;
    walk.room = 0.0f;
    walk.least = 0u;
    walk.count = count;
    walk.top = count > 1u ? firstbithigh(count - 1u) + 1u : 0u;
    walk.piece = 0u;
    walk.level = walk.top;
    walk.mirror = mirror;
    walk.wide = wide;
    walk.fine = fine;
    return walk;
}
// A walk that stands at the segment `at` of the list (a piece or a joint of the strand).
RtStrandWalk rt_strand_walk_from(uint first, uint count, uint at) {
    RtStrandWalk walk = rt_strand_walk(first, count, float3(0.0f, 0.0f, 0.0f), kRtStrandDull, kRtStrandFine);
    const uint nth = at - first;
    walk.piece = nth;
    walk.level = 0u;
    if (nth >= count) {
        const uint joint = nth - count + 1u;
        walk.level = walk.top - firstbithigh(joint);
        walk.piece = (joint << walk.level) - (1u << walk.top);
    }
    return walk;
}
// Where the list holds the segment a walk stands at.
uint rt_strand_at(RtStrandWalk walk) {
    return walk.first + (walk.level == 0u ? walk.piece : walk.count + (((1u << walk.top) + walk.piece) >> walk.level) - 1u);
}
// The next segment (while walk.piece < walk.count).
RtSeen rt_strand_next(RT_INOUT(RtStrandWalk) walk, float3 at, float r2, float reach2) {
    RtSeen seen;
    for (;;) {
        walk.at = rt_strand_at(walk);
        seen = rt_segment_seen(walk.at, at);
        if (walk.level <= walk.least) {
            break;
        }
        const float nearest = max(seen.s - seen.half_, min(seen.s + seen.half_, 0.0f)), far_ = max(sqrt(dot(seen.foot, seen.foot) + nearest * nearest) - walk.room, 0.0f);
        const float middle = max(length(seen.foot + seen.way * seen.s), 1e-3f), round = (seen.half_ + seen.stray) / middle;
        const float off = max(length((seen.foot + seen.way * seen.s) / middle - walk.mirror) - round, 0.0f);
        const float fine = min(walk.fine, kRtStrandSharp * (walk.wide + off));
        if (seen.stray * seen.stray <= fine * fine * (far_ * far_ + r2) && seen.half_ * seen.half_ <= kRtStrandWindow * kRtStrandWindow * reach2) {
            break;
        }
        --walk.level;
    }
    walk.piece = ((walk.piece >> walk.level) + 1u) << walk.level;
    walk.level = min(uint(firstbitlow(walk.piece)), walk.top);
    return seen;
}

// The strand's light on a body that faces `facing`, and the way to the place on it that lights it most.
struct RtStrandLight {
    float share, most;
    float3 to;
};
RtStrandLight rt_strand_none() {
    RtStrandLight sum;
    sum.share = sum.most = 0.0f;
    sum.to = float3(0.0f, 0.0f, 0.0f);
    return sum;
}
void rt_strand_lay(RT_INOUT(RtStrandLight) sum, RtSeen seen, float3 facing, float r2, float reach2) {
    const RtSegmentLight lit = rt_segment_light(dot(seen.foot, seen.foot), dot(facing, seen.foot), dot(facing, seen.way), seen.s, seen.half_, r2, reach2);
    const float mine = lit.share * seen.share;
    sum.share += mine;
    if (mine > sum.most) {
        sum.most = mine;
        sum.to = rt_segment_place(seen, facing, lit.brightest, sqrt(r2));
    }
}
RtStrandLight rt_strand_light(uint first, uint count, float3 at, float3 facing, float r2, float reach2, float fine = kRtStrandFine) {
    RtStrandLight sum = rt_strand_none();
    RtStrandWalk walk = rt_strand_walk(first, count, facing, kRtStrandDull, fine);
    while (walk.piece < count) {
        const RtSeen seen = rt_strand_next(walk, at, r2, reach2);
        rt_strand_lay(sum, seen, facing, r2, reach2);
    }
    return sum;
}
// ---- A strand's light by a few paths, for a hit that only feeds an average (a cache's cell, a bounce, a rough mirror): a path goes down the strand's joints,
// six steps at most for 64 pieces, and of a joint's two halves it takes one by about what each lays, until the joint strays by no more than kRtStrandPathFine
// of how far it is; its light counts by how seldom it is taken. `u`, 0 to 1, draws all of it: what each choice leaves of it is as even again, so paths begun
// evenly spread stay so along the line (Conty Estevez and Kulla, "Importance Sampling of Many Lights with Adaptive Tree Splitting", HPG 2018).
static const float kRtStrandPathFine = 0.2f;
static const float kRtStrandPathLeast = 0.1f;  // of a half that may lay some: how often it is drawn at least
// About what a segment lays on a face, and never nothing where a piece it stands for lays some: how often a path takes it.
float rt_strand_about(RtSeen seen, float3 facing, float r2, float reach2) {
    const float u0 = seen.s - seen.half_, u1 = seen.s + seen.half_, nearest = max(u0, min(u1, 0.0f)), r = sqrt(r2);
    const float away = max(sqrt(dot(seen.foot, seen.foot) + nearest * nearest) - seen.stray, 0.0f), m = sqrt(away * away + seen.stray * seen.stray + r2);
    const float high = dot(facing, seen.foot) + max(dot(facing, seen.way) * u0, dot(facing, seen.way) * u1) + seen.stray + r;
    return seen.share * r2 * atan2(m * (u1 - u0), m * m + u0 * u1) / (2.0f * max(seen.half_, 1e-3f) * m) * saturate(high / m) * rt_reach_window(away * away, reach2);
}
// Where the list holds a strand's topmost joint (of one piece: that piece): by rt_strand_about of it a few paths are shared out among many lines.
uint rt_strand_top(uint first, uint count) {
    return count > 1u ? first + count : first;
}
// Of a joint's two halves, that bring about `a` and `b`, the second (true) or the first, by `u`: what is left of it is as even again; `drawn` the chance so far.
bool rt_strand_half(float a, float b, RT_INOUT(float) u, RT_INOUT(float) drawn) {
    const float take = b > 0.0f ? (a > 0.0f ? clamp(a / (a + b), kRtStrandPathLeast, 1.0f - kRtStrandPathLeast) : 0.0f) : 1.0f;
    const bool second = u >= take && b > 0.0f;
    const float share = second ? 1.0f - take : take;
    u = saturate((second ? u - take : u) / share);
    drawn *= share;
    return second;
}
RtStrandLight rt_strand_path(uint first, uint count, float3 at, float3 facing, float r2, float reach2, float u) {
    RtStrandLight sum = rt_strand_none();
    if (count == 0u) {
        return sum;
    }
    const uint top = count > 1u ? firstbithigh(count - 1u) + 1u : 0u;
    uint joint = 1u;
    float drawn = 1.0f;
    RtSeen seen = rt_segment_seen(rt_strand_top(first, count), at);
    for (uint level = top; level != 0u;) {
        const float nearest = max(seen.s - seen.half_, min(seen.s + seen.half_, 0.0f)), far2 = dot(seen.foot, seen.foot) + nearest * nearest;
        if (seen.stray * seen.stray <= kRtStrandPathFine * kRtStrandPathFine * (far2 + r2) && seen.half_ * seen.half_ <= kRtStrandWindow * kRtStrandWindow * reach2) {
            break;
        }
        --level;
        joint *= 2u;
        const uint half_at = (level == 0u ? first - (1u << top) : first + count - 1u) + joint;
        seen = rt_segment_seen(half_at, at);
        if (((joint + 1u) << level) - (1u << top) < count) {  // (the last joints of a row stand for one half alone)
            const RtSeen other = rt_segment_seen(half_at + 1u, at);
            if (rt_strand_half(rt_strand_about(seen, facing, r2, reach2), rt_strand_about(other, facing, r2, reach2), u, drawn)) {
                seen = other;
                ++joint;
            }
        }
    }
    rt_strand_lay(sum, seen, facing, r2, reach2);
    sum.share /= drawn;
    return sum;
}
// Its light in the air, which faces no way: r^2 / (d^2 + r^2) averaged over the line. `to`: the way to its nearest place.
RtStrandLight rt_strand_air(uint first, uint count, float3 at, float r2, float reach2) {
    RtStrandLight sum = rt_strand_none();
    float least = 1e30f;
    RtStrandWalk walk = rt_strand_walk(first, count, at, kRtStrandDull, kRtStrandFine);
    while (walk.piece < count) {
        const RtSeen seen = rt_strand_next(walk, at, r2, reach2);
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
// A point of the strand, drawn as often as it lights the face: `left` a number from 0 to 1 times the sum rt_strand_light gives, and every segment
// passed (rt_strand_pass) until none of it is left; `to` the way to the point.
struct RtStrandDraw {
    float left;
    float3 to;
};
RtStrandDraw rt_strand_draw(float left) {
    RtStrandDraw drawn;
    drawn.left = max(left, 1e-20f);
    drawn.to = float3(0.0f, 0.0f, 0.0f);
    return drawn;
}
void rt_strand_pass(RT_INOUT(RtStrandDraw) drawn, RtSeen seen, float3 facing, float r2, float reach2) {
    const float p2 = dot(seen.foot, seen.foot);
    const RtSegmentLight lit = rt_segment_light(p2, dot(facing, seen.foot), dot(facing, seen.way), seen.s, seen.half_, r2, reach2);
    const float mine = lit.share * seen.share;
    if (mine > 0.0f && drawn.left > 0.0f) {
        // Even in the angle the segment is seen under: as its light falls off.
        const float m = sqrt(p2 + r2), t = tan(saturate(drawn.left / mine) * atan2(m * (lit.to - lit.from), m * m + lit.from * lit.to));
        drawn.to = rt_segment_place(seen, facing, clamp((lit.from + m * t) / (1.0f - lit.from * t / m), lit.from, lit.to), sqrt(r2));
        drawn.left -= mine;
    }
}
// How thick its body is for a shadow ray sent to `to` (rt_strand_point, RtStrandLight::to): no thicker than stands over the face there.
float rt_strand_thick(float3 to, float3 facing, float r) {
    return min(r, max(dot(facing, to), 1.0f));
}

#endif  // NEBULA_RT_STRAND_HLSLI
