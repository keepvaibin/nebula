// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The highlight of a glowing line (rt_strand.hlsli) on a face, by the face's own lobes (surface_closure.hlsli: GGX, its shares, its coat): one light
// for each straight piece of the line. Two published methods in one:
//   where it stands: the representative point (Picott 1992; Karis, "Real Shading in Unreal Engine 4", SIGGRAPH 2013, eq. 18), the piece's place
//     nearest to the way the face mirrors, and from there on to the middle of the light the lobe takes from the piece;
//   how much it brings: the line integral of a linearly transformed cosine (Heitz, Dupuy, Hill and Neubelt 2016; Heitz and Hill, "Real-Time Line-
//     and Disk-Light Shading", SIGGRAPH 2017). Karis's own normalisation (eq. 20) left a quarter to a third of a ring's highlight wrong.
// The transform is not fitted beforehand and kept in a table, which is for round lobes alone: GGX goes by 1 / g^2, g = |N h|^2 with h = l + v and N one over
// the lobe's widths, and along the line the transform takes g's own value, slope and bend at the representative point. So a brushed lobe and a
// turning one are no harder than a round one, and it is the lobe every other light has here (rt_emitters_tests.cpp: against the sum over
// points of the line).
#ifndef NEBULA_RT_STRAND_SHINE_HLSLI
#define NEBULA_RT_STRAND_SHINE_HLSLI

#include "rt_strand.hlsli"
#include "rt_sampling.hlsli"  // rt_in_frame

