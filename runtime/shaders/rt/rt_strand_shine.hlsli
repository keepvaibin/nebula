// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The highlight of a glowing line (rt_strand.hlsli) on a face: the face's own lobes (surface_closure.hlsli: GGX, its shares, its coat)
// integrated along every segment in closed form, so a satin floor shows a ring as one soft unbroken ring.
// Seen from the face, a segment is an arc: its direction l(x) = e cos x + w sin x, x the angle from the foot of the perpendicular. With
// h = l + v left as long as it is, GGX is |h|^4 / (pi ax ay g^2), g = (h.x / ax)^2 + (h.y / ay)^2 + h.z^2: only g turns fast. About its least
// place on a piece of the arc g is a x^2 + 2 b x + c, and the integral of 1 / g^2 is one arc tangent; all the rest (Fresnel, the bumps'
// shadow, n.l, the falloff) turns slowly and is taken where the lobe's weight lies. Linearly transformed cosines (Heitz et al. 2016; for lines
// Heitz and Hill, "Real-Time Line- and Disk-Light Shading", SIGGRAPH 2017; Peters, "BRDF Importance Sampling for Linear Lights", HPG 2021)
// put another lobe, fitted in a table, in GGX's place; this one is the very lobe every other light has here, needs no table, and holds
// to its integral within half a hundredth on a ring (rt_emitters_tests.cpp).
#ifndef NEBULA_RT_STRAND_SHINE_HLSLI
#define NEBULA_RT_STRAND_SHINE_HLSLI

#include "rt_strand.hlsli"
#include "rt_sampling.hlsli"  // rt_in_frame

static const float kStrandPiece = 0.3f;  // the widest piece of an arc one fit stands for, radians
// A segment is one light (rt_strand_shine_of) where the lobe hardly turns over it: its half is smaller than so much of the lobe's width, or it is further
// off the lobe's middle than so many of those, and smaller than so much of that way.
static const float kStrandOneSmall = 0.15f, kStrandOneCap = 0.3f, kStrandOneOff = 4.0f, kStrandOneWide = 0.3f;

struct RtLobeFit {
    float a, b, c;
};
float3 rt_arc(float3 e, float3 w, float x) {
    return e * cos(x) + w * sin(x);
}
// g(x + d) = a d^2 + 2 b d + c, near x. `narrow`: one over each of the lobe's widths squared, and 1.
RtLobeFit rt_lobe_fit(float3 e, float3 w, float3 v, float3 narrow, float x) {
    const float3 l = rt_arc(e, w, x), turn = w * cos(x) - e * sin(x), h = l + v;
    RtLobeFit fit;
    fit.a = dot(turn * turn, narrow) - dot(h * l, narrow);
    fit.b = dot(h * turn, narrow);
    fit.c = dot(h * h, narrow);
    return fit;
}
// The integral of 1 / g^2 from `low` over `wide` radians (x), and where its weight lies (y).
float2 rt_lobe_over(float3 e, float3 w, float3 v, float3 narrow, float low, float wide) {
    const float middle = low + 0.5f * wide;
    RtLobeFit fit = rt_lobe_fit(e, w, v, narrow, middle);
    const float x = middle + (fit.a > 0.0f ? clamp(-fit.b / fit.a, -0.5f * wide, 0.5f * wide) : (fit.b > 0.0f ? -0.5f : 0.5f) * wide);
    fit = rt_lobe_fit(e, w, v, narrow, x);
    const float d0 = low - x, d1 = d0 + wide, apart = fit.a * fit.c - fit.b * fit.b;
    if (fit.a > 0.0f && apart > 1e-3f * fit.a * fit.c) {
        const float s0 = fit.a * d0 + fit.b, s1 = fit.a * d1 + fit.b, root = sqrt(apart);
        const float g0 = (fit.a * d0 + 2.0f * fit.b) * d0 + fit.c, g1 = (fit.a * d1 + 2.0f * fit.b) * d1 + fit.c;
        const float all = (s1 / g1 - s0 / g0) / (2.0f * apart) + fit.a / (2.0f * apart * root) * atan2(root * fit.a * wide, apart + s0 * s1);
        const float at = ((1.0f / g0 - 1.0f / g1) / (2.0f * fit.a) - fit.b / fit.a * all) / max(all, 1e-30f);
        return float2(max(all, 0.0f), x + clamp(at, d0, d1));
    }
    // Far from the lobe g is no parabola with a least place: Simpson's rule.
    const float q0 = rt_lobe_fit(e, w, v, narrow, low).c, q1 = rt_lobe_fit(e, w, v, narrow, middle).c, q2 = rt_lobe_fit(e, w, v, narrow, low + wide).c;
    const float i0 = 1.0f / (q0 * q0), i1 = 4.0f / (q1 * q1), i2 = 1.0f / (q2 * q2), sum = i0 + i1 + i2;
    return float2(sum * wide / 6.0f, middle + 0.5f * wide * (i2 - i0) / sum);
}

