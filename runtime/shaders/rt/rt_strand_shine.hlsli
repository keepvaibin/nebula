// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The highlight of a glowing line (rt_strand.hlsli) on a face, by the face's own lobes (surface_closure.hlsli: GGX, its shares, its coat). Each straight segment is
// one light, a capsule, worked out once for a lobe in closed form: the most representative point (Karis, "Real Shading in Unreal Engine 4", SIGGRAPH 2013).
//   Where it stands: the segment's place nearest to the way the face mirrors, one step on to the lobe's own nearest (a brushed lobe, and any at a flat look, is not
//     round about that way), then toward the mirrored way by the line's radius.
//   How bright it is there: GGX with a widened alpha, alpha' = alpha + r / 2d, and its energy normalisation (alpha / alpha')^2. The step by the radius and the
//     normalisation are one with the widening: GGX of alpha, taken at alpha / alpha' of the place's distance from the mirrored way and times (alpha / alpha')^2, is
//     GGX of alpha' at the place itself. (By the radius whole, as for a ball that shows all of the lobe, a line stands an eighth off and more.)
//   How much of the segment the lobe sees: Karis's share for a tube's length is 45 % off. Along the line GGX goes by 1 / g^2, g all but a square of the angle, and
//     between the segment's ends that has a closed integral (rt_lobe_line).
// Against the sum over the points of the line: a ring's highlight 0.5 % off, a rail's 3 %, all kinds 0.4 % in the sum; its place 0.01 radians (rt_emitters_tests.cpp).
// It asks no table and no texture, has no loop, and nothing of it is drawn by chance: a picture that stands still has the same highlight in every frame.
#ifndef NEBULA_RT_STRAND_SHINE_HLSLI
#define NEBULA_RT_STRAND_SHINE_HLSLI

#include "rt_strand.hlsli"
#include "rt_sampling.hlsli"  // rt_basis, RT_INOUT

// ---- The face as the lines' highlights take it: what the closure's lobes come to at one look (surface_closure.hlsli pbr_lit_on, pbr_look_lit, pbr_brushed and
// pbr_light_mirror in one), in the frame that turns most along x. A body's mirror and a clear coat are the same lobe with other numbers.
struct RtStrandLobe {
    float3 mirror;                 // what it sends back of even light at this look: its highlight's colour
    float base;                    // GGX's alpha as the surface has it
    float2 stretch, turn;          // of the alpha squared, along x and along y: a brushed lobe's, and what the surface's turn within the pixel adds
    float2 narrow2;                // one over the alphas' squares
    float2 shows, wide[3];         // its brightness over the mirror's, and how it goes with a light's width (rt_lobe_wide)
    float2 seen;                   // how much of either alpha's square the eye looks along
    float own;                     // the root of the alpha it does
};
struct RtStrandFace {
    float3 x, y, n;         // its frame
    float3 v;               // the way to the eye, in it
    RtStrandLobe body, coat;
    float2 shares;          // how much of each of the two the lamps bring (shade_lamp_share)
};
float2 rt_lobe_alphas(RtStrandLobe lobe, float even) {
    return float2(max(min(sqrt(lobe.stretch.x * even * even + lobe.turn.x), 1.0f), kPbrAlphaLeast), max(min(sqrt(lobe.stretch.y * even * even + lobe.turn.y), 1.0f), kPbrAlphaLeast));
}
// With a light `spread` wide (its radius over its distance).
float rt_lobe_even(RtStrandLobe lobe, float spread) {
    return min(lobe.base + 0.5f * spread, 1.0f);
}
// A lobe's highlight, as bright as it is (`shows`), in the colour the lobe mirrors at this look (`mirror`). The filters take highlights over what the surface
// mirrors, a channel at a time: what a dark channel of gold or red metal gains at a flat angle to the light stood there over a hundredth, five times the
// light its lobes see, and was laid on the pixels about it as coloured grain. By its brightness alone no channel is over that light.
float3 rt_in_its_colour(float3 shows, float3 mirror) {
    return mirror * (pbr_luminance(shows) / max(pbr_luminance(mirror), 1e-6f));
}
// The root of the alpha the eye looks along.
float rt_lobe_along(RtStrandLobe lobe, float2 a) {
    return sqrt(sqrt(lobe.seen.x * a.x * a.x + lobe.seen.y * a.y * a.y));
}
// How bright a lobe is over what it mirrors, x straight on and y what the edge adds, its boost with it, `along` the root of its alpha along the look: its share over
// what a lobe as wide sends back of even light there. A wider lobe loses more to its own bumps, and a brushed or a turning one sums to its share from every side.
float2 rt_lobe_shows(RtStrandLobe lobe, float3 f0, float3 rise, float nv, float along) {
    const float2 d = pbr_dfg(nv, along);
    const float3 boost = lobe.mirror / max(f0 * (d.x + d.y) + rise * d.y, float3(1e-4f, 1e-4f, 1e-4f));
    return float2(pbr_luminance(f0 * boost), pbr_luminance(rise * boost)) * (1.0f / max(pbr_luminance(lobe.mirror), 1e-6f));
}
// The same for a light its radius over its distance `spread` wide: the curve through four widths worked out once a pixel (rt_lobe_lit), 0.1 % off, 5 % at most.
float2 rt_lobe_wide(RtStrandLobe lobe, float spread) {
    const float by = rt_lobe_along(lobe, rt_lobe_alphas(lobe, rt_lobe_even(lobe, spread))) - lobe.own;
    return lobe.shows + (lobe.wide[0] + (lobe.wide[1] + lobe.wide[2] * by) * by) * by;
}
// All of the lobe but GGX itself for a light toward `l`, square to it: over the mirror's colour and over pi. `shows` its brightness, `a` its alphas with that light.
float rt_lobe_rest(float2 shows, float3 v, float3 l, float2 a) {
    const float high = max(l.z, 0.0f), edge = pbr_pow5(1.0f - sqrt(saturate(0.5f + 0.5f * dot(v, l))));  // (v.h)
    return max(shows.x + shows.y * edge, 0.0f) * pbr_smith(v.z, v.x, v.y, high, l.x, l.y, a.x, a.y) * high;
}

