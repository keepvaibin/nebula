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

#endif