// One piece of an arc as one light: its way, and what the lobe there is times (over the strand's colour and its length).
struct RtPiece {
    float3 l;
    float weight;
};
RtPiece rt_arc_piece(float3 e, float3 w, float p, float3 v, float2 alphas, float low, float wide, float r2, float reach2) {
    const float3 narrow = float3(1.0f / (alphas.x * alphas.x), 1.0f / (alphas.y * alphas.y), 1.0f);
    const float2 over = rt_lobe_over(e, w, v, narrow, low, wide);
    RtPiece piece;
    piece.l = rt_arc(e, w, over.y);
    const float3 h = piece.l + v;
    const float g = dot(h * h, narrow), d = p / max(cos(over.y), 1e-3f), d2 = d * d;
    // (The lobe there times g^2 is all of it that turns slowly. A body the face cuts shows by its height there over its thickness.)
    piece.weight = over.x * g * g * d2 / (p * (d2 + r2)) * rt_reach_window(d2, reach2) * saturate(piece.l.z * d / max(sqrt(r2), 1e-3f));
    return piece;
}
uint rt_arc_pieces(float wide) {
    return min(uint(wide / kStrandPiece) + 1u, 11u);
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
    float lobe;             // how wide the narrowest is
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
// What it sends to the eye of a light toward `l`, square to it, over pi (pbr_light_mirror); `a` its alphas with that light.
float3 rt_lobe_light(RtStrandLobe lobe, float3 v, float3 l, float2 a) {
    if (!(l.z > 0.0f)) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float3 h = normalize(v + l);
    return (lobe.f0 + lobe.rise * pbr_pow5(1.0f - saturate(dot(v, h)))) * lobe.boost *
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
    const float2 alphas = pbr_alphas(s.roughness, s.anisotropy);
    const float narrow = min(alphas.x, alphas.y);
    face.lobe = 2.0f * (s.coat > 0.0f ? min(narrow, s.coat_roughness * s.coat_roughness) : narrow);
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

// One segment's highlight over its lit piece, over the strand's colour and pi. `foot`, `way` in the face's frame, `u0` to `u1` the piece.
float3 rt_segment_shine(float3 foot, float3 way, float u0, float u1, RtStrandFace face, float r2, float reach2) {
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    const float r = sqrt(r2), p = max(length(foot), 0.03f * r);
    const float3 e = foot / p;
    const float x0 = atan2(u0, p), x1 = atan2(u1, p);
    const uint pieces = rt_arc_pieces(x1 - x0);
    const float across = (x1 - x0) / float(pieces);
    for (uint k = 0u; k < pieces; ++k) {
        // As wide a light as the line is thick, from where this piece lies (pbr_lit_on: the lobe and the light's face folded together).
        const float low = x0 + across * float(k), spread = r * cos(low + 0.5f * across) / p;
        if (face.shares.x > 0.0f) {
            const float2 a = rt_lobe_alphas(face.body, rt_lobe_even(face.body, spread));
            const RtPiece piece = rt_arc_piece(e, way, p, face.v, a, low, across, r2, reach2);
            sum += rt_lobe_light(face.body, face.v, piece.l, a) * (face.shares.x * piece.weight);
        }
        if (face.shares.y > 0.0f) {
            const float2 a = rt_lobe_alphas(face.coat, rt_lobe_even(face.coat, spread));
            const RtPiece piece = rt_arc_piece(e, way, p, face.v, a, low, across, r2, reach2);
            sum += rt_lobe_light(face.coat, face.v, piece.l, a) * (face.shares.y * piece.weight);
        }
    }
    return sum * (r2 / max(u1 - u0, 1e-6f));
}
// What one segment, as the place sees it, brings, over the strand's colour. `small_`: how much of the lobe's width its half may be as one light.
float3 rt_strand_shine_of(RtSeen seen, RtStrandFace face, float r2, float reach2, float small_ = kStrandOneSmall) {
    const float3 up = float3(0.0f, 0.0f, 1.0f);
    const float r = sqrt(r2);
    seen.foot = rt_strand_framed(face, seen.foot);
    seen.way = rt_strand_framed(face, seen.way);
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    const RtSegmentLight lit = rt_segment_light(dot(seen.foot, seen.foot), seen.foot.z, seen.way.z, seen.s, seen.half_, r2, reach2);
    if (!(lit.share > 0.0f)) {
        return sum;
    }
    // Small and far off the lobe it is one light at the middle of what it lays: the lobe hardly turns over it.
    const float3 one_ = rt_segment_place(seen, up, 0.5f * (lit.from + lit.to), r);
    const float far_ = max(length(one_), 1e-3f), across_ = 0.5f * (lit.to - lit.from) / far_, spread = r / far_;
    const float3 l = one_ / far_;
    const float off_ = length(l - float3(-face.v.x, -face.v.y, face.v.z)) - across_;
    if (across_ < small_ * min(face.lobe, kStrandOneCap) || (off_ > kStrandOneOff * face.lobe && across_ < kStrandOneWide * off_)) {
        if (face.shares.x > 0.0f) {
            sum += rt_lobe_light(face.body, face.v, l, rt_lobe_alphas(face.body, rt_lobe_even(face.body, spread))) * face.shares.x;
        }
        if (face.shares.y > 0.0f) {
            sum += rt_lobe_light(face.coat, face.v, l, rt_lobe_alphas(face.coat, rt_lobe_even(face.coat, spread))) * face.shares.y;
        }
        return sum * (lit.share * seen.share / max(l.z, 0.01f) * kPbrPi);
    }
    for (uint cut = 0u; cut < 2u; ++cut) {
        const RtSeen piece = rt_segment_piece(seen, up, r, cut);
        if (piece.half_ > 0.0f) {
            sum += rt_segment_shine(piece.foot, piece.way, piece.s - piece.half_, piece.s + piece.half_, face, r2, reach2) * (seen.share * piece.half_ / seen.half_);
        }
    }
    return sum * kPbrPi;
}

#endif  // NEBULA_RT_STRAND_SHINE_HLSLI