// A straight piece of a line as a face sees it: an arc about the origin, by the place of it nearest to the way the face mirrors.
static const float kLineArc = 1.0f;  // the widest one light stands for, radians: past it the face's n.l and the falloff turn too much
struct RtLineArc {
    float3 l, turn;  // the way to that place, and the way it turns along the line, square to it
    float2 a, b;     // the cosine and sine of the angle from it to either end
    float2 at;       // the cosine and sine of its own angle from the foot of the perpendicular
    float p;         // how far off the line is
};
// `e` the way to the foot of the perpendicular, `w` the line's, `p` how far off it is; from the angle `low` over `wide`; `v` to the eye; in the face's frame.
RtLineArc rt_line_arc(float3 e, float3 w, float p, float low, float wide, float3 v) {
    RtLineArc arc;
    arc.p = p;
    const float2 a = float2(cos(low), sin(low)), b = float2(cos(low + wide), sin(low + wide));
    const float3 mirrored = float3(-v.x, -v.y, v.z);
    const float2 m = float2(dot(mirrored, e), dot(mirrored, w));
    const bool level = dot(m, m) < 1e-6f;  // the face mirrors square to the line's plane: no place of it is nearer
    const bool within = a.x * m.y - a.y * m.x >= 0.0f && m.x * b.y - m.y * b.x >= 0.0f;
    arc.at = level ? normalize(a + b) : within ? normalize(m) : dot(m, a) > dot(m, b) ? a : b;
    arc.l = e * arc.at.x + w * arc.at.y;
    arc.turn = w * arc.at.x - e * arc.at.y;
    arc.a = float2(dot(a, arc.at), arc.at.x * a.y - arc.at.y * a.x);
    arc.b = float2(dot(b, arc.at), arc.at.x * b.y - arc.at.y * b.x);
    return arc;
}
// How far off the line is, the way that turns from the arc's by the angle of cosine and sine `y`.
float rt_line_far(RtLineArc arc, float2 y) {
    return arc.p / max(arc.at.x * y.x - arc.at.y * y.y, 1e-4f);
}
// The piece as one light: its way, and what the lobe there is times (over the line's colour and its length).
struct RtPiece {
    float3 l;
    float weight;
};
// With M the transform, |M l|^2 = hh cos^2 + 2 hw cos sin + ww sin^2, of the angle from the arc's place. In the space of M l the lobe is a cosine's: over the arc's
// angle there, which one arc tangent gives, 1 / |M l|^2 is a constant and one wave, so the integral of 1 / |M l|^4 along the line and the middle
// of its weight are closed.
float rt_line_bent(float hh, float hw, float ww, float2 p, float2 q) {
    return hh * p.x * q.x + hw * (p.x * q.y + p.y * q.x) + ww * p.y * q.y;
}
RtPiece rt_line_piece(RtLineArc arc, float3 v, float2 alphas, float r2, float reach2) {
    const float3 narrow = float3(1.0f / alphas.x, 1.0f / alphas.y, 1.0f);
    const float3 h = (arc.l + v) * narrow, w = arc.turn * narrow, off = cross(h, w);
    // (Far off the lobe g may bend the other way: no more of that than leaves the transform one.)
    const float hh = dot(h, h), hw = dot(h, w), flat_ = dot(w, w), bend = max(dot(h, v * narrow), -0.5f * dot(off, off) / hh), ww = flat_ + bend;
    const float a2 = max(rt_line_bent(hh, hw, ww, arc.a, arc.a), 1e-6f * hh), b2 = max(rt_line_bent(hh, hw, ww, arc.b, arc.b), 1e-6f * hh), ab = rt_line_bent(hh, hw, ww, arc.a, arc.b);
    const float area = sqrt(max(dot(off, off) + hh * bend, 1e-12f * hh * flat_));
    const float across = max(arc.a.x * arc.b.y - arc.a.y * arc.b.x, 0.0f), over = 1.0f / sqrt(a2 * b2);
    const float s = area * across * over, c = ab * over, angle = atan2(s, c);
    // 1 / |M l|^2 = mean + even cos 2t + odd sin 2t, t the angle there from the first end.
    const float mean = 0.5f * (hh + ww) / (area * area), even = 1.0f / a2 - mean;
    const float odd = across > 1e-6f ? (dot(arc.a, arc.b) * a2 - ab) / (a2 * area * across) : 0.0f;
    const float bow = angle < 0.2f ? angle * angle * angle * (2.0f / 3.0f - angle * angle * (2.0f / 15.0f)) : angle - s * c;  // angle - sin cos
    const float all = max(mean * bow + s * c / a2 + odd * s * s, 0.0f) / area;
    // The middle of its weight, as so much of either end.
    const float third = s / (1.0f + c + 1e-6f), cubes = 1.0f + c + c * c;
    const float first = mean * s + even * s * (1.0f - s * s * (2.0f / 3.0f)) + odd * s * third * cubes * (2.0f / 3.0f);
    const float next = third * (mean - even + even * cubes * (2.0f / 3.0f)) + odd * s * s * (2.0f / 3.0f);  // (over s)
    const float of_a = max(first - next * c, 0.0f) / sqrt(a2), of_b = max(next, 0.0f) / sqrt(b2);
    const float2 y = of_a + of_b > 0.0f ? normalize(arc.a * of_a + arc.b * of_b) : normalize(arc.a + arc.b);
    const float g = rt_line_bent(hh, hw, ww, y, y), d = rt_line_far(arc, y), d2 = d * d;
    RtPiece piece;
    piece.l = arc.l * y.x + arc.turn * y.y;
    // (A body the face cuts shows by its height there over its thickness.)
    piece.weight = all * g * g * d2 / (arc.p * (d2 + r2)) * rt_reach_window(d2, reach2) * saturate(piece.l.z * d / max(sqrt(r2), 1e-3f));
    return piece;
}
// How many lights stand for an arc `wide` radians across: four at most.
uint rt_arc_pieces(float wide) {
    return min(uint(wide / kLineArc) + 1u, 4u);
}
RtPiece rt_arc_piece(float3 e, float3 w, float p, float3 v, float2 alphas, float low, float wide, float r2, float reach2) {
    return rt_line_piece(rt_line_arc(e, w, p, low, wide, v), v, alphas, r2, reach2);
}

