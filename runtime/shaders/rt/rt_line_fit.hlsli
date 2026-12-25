// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The glowing lines' light on a small patch of a surface (rt_lines.hlsli: a quarter of a tile), as one smooth amount. A segment some way off lights the
// pixels of a patch alike but for a slope: over the place and over the normal. So those segments are summed at six points of the patch alone, and a pixel
// takes its light from the six (a first-order expansion of the light about the patch, as fast multipole methods and lightcuts take what is far; Walter et al.
// 2005). line_fit_off says how far off a segment would be so; one that is off by more than an eye can tell is summed at every pixel.
// A patch's points lie in five dimensions, its place over `room` and its normal's two ways over `turn`: the six are the corners of the regular simplex.
#ifndef NEBULA_RT_LINE_FIT_HLSLI
#define NEBULA_RT_LINE_FIT_HLSLI

static const uint kLineCorners = 6u;
struct LineCorner {
    float3 place;
    float2 turn;
};
LineCorner line_corner(uint n) {
    LineCorner corner;
    corner.place = n == 0u ? float3(1.0f, 0.0f, 0.0f) : float3(-0.2f, n == 1u ? 0.9797959f : -0.2449490f, n < 2u ? 0.0f : n == 2u ? 0.9486833f : -0.3162278f);
    corner.turn = float2(n < 3u ? 0.0f : n == 3u ? 0.8944272f : -0.4472136f, n < 4u ? 0.0f : n == 4u ? 0.7745967f : -0.7745967f);
    return corner;
}
// How much of corner `n` a pixel takes, `place` and `turn` its own in the patch; the six add up to 1.
float line_corner_share(uint n, float3 place, float2 turn) {
    const LineCorner corner = line_corner(n);
    return (1.0f + 5.0f * (dot(corner.place, place) + dot(corner.turn, turn))) / 6.0f;
}
// How far off a segment's light the six are at most, over the most it lays on any face there: by the way's bend over the patch, by its bend with the normal,
// and where the patch's horizon cuts its body, by the corner in n.l, as round as the body is thick (`r`). `rise` how far the patch leaves its own plane.
float line_fit_off(RtSeen seen, float3 n, float r, float room, float turn, float rise) {
    const float u0 = seen.s - seen.half_, u1 = seen.s + seen.half_, nearest = max(u0, min(u1, 0.0f)), p2 = dot(seen.foot, seen.foot), way = sqrt(p2 + nearest * nearest);
    const float a = dot(n, seen.foot + seen.way * u0), b = dot(n, seen.foot + seen.way * u1), low = min(a, b), high = max(a, b);
    const float slack = rise + turn * sqrt(p2 + max(u0 * u0, u1 * u1)) + seen.stray;
    if (high + slack <= -r) {
        return 0.0f;  // under it everywhere: no light at all
    }
    const float d = max(way - room, 0.25f * r), over = room / d;
    const float cut = low - slack < r ? min(slack * slack / (2.0f * r * d), slack / (2.0f * d)) : 0.0f;
    return 3.0f * over * over + 2.0f * over * turn + cut;
}

// A segment as it stands about one place: what it lays on a face there that all of it stands clear of is a product with the face's normal, so faces that turn a
// little at one place have its two integrals in common (four places of a patch serve its six points).
struct LineAround {
    RtSeen seen;
    float2 spans, ends;       // rt_strand_spans, and between what
    float nearest, p2, over;  // its place nearest to there; how far its line passes, squared; the reach's window
};
LineAround line_around(RtSeen seen, float r2, float reach2) {
    LineAround around;
    around.seen = seen;
    around.ends = float2(seen.s - seen.half_, seen.s + seen.half_);
    around.nearest = max(around.ends.x, min(around.ends.y, 0.0f));
    around.p2 = dot(seen.foot, seen.foot);
    around.spans = rt_strand_spans(around.ends.x, around.ends.y, around.p2, r2);
    const float far2 = around.nearest * around.nearest + around.p2;
    around.over = far2 < reach2 ? rt_reach_window(far2, reach2) : 0.0f;
    return around;
}
// What it lays on a face there that looks along `n`, as rt_strand_lay has it.
float line_around_lays(LineAround around, float3 n, float r2, float reach2) {
    const float h = dot(n, around.seen.foot), k = dot(n, around.seen.way);
    float share;
    if (min(h + k * around.ends.x, h + k * around.ends.y) >= sqrt(r2)) {
        share = min(max(h * around.spans.x + k * around.spans.y, 0.0f) * r2 / (2.0f * around.seen.half_), 1.0f) * around.over;
    } else {  // (the face cuts it)
        share = rt_segment_light(around.p2, h, k, around.seen.s, around.seen.half_, r2, reach2).share;
    }
    return share * around.seen.share;
}
// How far off the place of it is that lights that face most.
float line_around_way(LineAround around, float3 n, float r2) {
    const float best = rt_strand_brightest(around.ends.x, around.ends.y, around.nearest, dot(n, around.seen.foot), dot(n, around.seen.way), around.p2, r2);
    return max(length(rt_segment_place(around.seen, n, best, sqrt(r2))), 1.0f);
}

