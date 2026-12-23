// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The unit sphere the tracer draws a particle bubble as (rt_glue.cpp rt_scene_items: a bubble effect's particles, each a
// traced sphere of the clear layer at its place and size): an icosahedron's 20 faces, each cut into four `cuts` times,
// every corner pushed out to the sphere. Its corners in threes, each face's turned outward (counter-clockwise seen from
// without), each corner's place its own normal.
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace galaxy::render::core {

// A bubble's sphere is cut by its size on the screen (its radius over its way from the eye, radians), so every one is a sphere
// and the many small ones cost little. An icosahedron's outline lies within 20 % of the radius (cuts 0: under a pixel below
// kRtBubbleMidAngle, some 6 pixels at 1440p), within 5 % at one cut (below kRtBubbleFineAngle, some 40 pixels), 2 % at two. Each
// corner's normal is the true sphere's, so its light and bending are the sphere's at any cut. A far one is held to
// kRtBubbleLeastAngle, about a pixel wide: smaller, the eye's ray met it on some frames and not others.
inline constexpr float kRtBubbleMidAngle = 0.004f, kRtBubbleFineAngle = 0.025f, kRtBubbleLeastAngle = 0.0004f;
inline unsigned rt_bubble_cuts(float angle) noexcept { return angle < kRtBubbleMidAngle ? 0u : angle < kRtBubbleFineAngle ? 1u : 2u; }

// A sprite of water drawn as drops (rt_effects.tsv shape drop, spray): a drop is one ball of kRtDropShare its half side, about its
// painted circle; a spray's cloud of dots is kRtSprayDrops balls in the ball of its half side, turned about the up axis by the way it
// flies (which gravity leaves as it was, so each particle keeps its own cloud), each its own share in radius. A fizz is the same cloud of
// air bubbles.
inline constexpr unsigned kRtSprayDrops = 7u;
inline constexpr float kRtDropShare = 0.45f;
inline constexpr float kRtSprayAt[kRtSprayDrops][4] = {{0.05f, 0.10f, 0.00f, 0.17f},  {0.62f, 0.18f, 0.10f, 0.12f},  {-0.35f, 0.55f, -0.30f, 0.09f},
                                                       {-0.55f, -0.25f, 0.35f, 0.13f}, {0.20f, -0.60f, -0.40f, 0.08f}, {0.10f, 0.30f, 0.70f, 0.11f},
                                                       {0.30f, -0.10f, -0.75f, 0.07f}};
// Drop `j` of `drops` of a sprite of half side `half` flying `way` (its place now less a game frame ago): its place about the
// sprite's and its radius.
inline void rt_spray_drop(unsigned drops, unsigned j, float half, const float way[3], float (&off)[3], float& radius) noexcept {
    if (drops <= 1u) {
        off[0] = off[1] = off[2] = 0.0f;
        radius = half * kRtDropShare;
        return;
    }
    const float turn = way[0] != 0.0f || way[2] != 0.0f ? std::atan2(way[0], way[2]) * 3.0f : 0.0f;
    const float c = std::cos(turn), s = std::sin(turn);
    const float* p = kRtSprayAt[j % kRtSprayDrops];
    off[0] = half * (c * p[0] + s * p[2]);
    off[1] = half * p[1];
    off[2] = half * (c * p[2] - s * p[0]);
    radius = half * p[3];
}

// The icosahedron's faces by its corners below, each counter-clockwise seen from without.
inline constexpr unsigned kRtIcosahedronFaces[20][3] = {{0, 11, 5}, {0, 5, 1},  {0, 1, 7},  {0, 7, 10}, {0, 10, 11},
                                                        {1, 5, 9},  {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8},
                                                        {3, 9, 4},  {3, 4, 2},  {3, 2, 6},  {3, 6, 8},  {3, 8, 9},
                                                        {4, 9, 5},  {2, 4, 11}, {6, 2, 10}, {8, 6, 7},  {9, 8, 1}};

inline std::vector<std::array<float, 3>> rt_sphere_corners(unsigned cuts) {
    using Point = std::array<float, 3>;
    const float t = (1.0f + std::sqrt(5.0f)) * 0.5f;
    const auto unit = [](Point p) {
        const float l = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
        return Point{p[0] / l, p[1] / l, p[2] / l};
    };
    const Point v[12] = {unit({-1, t, 0}), unit({1, t, 0}),  unit({-1, -t, 0}), unit({1, -t, 0}),
                     unit({0, -1, t}), unit({0, 1, t}),  unit({0, -1, -t}), unit({0, 1, -t}),
                     unit({t, 0, -1}), unit({t, 0, 1}),  unit({-t, 0, -1}), unit({-t, 0, 1})};
    std::vector<Point> corners;
    corners.reserve(std::size_t{60} << (2u * cuts));
    for (const auto& f : kRtIcosahedronFaces) {
        corners.insert(corners.end(), {v[f[0]], v[f[1]], v[f[2]]});
    }
    for (unsigned c = 0; c < cuts; ++c) {
        std::vector<Point> finer;
        finer.reserve(corners.size() * 4u);
        const auto middle = [&](const Point& a, const Point& b) { return unit({a[0] + b[0], a[1] + b[1], a[2] + b[2]}); };
        for (std::size_t k = 0; k + 2u < corners.size(); k += 3u) {
            const Point &a = corners[k], &b = corners[k + 1u], &d = corners[k + 2u];
            const Point ab = middle(a, b), bd = middle(b, d), da = middle(d, a);
            finer.insert(finer.end(), {a, ab, da, ab, b, bd, da, bd, d, ab, bd, da});
        }
        corners = std::move(finer);
    }
    return corners;
}

// The middle of an edge of a smooth surface, bent out from the straight edge to the surface its ends' places and unit
// normals describe (Phong tessellation at one half: a sphere's, to the second order). The same from either end, so two
// triangles that share the edge stay closed.
inline void rt_round_middle(const float a[3], const float na[3], const float b[3], const float nb[3], float out[3]) noexcept {
    float middle[3], to_a = 0.0f, to_b = 0.0f;
    for (unsigned k = 0; k < 3u; ++k) {
        middle[k] = 0.5f * (a[k] + b[k]);
        to_a += (middle[k] - a[k]) * na[k];
        to_b += (middle[k] - b[k]) * nb[k];
    }
    for (unsigned k = 0; k < 3u; ++k) {
        out[k] = middle[k] - 0.25f * (to_a * na[k] + to_b * nb[k]);
    }
}

// A piece of the code-drawn arena from word `at` to its end (`corners` places of 3 words, as many attributes of 6 — the
// unit normal first, then the colour and the coordinate — and a list of as many numbers), each triangle cut in four with
// its edges' middles bent out (rt_round_middle): the big soap bubble, whose own 24 sides showed as corners on its
// outline. Returns the piece's new corners, four times as many.
inline std::uint32_t rt_round_piece(std::vector<std::uint32_t>& words, std::size_t at, std::uint32_t corners) {
    struct Corner {
        float place[3], normal[3];
        std::uint32_t colour;
        float coordinate[2];
    };
    std::vector<Corner> old(corners);
    for (std::uint32_t c = 0; c < corners; ++c) {
        std::memcpy(old[c].place, &words[at + std::size_t{c} * 3u], 12u);
        std::memcpy(old[c].normal, &words[at + std::size_t{corners} * 3u + std::size_t{c} * 6u], 24u);
    }
    const auto middle = [](const Corner& a, const Corner& b) {
        Corner m = a;
        rt_round_middle(a.place, a.normal, b.place, b.normal, m.place);
        const float n[3] = {a.normal[0] + b.normal[0], a.normal[1] + b.normal[1], a.normal[2] + b.normal[2]};
        const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        for (unsigned k = 0; k < 3u && l > 0.0f; ++k) {
            m.normal[k] = n[k] / l;
        }
        for (unsigned k = 0; k < 2u; ++k) {
            m.coordinate[k] = 0.5f * (a.coordinate[k] + b.coordinate[k]);
        }
        return m;
    };
    std::vector<Corner> finer;
    finer.reserve(std::size_t{corners} * 4u);
    for (std::uint32_t c = 0; c + 2u < corners; c += 3u) {
        const Corner &a = old[c], &b = old[c + 1u], &d = old[c + 2u];
        const Corner ab = middle(a, b), bd = middle(b, d), da = middle(d, a);
        finer.insert(finer.end(), {a, ab, da, ab, b, bd, da, bd, d, ab, bd, da});
    }
    const auto made = static_cast<std::uint32_t>(finer.size());
    words.resize(at + std::size_t{made} * 10u);
    for (std::uint32_t c = 0; c < made; ++c) {
        std::memcpy(&words[at + std::size_t{c} * 3u], finer[c].place, 12u);
        std::memcpy(&words[at + std::size_t{made} * 3u + std::size_t{c} * 6u], finer[c].normal, 24u);
        words[at + std::size_t{made} * 9u + c] = c;
    }
    return made;
}

// A piece as made: cut and rounded where `round` asks (rt_round_piece). The raster draws the piece's own triangles and a
// vis word names one by its number, which the tracer reads in its structure; a cut piece holds other triangles under
// those numbers. Returns whether it does, for the item's flags (rt_walk.h rt_piece_flags).
inline bool rt_make_piece(std::vector<std::uint32_t>& words, std::size_t at, std::uint32_t& corners, bool round) {
    if (!round) {
        return false;
    }
    corners = rt_round_piece(words, at, corners);
    return true;
}

}  // namespace galaxy::render::core