// ---- The face as the lines' highlights take it: what the closure's lobes come to at one look (surface_closure.hlsli pbr_lit_on, pbr_look_lit, pbr_brushed and
// pbr_light_mirror in one), in the frame that turns most along x. A body's mirror and a clear coat are the same lobe with other numbers.
struct RtStrandLobe {
    float3 f0, rise;        // its mirror straight on, and what that gains at the edge
    float3 mirror;          // what it sends back of even light at this look
    float3 boost;           // that over its share of even light, with its width as in `at`
    float base, at;         // GGX's alpha as the surface has it, and with the light `boost` was last worked out for
    float2 stretch, turn;   // of the alpha squared, along x and along y: a brushed lobe's, and what the surface's turn within the pixel adds
};
struct RtStrandFace {
    float3 x, y, n;         // its frame
    float3 v;               // the way to the eye, in it
    float nv;
    RtStrandLobe body, coat;
    float2 shares;          // how much of each of the two the lamps bring (shade_lamp_share)
};
static const float kStrandBoostStep = 0.02f;  // the boost is worked out again where the alpha has changed by more
float2 rt_lobe_alphas(RtStrandLobe lobe, float even) {
    return float2(max(min(sqrt(lobe.stretch.x * even * even + lobe.turn.x), 1.0f), kPbrAlphaLeast), max(min(sqrt(lobe.stretch.y * even * even + lobe.turn.y), 1.0f), kPbrAlphaLeast));
}
// With a light `spread` wide (its radius over its distance).
float rt_lobe_even(RtStrandLobe lobe, float spread) {
    return min(lobe.base + 0.5f * spread, 1.0f);
}
void rt_lobe_boost(RT_INOUT(RtStrandLobe) lobe, float3 v, float nv, float spread) {
    const float even = rt_lobe_even(lobe, spread);
    if (abs(even - lobe.at) > kStrandBoostStep * lobe.at) {
        lobe.at = even;
        // Its share as it is as wide as here along the look: a brushed or a turning lobe then sums to it from every side.
        const float2 a = rt_lobe_alphas(lobe, even);
        const float along = sqrt((v.x * v.x * a.x * a.x + v.y * v.y * a.y * a.y + 1e-8f * a.x * a.y) / (v.x * v.x + v.y * v.y + 1e-8f));
        const float2 d = pbr_dfg(nv, sqrt(along));
        lobe.boost = lobe.mirror / max(lobe.f0 * (d.x + d.y) + lobe.rise * d.y, float3(1e-4f, 1e-4f, 1e-4f));
    }
}
// A lobe's highlight, as bright as it is (`shows`), in the colour the lobe mirrors at this look (`mirror`). The filters take highlights over what the surface
// mirrors, a channel at a time: what a dark channel of gold or red metal gains at a flat angle to the light stood there over a hundredth, five times the
// light its lobes see, and was laid on the pixels about it as coloured grain. By its brightness alone no channel is over that light.
float3 rt_in_its_colour(float3 shows, float3 mirror) {
    return mirror * (pbr_luminance(shows) / max(pbr_luminance(mirror), 1e-6f));
}
// What it sends to the eye of a light toward `l`, square to it, over pi (pbr_light_mirror, in its colour); `a` its alphas with that light.
float3 rt_lobe_light(RtStrandLobe lobe, float3 v, float3 l, float2 a) {
    if (!(l.z > 0.0f)) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float3 h = normalize(v + l);
    return rt_in_its_colour((lobe.f0 + lobe.rise * pbr_pow5(1.0f - saturate(dot(v, h)))) * lobe.boost, lobe.mirror) *
           (pbr_ggx(h.z, h.x, h.y, a.x, a.y) * pbr_smith(v.z, v.x, v.y, l.z, l.x, l.y, a.x, a.y) * l.z);
}