void rt_lobe_narrow(RT_INOUT(RtStrandLobe) lobe) {
    const float2 a = rt_lobe_alphas(lobe, lobe.base);
    lobe.narrow2 = float2(1.0f / (a.x * a.x), 1.0f / (a.y * a.y));
}
// The widths the lobe's brightness is worked out at beside its own, of the way from its alpha along the look to 1.
static const float3 kLobeWidths = float3(0.05f, 0.2f, 0.6f);
RtStrandLobe rt_strand_lobe(float3 mirror, float roughness, float anisotropy, float2 turn) {
    RtStrandLobe lobe;
    lobe.mirror = mirror;
    lobe.base = max(roughness * roughness, kPbrAlphaLeast);
    const float flat_ = 1.0f - 0.9f * abs(anisotropy);  // (pbr_alphas' aspect, squared)
    lobe.stretch = anisotropy > 0.0f ? float2(1.0f / flat_, flat_) : float2(flat_, 1.0f / flat_);
    lobe.turn = anisotropy == 0.0f ? float2(min(kPbrTurnShare * turn.x, kPbrTurnMost), min(kPbrTurnShare * turn.y, kPbrTurnMost)) : float2(0.0f, 0.0f);
    rt_lobe_narrow(lobe);
    lobe.shows = lobe.wide[0] = lobe.wide[1] = lobe.wide[2] = lobe.seen = float2(0.0f, 0.0f);
    lobe.own = 0.0f;
    return lobe;
}
// Its brightness at the look `v`, `f90` what it mirrors at the edge.
void rt_lobe_lit(RT_INOUT(RtStrandLobe) lobe, float3 f0, float3 f90, float3 v) {
    const float3 rise = f90 - f0;
    lobe.seen = float2(v.x * v.x + 5e-9f, v.y * v.y + 5e-9f) * (1.0f / (v.x * v.x + v.y * v.y + 1e-8f));
    lobe.own = rt_lobe_along(lobe, rt_lobe_alphas(lobe, lobe.base));
    const float alpha = lobe.own * lobe.own, room = max(1.0f - alpha, 0.01f);
    const float a = sqrt(alpha + kLobeWidths.x * room), b = sqrt(alpha + kLobeWidths.y * room), c = sqrt(alpha + kLobeWidths.z * room);
    const float2 own = rt_lobe_shows(lobe, f0, rise, v.z, lobe.own), at_a = rt_lobe_shows(lobe, f0, rise, v.z, min(a, 1.0f));
    const float2 at_b = rt_lobe_shows(lobe, f0, rise, v.z, min(b, 1.0f)), at_c = rt_lobe_shows(lobe, f0, rise, v.z, min(c, 1.0f));
    // Newton's way: the slopes between them, those' slopes, theirs.
    const float to_a = a - lobe.own, to_b = b - lobe.own;
    const float2 first = (at_a - own) * (1.0f / to_a), next = (at_b - at_a) * (1.0f / (b - a)), last = (at_c - at_b) * (1.0f / (c - b));
    const float2 bends = (next - first) * (1.0f / to_b), after = (last - next) * (1.0f / (c - a));
    lobe.shows = own;
    lobe.wide[2] = (after - bends) * (1.0f / (c - lobe.own));
    lobe.wide[1] = bends - lobe.wide[2] * (to_a + to_b);
    lobe.wide[0] = first - (bends - lobe.wide[2] * to_b) * to_a;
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
    const float3 one = float3(1.0f, 1.0f, 1.0f), at_look = float3(face.v.x, face.v.y, look.nv);
    face.body = rt_strand_lobe(look.mirror, s.roughness, s.anisotropy, turn.by);
    face.coat = rt_strand_lobe(one * look.coat, s.coat_roughness, 0.0f, float2(0.0f, 0.0f));
    face.shares = float2(shares.x, s.coat > 0.0f ? shares.y : 0.0f);
    rt_lobe_lit(face.body, look.mirror_f0, look.mirror_f90, at_look);
    if (s.coat > 0.0f) {
        rt_lobe_lit(face.coat, one * pbr_f0_of(s.coat_ior), one, at_look);
    }
    return face;
}
float3 rt_strand_framed(RtStrandFace face, float3 way) {
    return float3(dot(way, face.x), dot(way, face.y), dot(way, face.n));
}

