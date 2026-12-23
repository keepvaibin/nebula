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
// A segment further off the lobe's middle than so many of its widths, and smaller than so much of that way, is one light (rt_strand_shine_under).
static const float kStrandOneOff = 4.0f, kStrandOneWide = 0.3f;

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

// One segment's highlight: what the face shows the eye of it, over the strand's colour and pi. `foot`, `way` in the face's frame (z its
// normal, turned as `turn` says), `u0` to `u1` its lit piece; `s` the face, `wide` its look (pbr_look_lit's), `turn` how much it turns within
// the pixel (pbr_lit_on); `shares` how much of each of its two lobes the lamps bring (shade_lamp_share).
float3 rt_segment_shine(float3 foot, float3 way, float u0, float u1, float3 v, PbrSurface s, PbrLook wide, float2 turn, float2 shares, float r2, float reach2) {
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    const float r = sqrt(r2), p = max(length(foot), 0.03f * r);
    const float3 e = foot / p;
    const float x0 = atan2(u0, p), x1 = atan2(u1, p);
    const uint pieces = rt_arc_pieces(x1 - x0);
    const float across = (x1 - x0) / float(pieces);
    for (uint k = 0u; k < pieces; ++k) {
        const float low = x0 + across * float(k);
        // As wide a light as the line is thick, from where this piece lies (pbr_lit_on: the lobe and the light's face folded together).
        const PbrSurface lit = pbr_lit_on(s, r * cos(low + 0.5f * across) / p, turn);
        for (uint lobe = 0u; lobe < 2u; ++lobe) {
            const bool coat = lobe != 0u;
            const float share = coat ? shares.y : shares.x;
            if (!(share > 0.0f) || (coat && !(s.coat > 0.0f))) {
                continue;
            }
            const float ac = max(lit.coat_roughness * lit.coat_roughness, kPbrAlphaLeast);
            const RtPiece piece = rt_arc_piece(e, way, p, v, coat ? float2(ac, ac) : pbr_alphas(lit.roughness, lit.anisotropy), low, across, r2, reach2);
            sum += (coat ? pbr_light_coat(lit, wide, v, piece.l) : pbr_light_mirror(lit, wide, v, piece.l)) * (share * piece.weight);
        }
    }
    return sum * (r2 / max(u1 - u0, 1e-6f));
}

// How wide the narrowest lobe of a face is, for a strand's walk.
float rt_strand_lobe(PbrSurface s) {
    const float2 alphas = pbr_alphas(s.roughness, s.anisotropy);
    const float body = min(alphas.x, alphas.y);
    return 2.0f * (s.coat > 0.0f ? min(body, s.coat_roughness * s.coat_roughness) : body);
}

// The face as the strands' highlights take it: `to_eye` the way to the eye, `turn` its turn within the pixel, `shares` as rt_segment_shine's.
struct RtStrandFace {
    PbrSurface s;
    PbrLook wide;
    PbrTurn turn;
    float3 n, to_eye, v;  // v: to_eye in the face's frame
    float2 shares;
    float lobe;
};
RtStrandFace rt_strand_face(float3 n, float3 to_eye, PbrSurface s, PbrLook wide, PbrTurn turn, float2 shares) {
    RtStrandFace face;
    float3 unused;
    rt_in_frame(n, to_eye, n, face.v, unused);
    face.v = pbr_turned(face.v, turn);
    face.s = s;
    face.wide = wide;
    face.turn = turn;
    face.n = n;
    face.to_eye = to_eye;
    face.shares = shares;
    face.lobe = rt_strand_lobe(s);
    return face;
}
// What a segment of the list (a piece or a joint of the strand) brings, over the strand's colour.
float3 rt_strand_shine_under(uint first, uint count, uint piece_, float3 at, RtStrandFace face, float r2, float reach2) {
    const float3 n = face.n, to_eye = face.to_eye, v = face.v;
    const PbrSurface s = face.s;
    const PbrLook wide = face.wide;
    const PbrTurn turn = face.turn;
    const float2 shares = face.shares;
    float3 sum = float3(0.0f, 0.0f, 0.0f), unused;
    const float3 mirror = n * (2.0f * dot(n, to_eye)) - to_eye;
    uint until;
    RtStrandWalk walk = rt_strand_walk_under(first, count, piece_, mirror, face.lobe, kRtStrandFine, until);
    while (walk.piece < until) {
        const RtSeen seen = rt_strand_next(walk, at, r2, reach2);
        const RtSegmentLight lit = rt_segment_light(dot(seen.foot, seen.foot), dot(n, seen.foot), dot(n, seen.way), seen.s, seen.half_, r2, reach2);
        if (!(lit.share > 0.0f)) {
            continue;
        }
        // Small and far off the lobe it is one light at the middle of what it lays: the lobe hardly turns over it.
        const float3 one_ = rt_segment_place(seen, n, 0.5f * (lit.from + lit.to), sqrt(r2));
        const float far_ = max(length(one_), 1e-3f), across_ = 0.5f * (lit.to - lit.from) / far_;
        const float off_ = length(one_ / far_ - mirror) - across_;
        if (off_ > kStrandOneOff * face.lobe && across_ < kStrandOneWide * off_) {
            float3 l;
            rt_in_frame(n, to_eye, one_ / far_, unused, l);
            l = pbr_turned(l, turn);
            const PbrSurface by = pbr_lit_on(s, sqrt(r2) / far_, turn.by);
            sum += (pbr_light_mirror(by, wide, v, l) * shares.x + pbr_light_coat(by, wide, v, l) * shares.y) * (lit.share * seen.share / max(l.z, 0.01f));
            continue;
        }
        for (uint cut = 0u; cut < 2u; ++cut) {
            const RtSeen piece = rt_segment_piece(seen, n, sqrt(r2), cut);
            if (piece.half_ > 0.0f) {
                float3 foot, way;
                rt_in_frame(n, to_eye, piece.foot, unused, foot);
                rt_in_frame(n, to_eye, piece.way, unused, way);
                sum += rt_segment_shine(pbr_turned(foot, turn), pbr_turned(way, turn), piece.s - piece.half_, piece.s + piece.half_, v, s, wide, turn.by, shares, r2, reach2) *
                       (seen.share * piece.half_ / seen.half_);
            }
        }
    }
    return sum * kPbrPi;
}

#endif  // NEBULA_RT_STRAND_SHINE_HLSLI
