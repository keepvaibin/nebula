// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A glowing part shaped as a cone of light (the game's flat translucent cones under a headlamp, a searchlight, a boss's
// eye), in two steps: its shape measured once in the mesh's own space (rt_cone_shape_of: when a model is registered,
// from its file's positions, or from a code-drawn mesh's vertices), then placed each frame by the matrix it is drawn
// under (rt_cone_place). Header-only: the registries (every renderer) measure, the tracer places.
//
// The shape: the vertices (`count` places of three floats `stride` bytes apart, the box `lo` to `hi`) measured along the
// box's longest side, each end's width the farthest of the vertices in the end's kRtConeBand of the length from that
// end's middle, and every vertex within the straight-sided surface between the two ends (its width there by the ends',
// lerped along the axis, kRtConeSlack of the wide end's width over): a shape fatter between its ends than a cone (a Star
// Bit, its spike tips at the middle; a spindle, a bulb) is none, whatever its ends. Placed: a cone where the wide end is at least kRtConeRatio times the narrow one (at least
// kRtConeNarrowest, in the world's units) and the length at least the wide end's radius: its apex the narrow end's
// middle and its way toward the wide end, taken to the world by `rows` (3 rows of 4), its radius at the apex, its length
// and its widening a unit along it. False for any other shape (a bulb, a ring, a rod: their glow stays a lamp about
// them). A model's cone was read only from a code-drawn mesh's vertices (the registry's live meshes), and no model's
// spotlight ever became one (C6: Kingfin's and Megaleg's eye beams, the mansions' glaring lights).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace galaxy::render::core {

inline constexpr float kRtConeBand = 0.15f, kRtConeRatio = 2.5f, kRtConeNarrowest = 5.0f, kRtConeSlack = 0.1f;
inline constexpr float kRtBeamMostSpread = 4.0f;  // a cone's half angle at most 76 degrees

struct RtConeShape {
    bool found = false;      // the box has a length and both ends hold vertices
    std::uint8_t axis = 0u;  // the box's longest side
    float apex_local[3]{};   // the narrow end's middle
    float run_local[3]{};    // toward the wide end along the axis (a unit)
    float narrow = 0.0f, wide = 0.0f, along = 0.0f;  // the ends' widths and the length, in the mesh's units
};

struct RtCone {
    float apex[3]{};
    float way[3]{};
    float radius = 0.0f, length = 0.0f, spread = 0.0f;
};

[[nodiscard]] inline RtConeShape rt_cone_shape_of(const unsigned char* vertices, std::uint32_t count, std::uint32_t stride,
                                                  const float lo[3], const float hi[3]) noexcept {
    RtConeShape shape;
    if (vertices == nullptr || count < 3u || stride < 12u) {
        return shape;
    }
    unsigned axis = 0u;
    for (unsigned c = 1u; c < 3u; ++c) {
        axis = hi[c] - lo[c] > hi[axis] - lo[axis] ? c : axis;
    }
    const float along_local = hi[axis] - lo[axis];
    if (!(along_local > 0.0f) || !std::isfinite(along_local)) {
        return shape;
    }
    const unsigned a1 = (axis + 1u) % 3u, a2 = (axis + 2u) % 3u;
    // Each end's middle across (the mean of its band's vertices), then its width about that middle.
    double middle[2][2]{};
    std::uint32_t in_band[2]{};
    const auto place = [&](std::uint32_t v, float p[3]) {
        std::memcpy(p, vertices + std::size_t{v} * stride, 3u * sizeof(float));
        return std::isfinite(p[0] + p[1] + p[2]);
    };
    const auto band_of = [&](const float p[3]) {
        const float t = (p[axis] - lo[axis]) / along_local;
        return t <= kRtConeBand ? 0 : t >= 1.0f - kRtConeBand ? 1 : -1;
    };
    for (std::uint32_t v = 0; v < count; ++v) {
        float p[3];
        if (!place(v, p)) {
            return shape;
        }
        const int b = band_of(p);
        if (b >= 0) {
            middle[b][0] += p[a1];
            middle[b][1] += p[a2];
            ++in_band[b];
        }
    }
    if (in_band[0] == 0u || in_band[1] == 0u) {
        return shape;
    }
    float width[2]{};
    for (int b = 0; b < 2; ++b) {
        middle[b][0] /= in_band[b];
        middle[b][1] /= in_band[b];
    }
    for (std::uint32_t v = 0; v < count; ++v) {
        float p[3];
        place(v, p);
        const int b = band_of(p);
        if (b >= 0) {
            const double d1 = p[a1] - middle[b][0], d2 = p[a2] - middle[b][1];
            width[b] = std::max(width[b], static_cast<float>(std::sqrt(d1 * d1 + d2 * d2)));
        }
    }
    const int narrow = width[0] <= width[1] ? 0 : 1, wide = 1 - narrow;
    // Within the cone between the ends: each vertex's distance from the line through the ends' middles at most the width
    // lerped from the narrow end's to the wide end's at its place along the axis (C6: Star Bits, fat between a spike tip
    // at one end and a spread of spikes at the other, read as cones and lit one way only).
    const float slack = kRtConeSlack * width[wide];
    for (std::uint32_t v = 0; v < count; ++v) {
        float p[3];
        place(v, p);
        const float from_lo = (p[axis] - lo[axis]) / along_local;
        const double t = narrow == 0 ? from_lo : 1.0f - from_lo;  // 0 at the narrow end, 1 at the wide
        const double c1 = middle[narrow][0] + (middle[wide][0] - middle[narrow][0]) * t;
        const double c2 = middle[narrow][1] + (middle[wide][1] - middle[narrow][1]) * t;
        const double d1 = p[a1] - c1, d2 = p[a2] - c2;
        const double allowed = width[narrow] + (width[wide] - width[narrow]) * t + slack;
        if (d1 * d1 + d2 * d2 > allowed * allowed) {
            return shape;
        }
    }
    shape.found = true;
    shape.axis = static_cast<std::uint8_t>(axis);
    shape.apex_local[axis] = narrow == 0 ? lo[axis] : hi[axis];
    shape.apex_local[a1] = static_cast<float>(middle[narrow][0]);
    shape.apex_local[a2] = static_cast<float>(middle[narrow][1]);
    shape.run_local[axis] = narrow == 0 ? 1.0f : -1.0f;
    shape.narrow = width[narrow];
    shape.wide = width[wide];
    shape.along = along_local;
    return shape;
}