// ---- A segment as a face sees it, about a place of it. An angle a from there goes by t = 2 tan(a / 2) / |turn|, so that all here is a ratio: the way at t is
// (l (1 - q) + turn t) / (1 + q) with q = turn2 t^2 / 4, and the line is far (1 + q) / (1 - q - along t) off there.
struct RtLineSeen {
    float3 l, turn;    // the way to the place; how it turns along the line, square to it
    float turn2;       // its square
    float2 ends;       // t of either end of what stands over the face
    float far_, along; // how far off the place is, and by how much of itself that grows with t there
    float lift;        // by how much it is seen higher over the face than the line's middle runs (rt_strand_raised)
};
float rt_line_end(RtLineSeen line_, float by) {  // `by` along the line from the place
    const float ahead = line_.far_ + by * line_.along, away = sqrt(ahead * ahead + by * by * line_.turn2);
    return ahead > 0.0f ? 2.0f * by / (ahead + away) : 2.0f * (away - ahead) / (by * line_.turn2);
}
float rt_line_far(RtLineSeen line_, float t) {
    const float q = 0.25f * line_.turn2 * t * t;
    return line_.far_ * (1.0f + q) / max(1.0f - q - line_.along * t, 1e-3f);
}
RtLineSeen rt_line_about(RtLineSeen line_, float t) {  // the same segment about its place at t
    const float q = 0.25f * line_.turn2 * t * t, whole = 1.0f / (1.0f + q);
    RtLineSeen there;
    there.lift = line_.lift;
    there.l = (line_.l * (1.0f - q) + line_.turn * t) * whole;
    there.turn = (line_.turn * (1.0f - q) - line_.l * (line_.turn2 * t)) * whole;
    there.turn2 = line_.turn2;
    there.ends = float2((line_.ends.x - t) / max(1.0f + 0.25f * line_.turn2 * t * line_.ends.x, 1e-4f), (line_.ends.y - t) / max(1.0f + 0.25f * line_.turn2 * t * line_.ends.y, 1e-4f));
    there.far_ = rt_line_far(line_, t);
    there.along = (line_.along * (1.0f - q) + line_.turn2 * t) / max(1.0f - q - line_.along * t, 1e-3f);
    return there;
}
// How bright one lobe shows the segment: over its mirror's colour, over pi and over the line's light for each unit of its length. `spread`: the line's radius over how
// far its nearest place is; all of the segment has the brightness of that width.
//   g = |N h|^2 / |h|^2, h the half vector and N one over the lobe's widths, is about g0 (1 + b t + c t^2) from the place on, the light's own falloff in it. With x the
//   way from its least on, in its own scale, the integral of 1 / (1 + x^2)^2 between two ends is by the angle D between the unit vectors (1, x) of either:
//   sin D cos^2(the angle half way) + (D - sin D) / 2, no difference of near numbers; the last is kLineBow's cube of the sine of D / 2, 0.6 % off at most.
static const float kLineBow[4] = {1.561f, -1.81148f, 1.39432f, -0.48019f};
static const float kLineRound = 0.125f;  // of turn2: what the masking and n.l add to c
static const float kLineBend = 0.1f;     // of turn2: c's least
static const float kLineClose = 0.5f;    // what a thick line close by brings a dull lobe over it, for alpha (r / d) (1 - n.l)
float rt_lobe_line(RtStrandLobe lobe, float3 v, RtLineSeen seen, float spread, float r2, float reach2) {
    const float r = sqrt(r2);
    // Its own nearest place: where the half vector, straight along the line, is least far from the normal by the lobe's widths.
    float3 h = seen.l + v;
    const float off = h.x * h.x * lobe.narrow2.x + h.y * h.y * lobe.narrow2.y, runs = h.x * seen.turn.x * lobe.narrow2.x + h.y * seen.turn.y * lobe.narrow2.y;
    const float turns = seen.turn.x * seen.turn.x * lobe.narrow2.x + seen.turn.y * seen.turn.y * lobe.narrow2.y, below = turns * h.z - runs * seen.turn.z;
    const float nearest = below > 1e-6f * turns * h.z ? (off * seen.turn.z - runs * h.z) / below : 0.0f;
    const RtLineSeen line_ = rt_line_about(seen, max(seen.ends.x, min(seen.ends.y, nearest)));
    const float2 a = rt_lobe_alphas(lobe, rt_lobe_even(lobe, r / line_.far_));
    // g from there on.
    const float3 narrow = float3(1.0f / a.x, 1.0f / a.y, 1.0f);
    h = line_.l + v;
    const float3 there = h * narrow, turn = line_.turn * narrow, bent = (v - line_.l) * narrow;
    const float h2 = max(dot(h, h), 1e-6f), g0 = max(dot(there, there), h2), slope = 2.0f * dot(line_.turn, v) / h2;
    const float thick = r2 / (line_.far_ * line_.far_ + r2), falls = thick * line_.along;  // (the falloff, d^2 / (d^2 + r^2) of an even angle)
    float b = 2.0f * dot(there, turn) / g0 - slope;
    float c = (dot(turn, turn) + 0.5f * line_.turn2 * dot(there, bent)) / g0 - line_.turn2 / h2 - b * slope + kLineRound * line_.turn2;
    c += falls * (0.5f * falls - b) + falls * line_.along * (0.5f - thick) - 0.5f * thick * line_.turn2;
    b -= falls;
    const float low = 0.25f * b * b;
    c = max(c, 2.0f * low + kLineBend * line_.turn2);
    const float least = 1.0f - low / c, scale = sqrt(c / least), start = 0.5f * b / c;
    const float x0 = (line_.ends.x + start) * scale, x1 = (line_.ends.y + start) * scale;
    const float c0 = 1.0f / sqrt(1.0f + x0 * x0), c1 = 1.0f / sqrt(1.0f + x1 * x1);
    // The angle between the ends, its half's cosine and sine: the greater by its root, the other by the whole's sine.
    const float cosine = c0 * c1 * (1.0f + x0 * x1), sine = c0 * c1 * (x1 - x0), greater = sqrt(0.5f + 0.5f * abs(cosine)), lesser = 0.5f * sine / greater;
    const float half_c = cosine >= 0.0f ? greater : lesser, half_s = cosine >= 0.0f ? lesser : greater;
    const float bow = kLineBow[0] + half_c * (kLineBow[1] + half_c * (kLineBow[2] + half_c * kLineBow[3]));
    const float sees = half_s * (c0 + c1) * (c0 + c1) / max(2.0f * half_c, 1e-12f) + half_s * half_s * half_s * bow;
    // The middle of what it sees: there its light comes from, and there the rest of the lobe is taken.
    const float middle = max(line_.ends.x, min(line_.ends.y, 0.5f * (c0 * c0 - c1 * c1) / max(sees, 1e-12f) / scale - start)), q = 0.25f * line_.turn2 * middle * middle;
    const float away = rt_line_far(line_, middle);
    float3 l = (line_.l * (1.0f - q) + line_.turn * middle) / (1.0f + q);
    const float high = l.z * away - line_.lift, stands = max(high + rt_strand_raised(high, r), 0.0f);
    l.z = min(stands / away, 1.0f);
    const float over = saturate(stands / r);  // (a body the face cuts shows by its height there over its thickness)
    const float close = 1.0f + kLineClose * sqrt(a.x * a.y) * min(r / away, 1.0f) * saturate(1.0f - l.z);
    const float peak = h2 * h2 / (kPbrPi * a.x * a.y * g0 * g0);
    return rt_lobe_rest(rt_lobe_wide(lobe, spread), v, l, a) * peak * (sees / (least * least * scale)) * ((1.0f - thick) / seen.far_) * rt_reach_window(away * away, reach2) * over * close;
}