// The most a segment lays on any face within `room` of where it is seen from, over its line's light.
float line_faced(RtSeen seen, float r2, float room) {
    const float nearest = max(seen.s - seen.half_, min(seen.s + seen.half_, 0.0f)), clear_ = max(sqrt(dot(seen.foot, seen.foot) + nearest * nearest) - room - seen.stray, 0.0f);
    return seen.share * r2 / (clear_ * clear_ + r2);
}
// ---- Which segments a highlight takes. `most`: a bound on one's highlight, over what the surface mirrors (line_gloss): the lobe about `mirror` at the
// segment's place nearest to that way (`spread`: the way is any within so much of it), as wide (`sharp` to `dull`, GGX's alphas) as makes it brightest.
// `bent`: how much of that a joint, straight where its pieces stray from it, may have wrong: how far they stray over how far off the lobe's scale is there, from the nearest
// place of the patch (over the edge of a body `room` is wide, and all its pixels take the joints its nearest needs).
static const float kLineShows[3] = {0.0005f, 0.002f, 0.006f};  // of what the lines lay on a patch, by line_level: a segment that may be off by more is a near one
// Of what the lines show at a pixel, by line_level: a joint whose `most` is under kShineShows is left out; one whose `bent` is under kShineBends of it, or under
// kShineOwn of its own `most`, stands for its pieces (line_whole).
static const float kShineShows[3] = {0.002f, 0.002f, 0.002f}, kShineBends[3] = {0.02f, 0.05f, 0.1f}, kShineOwn[3] = {0.06f, 0.1f, 0.15f};
struct LineShines {
    float most, bent;
    float over;  // `most` over the square of the lobe's scale there: how fast it turns with the way (line_bends)
};
LineShines line_shines(RtSeen seen, float3 mirror, float spread, float sharp, float dull, float room, float r) {
    const float u0 = seen.s - seen.half_, u1 = seen.s + seen.half_, along = dot(mirror, seen.way), up = dot(mirror, seen.foot), p2 = dot(seen.foot, seen.foot);
    const float3 to = seen.foot + seen.way * (up > 0.0f ? max(u0, min(u1, p2 * along / up)) : (along > 0.0f ? u1 : u0));
    const float far_ = max(length(to), 1.0f), nearest = max(u0, min(u1, 0.0f));
    const float off = 0.5f * max(length(to / far_ - mirror) - spread - (room + seen.stray + r) / max(far_ - room - seen.stray, r), 0.0f);  // of the half vector
    const float a = max(sharp, min(off, dull)), lobe = a / (a * a + off * off);
    const float least = max(sqrt(p2 + nearest * nearest) - room - seen.stray, 0.0f);
    LineShines shines;
    shines.most = line_faced(seen, r * r, room) * lobe * lobe;
    shines.over = shines.most / (off * off + sharp * sharp);
    shines.bent = shines.most * seen.stray / sqrt((least * least + r * r) * (off * off + sharp * sharp));
    return shines;
}
// (Over all a face gives back, not its body alone: a metal's has next to none, and every far segment would count on it.)
float line_gloss(float mirrors, float body, float facing) {
    return mirrors / (4.0f * max(facing, 0.1f) * max(body + mirrors, 0.02f));
}
// Whether a joint stands for its pieces in a highlight: what it may have wrong is under what an eye can tell, or a small part of what it brings itself.
// `least`: what the lines show there, over this line's own light and line_gloss.
bool line_whole(RtSeen seen, LineShines shines, float least, float reach2, uint level) {
    return shines.bent <= max(kShineBends[level] * least, kShineOwn[level] * shines.most) && seen.half_ * seen.half_ <= kRtStrandWindow * kRtStrandWindow * reach2;
}