RtStrandLobe rt_strand_lobe(float3 f0, float3 f90, float3 mirror, float roughness, float anisotropy, float2 turn) {
    RtStrandLobe lobe;
    lobe.f0 = f0;
    lobe.rise = f90 - f0;
    lobe.mirror = mirror;
    lobe.boost = float3(0.0f, 0.0f, 0.0f);
    lobe.base = max(roughness * roughness, kPbrAlphaLeast);
    lobe.at = 0.0f;
    const float flat_ = 1.0f - 0.9f * abs(anisotropy);  // (pbr_alphas' aspect, squared)
    lobe.stretch = anisotropy > 0.0f ? float2(1.0f / flat_, flat_) : float2(flat_, 1.0f / flat_);
    lobe.turn = anisotropy == 0.0f ? float2(min(kPbrTurnShare * turn.x, kPbrTurnMost), min(kPbrTurnShare * turn.y, kPbrTurnMost)) : float2(0.0f, 0.0f);
    return lobe;
}
// `way` the cosine and sine of the angle from the normal's own frame to the way it turns most (PbrTurn).
void rt_strand_frame(RT_INOUT(RtStrandFace) face, float3 n, float3 to_eye, float2 way) {
    float3 t, b;
    rt_basis(n, t, b);
    face.x = t * way.x + b * way.y;
    face.y = b * way.x - t * way.y;
    face.n = n;
    face.v = float3(dot(to_eye, face.x), dot(to_eye, face.y), max(dot(to_eye, n), kPbrNvLeast));
}
// `n` the shading normal, `to_eye` the way to the eye, `look` the surface's shares at it, `turn` how it turns within the pixel.
RtStrandFace rt_strand_face(float3 n, float3 to_eye, PbrSurface s, PbrLook look, PbrTurn turn, float2 shares) {
    RtStrandFace face;
    rt_strand_frame(face, n, to_eye, turn.way);
    face.nv = look.nv;
    const float3 one = float3(1.0f, 1.0f, 1.0f);
    face.body = rt_strand_lobe(look.mirror_f0, look.mirror_f90, look.mirror, s.roughness, s.anisotropy, turn.by);
    face.coat = rt_strand_lobe(one * pbr_f0_of(s.coat_ior), one, one * look.coat, s.coat_roughness, 0.0f, float2(0.0f, 0.0f));
    face.shares = float2(shares.x, s.coat > 0.0f ? shares.y : 0.0f);
    return face;
}
// Its boosts for a segment whose nearest place is a light `spread` wide: before rt_strand_shine_of.
void rt_strand_lit(RT_INOUT(RtStrandFace) face, float spread) {
    if (face.shares.x > 0.0f) {
        rt_lobe_boost(face.body, face.v, face.nv, spread);
    }
    if (face.shares.y > 0.0f) {
        rt_lobe_boost(face.coat, face.v, face.nv, spread);
    }
}
float3 rt_strand_framed(RtStrandFace face, float3 way) {
    return float3(dot(way, face.x), dot(way, face.y), dot(way, face.n));
}

// What one segment, as the place sees it, brings, over the strand's colour: what of it stands clear of the face, and what the face cuts, raised to the
// middle of what shows of its body (rt_segment_piece; as one straight piece a long rail that dips into a floor lost or gained a quarter of its highlight).
float3 rt_strand_shine_of(RtSeen seen, RtStrandFace face, float r2, float reach2) {
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    seen.foot = rt_strand_framed(face, seen.foot);
    seen.way = rt_strand_framed(face, seen.way);
    const float r = sqrt(r2);
    for (uint cut = 0u; cut < 2u; ++cut) {
        const RtSeen part = rt_segment_piece(seen, float3(0.0f, 0.0f, 1.0f), r, cut);
        if (!(part.half_ > 0.0f)) {
            continue;
        }
        const float p = max(length(part.foot), 0.03f * r), low = atan2(part.s - part.half_, p), wide = atan2(part.s + part.half_, p) - low;
        const uint pieces = rt_arc_pieces(wide);
        for (uint n = 0u; n < pieces; ++n) {
            const RtLineArc arc = rt_line_arc(part.foot / p, part.way, p, low + wide * float(n) / float(pieces), wide / float(pieces), face.v);
            const float spread = r / rt_line_far(arc, float2(1.0f, 0.0f));  // as wide a light as the line is thick from there (pbr_lit_on)
            if (face.shares.x > 0.0f) {
                const float2 alphas = rt_lobe_alphas(face.body, rt_lobe_even(face.body, spread));
                const RtPiece piece = rt_line_piece(arc, face.v, alphas, r2, reach2);
                sum += rt_lobe_light(face.body, face.v, piece.l, alphas) * (face.shares.x * piece.weight);
            }
            if (face.shares.y > 0.0f) {
                const float2 alphas = rt_lobe_alphas(face.coat, rt_lobe_even(face.coat, spread));
                const RtPiece piece = rt_line_piece(arc, face.v, alphas, r2, reach2);
                sum += rt_lobe_light(face.coat, face.v, piece.l, alphas) * (face.shares.y * piece.weight);
            }
        }
    }
    return sum * (kPbrPi * r2 * seen.share / (2.0f * seen.half_));
}

