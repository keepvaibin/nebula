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
#include <vector>

namespace galaxy::render::core {

// The bubble's cuts: 80 faces, 240 corners. Each corner's normal is the true sphere's, so its light and its bending are
// the sphere's; its outline is within 4 % of the radius (a facet's middle sits at 0.96 of it at one cut), under a pixel
// for a bubble under 25 pixels across.
inline constexpr unsigned kRtBubbleCuts = 1u;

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

}  // namespace galaxy::render::core