// What one segment, as the place sees it, brings, over the strand's colour: what of it stands over the face, and where the face cuts its body, by the middle of
// what shows (rt_segment_place). `spread`: its radius over how far it is.
float3 rt_strand_shine_of(RtSeen seen, RtStrandFace face, float spread, float r2, float reach2) {
    const float3 none = float3(0.0f, 0.0f, 0.0f), foot = rt_strand_framed(face, seen.foot), way = rt_strand_framed(face, seen.way), mirrored = float3(-face.v.x, -face.v.y, face.v.z);
    const float r = sqrt(r2);
    const float2 over = rt_strand_between(seen.s - seen.half_, seen.s + seen.half_, foot.z, way.z, -r, 1e9f);
    if (!(over.y > over.x) || !(r2 > 0.0f)) {
        return none;
    }
    // Its place nearest to the way the face mirrors.
    const float along = dot(mirrored, way), up = dot(mirrored, foot);
    const float u = max(over.x, min(over.y, up > 0.0f ? max(dot(foot, foot), 1e-3f * r2) * along / up : along > 0.0f ? over.y : over.x));
    float3 to = foot + way * u;
    RtLineSeen line_;
    line_.lift = rt_strand_raised(to.z, r);
    to.z += line_.lift;
    line_.far_ = sqrt(max(dot(to, to), 1e-3f * r2));
    line_.l = to / line_.far_;
    line_.along = dot(line_.l, way);
    line_.turn = way - line_.l * line_.along;
    line_.turn2 = max(dot(way, way) - line_.along * line_.along, 1e-6f);
    line_.ends = float2(0.0f, 0.0f);
    line_.ends = float2(rt_line_end(line_, over.x - u), rt_line_end(line_, over.y - u));
    float3 sum = none;
    if (face.shares.x > 0.0f) {
        sum += face.body.mirror * (face.shares.x * rt_lobe_line(face.body, face.v, line_, spread, r2, reach2));
    }
    if (face.shares.y > 0.0f) {
        sum += face.coat.mirror * (face.shares.y * rt_lobe_line(face.coat, face.v, line_, spread, r2, reach2));
    }
    return sum * (kPbrPi * r2 * seen.share / (2.0f * seen.half_));
}

#endif  // NEBULA_RT_STRAND_SHINE_HLSLI