[[nodiscard]] inline bool rt_cone_place(const RtConeShape& shape, const float (*rows)[4], RtCone& cone) noexcept {
    if (!shape.found || rows == nullptr) {
        return false;
    }
    const unsigned axis = shape.axis, a1 = (axis + 1u) % 3u, a2 = (axis + 2u) % 3u;
    // The rows' scale along the axis and across it (the world's units a unit of the mesh's).
    float scale[3]{};
    for (unsigned c = 0; c < 3u; ++c) {
        scale[c] = std::sqrt(rows[0][c] * rows[0][c] + rows[1][c] * rows[1][c] + rows[2][c] * rows[2][c]);
    }
    const float across = 0.5f * (scale[a1] + scale[a2]);
    const float r_narrow = shape.narrow * across, r_wide = shape.wide * across, length = shape.along * scale[axis];
    if (!(r_wide >= kRtConeRatio * std::max(r_narrow, kRtConeNarrowest)) || !(length >= r_wide) || !std::isfinite(r_wide + length)) {
        return false;
    }
    float size = 0.0f;
    for (unsigned r = 0; r < 3u; ++r) {
        cone.apex[r] = rows[r][0] * shape.apex_local[0] + rows[r][1] * shape.apex_local[1] + rows[r][2] * shape.apex_local[2] + rows[r][3];
        cone.way[r] = rows[r][0] * shape.run_local[0] + rows[r][1] * shape.run_local[1] + rows[r][2] * shape.run_local[2];
        size += cone.way[r] * cone.way[r];
    }
    size = std::sqrt(size);
    if (!(size > 1e-6f) || !std::isfinite(size + cone.apex[0] + cone.apex[1] + cone.apex[2])) {
        return false;
    }
    for (float& w : cone.way) {
        w /= size;
    }
    cone.radius = std::max(r_narrow, kRtConeNarrowest);
    cone.length = length;
    cone.spread = std::min((r_wide - r_narrow) / length, kRtBeamMostSpread);
    return true;
}

// Both steps at once (a code-drawn mesh, measured where it is placed).
[[nodiscard]] inline bool rt_cone_of(const unsigned char* vertices, std::uint32_t count, std::uint32_t stride, const float lo[3],
                                     const float hi[3], const float (*rows)[4], RtCone& cone) noexcept {
    return rt_cone_place(rt_cone_shape_of(vertices, count, stride, lo, hi), rows, cone);
}

}  // namespace galaxy::render::core