// The pixels that are worked out where one of each 2 x 2 is, about `pixel`: `base` and those a step `along` and `across` from it, the pixel `part` of a step from
// `base` in each. The same pixels in every frame, so a picture that stands still shows the same highlight in each. `thin`: every second 2 x 2 alone, as on a
// checkerboard of them whose steps lie aslant, one pixel in eight.
struct LineGrid {
    int2 base, along, across;
    float2 part;
};
LineGrid line_grid(int2 pixel, bool thin) {
    LineGrid grid;
    if (!thin) {
        grid.base = int2(pixel.x - (pixel.x & 1), pixel.y - (pixel.y & 1));
        grid.along = int2(2, 0);
        grid.across = int2(0, 2);
        grid.part = float2(float(pixel.x & 1), float(pixel.y & 1)) * 0.5f;
        return grid;
    }
    const int u = pixel.x + pixel.y, v = pixel.x - pixel.y;  // in quarters of the steps
    grid.base = int2(2 * ((u >> 2) + (v >> 2)), 2 * ((u >> 2) - (v >> 2)));
    grid.along = int2(2, 2);
    grid.across = int2(2, -2);
    grid.part = float2(float(u & 3), float(v & 3)) * 0.25f;
    return grid;
}
// The four about it, and how much it takes of each where all are of its face.
static const float kLineEnough = 0.45f;  // of those shares: a pixel that finds less is worked out itself
int2 line_from(LineGrid grid, uint k) {
    const int a = int(k & 1u), b = int(k >> 1u);
    return int2(grid.base.x + grid.along.x * a + grid.across.x * b, grid.base.y + grid.along.y * a + grid.across.y * b);
}
float line_share(LineGrid grid, uint k) {
    return ((k & 1u) != 0u ? grid.part.x : 1.0f - grid.part.x) * ((k >> 1u) != 0u ? grid.part.y : 1.0f - grid.part.y);
}
// How much of them lies in the pixel's own patch of 8 x 8.
float line_beside(LineGrid grid, int2 pixel) {
    float beside = 0.0f;
    for (uint k = 0u; k < 4u; ++k) {
        const int2 from = line_from(grid, k);
        beside += (from.x >> 3) == (pixel.x >> 3) && (from.y >> 3) == (pixel.y >> 3) ? line_share(grid, k) : 0.0f;
    }
    return beside;
}
// The pixels of a patch that are worked out where four stand for it.
bool line_stands(int2 pixel) {
    const int x = pixel.x & 7, y = pixel.y & 7;
    return (x == 1 || x == 6) && (y == 1 || y == 6);
}
// One of them by chance, near `pixel`: up to kLineAbout to either side by the two numbers `u` of [0, 1), and there the one its quarter of the patch has.
static const float kLineAbout = 16.0f;  // over so many pixels what the lines lay on a face is all but the same
int2 line_stander(int2 pixel, float2 u) {
    const int x = pixel.x + int(floor((2.0f * u.x - 1.0f) * kLineAbout)), y = pixel.y + int(floor((2.0f * u.y - 1.0f) * kLineAbout));
    return int2(x - (x & 7) + 1 + 5 * ((x >> 2) & 1), y - (y & 7) + 1 + 5 * ((y >> 2) & 1));
}

// The highest row a segment's walk down its line's tree has to look at (rt_lines.hlsl line_weigh), `top` the tree's. Where the walk before it on the same line
// settled all pieces up to `piece` (`on`), every joint over it that began before it was looked at then, and settled nothing.
uint line_row_from(bool on, uint piece, uint top) {
    return on && piece != 0u ? min(top, firstbitlow(piece)) : top;
}

// How far off a segment's highlight is at most where it is taken from four pixels of a patch of 8 x 8 (rt_lines.hlsli line_own), over what the surface mirrors:
// the half vector turns by no more than this over the patch (`turn` its normals', `room` its places' `eye` from the eye), and the lobe bends with the square of it.
// `kLineSmooth`: of what the lines show there, all segments together: under it four pixels stand for the patch; `kLinePairs`: under it one of each 2 x 2 does.
// At Ultra, at High, below (rt_lines.hlsli line_level): all but one patch in a thousand are off by no more than one, two and four and a half
// hundredths (rt_emitters_tests.cpp).
static const float kLineSmooth[3] = {0.02f, 0.15f, 0.5f}, kLinePairs[3] = {0.125f, 0.25f, 0.5f};
float line_bends(RtSeen seen, LineShines shines, float turn, float room, float eye) {
    const float nearest = max(seen.s - seen.half_, min(seen.s + seen.half_, 0.0f)), way = max(sqrt(dot(seen.foot, seen.foot) + nearest * nearest) - seen.stray - room, room);
    const float turns = turn + 0.5f * room * (1.0f / way + 1.0f / eye);
    return min(2.0f * shines.over * turns * turns, shines.most);
}

#endif