// About what a segment shows, the lobes' own brightness in it, over its line's colour: what a few of many are drawn by (rt_line_light.hlsl lines_shine). The
// lobe as it is at three places of what stands over the face: nearest to the way the face mirrors, nearest to the face, and in the middle. Never nothing where
// a piece it stands for shows some. GGX with Hammon's masking (GDC 2017) and no more than its own width of a piece that is longer.
float rt_lobe_about(RtStrandLobe lobe, float3 v, float3 l, float spread, float turn) {
    const float2 a = rt_lobe_alphas(lobe, rt_lobe_even(lobe, spread));
    const float3 h = normalize(v + l);
    const float x = h.x / a.x, y = h.y / a.y, q = x * x + y * y + h.z * h.z, all = a.x * a.y;
    return pbr_luminance(lobe.mirror) * l.z / (2.0f * all * q * q * lerp(2.0f * l.z * v.z, l.z + v.z, 0.5f * (a.x + a.y)) * (1.0f + 0.5f * turn / sqrt(q * all)));
}
float rt_strand_shine_about(RtSeen seen, RtStrandFace face, float r2, float reach2) {
    const float3 foot = rt_strand_framed(face, seen.foot), way = rt_strand_framed(face, seen.way), mirrored = float3(-face.v.x, -face.v.y, face.v.z);
    const float r = sqrt(r2), p2 = dot(foot, foot), along = dot(mirrored, way), up = dot(mirrored, foot);
    const float2 over = rt_strand_between(seen.s - seen.half_, seen.s + seen.half_, foot.z, way.z, -0.75f * r - seen.stray, 1e9f);
    if (!(over.y > over.x)) {
        return 0.0f;
    }
    const float nearest = up > 0.0f ? p2 * along / up : along > 0.0f ? over.y : over.x;
    float sum = 0.0f;
    for (uint n = 0u; n < 3u; ++n) {
        float3 to = foot + way * (n == 0u ? clamp(nearest, over.x, over.y) : n == 1u ? clamp(0.0f, over.x, over.y) : 0.5f * (over.x + over.y));
        to.z = max(to.z + rt_strand_raised(to.z, r), 0.125f * r);
        const float far2 = dot(to, to) + 0.25f * seen.stray * seen.stray, far_ = sqrt(far2), spread = (r + seen.stray) / far_;
        const float turn = (over.y - over.x) * sqrt(p2 + r2) / (far2 + r2);
        const float3 l = to / far_;
        float lobes = 0.0f;
        if (face.shares.x > 0.0f) {
            lobes += face.shares.x * rt_lobe_about(face.body, face.v, l, spread, turn);
        }
        if (face.shares.y > 0.0f) {
            lobes += face.shares.y * rt_lobe_about(face.coat, face.v, l, spread, turn);
        }
        sum += lobes * saturate((to.z + seen.stray) / r) * rt_reach_window(far2, reach2) / (far2 + r2);
    }
    return sum * r2 * seen.share * (over.y - over.x) / max(6.0f * seen.half_, 1e-3f);
}

#endif  // NEBULA_RT_STRAND_SHINE_HLSLI
