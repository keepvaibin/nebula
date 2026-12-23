// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The lit panes of a wide glowing mesh whose surface is a scatter of small parts (a town's windows, one mesh of its model):
// what its lamps are made from (rt_glue.cpp rt_scene_items, core::rt_place_pane). Header-only: the registries (every
// renderer) gather, the tracer places.
//
// A pane is the mesh's faces that look one way (kRtPaneTurn) and lie near one another (within kRtPaneWide of its middle,
// kRtPaneDeep of that out of its plane), in the mesh's own units: their middle by surface, the way they face (their vertices' normals' side of
// them), their surface, and how far their farthest corner is from the middle. Where they are more than kRtPanesMost the
// width doubles until they fit, so no face is left out.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace galaxy::render::core {

inline constexpr float kRtPaneWide = 300.0f, kRtPaneDeep = 0.15f, kRtPaneTurn = 0.9f;
inline constexpr std::size_t kRtPanesMost = 512u;      // a mesh's
inline constexpr std::uint32_t kRtPaneCorners = 1u << 16u;  // a mesh of more is no scatter of windows: none

struct RtGlowPane {
    float at[3];
    float radius;
    float way[3];     // unit length
    float area;
    bool both_sides;  // no normal says which side is its front
};

// Whether a glowing mesh is such a scatter: its surface (-1 not known) under kGlowScattered of its box's longest side
// squared. The Star Festival's windows (mado_v, 312 and 58 metres across) are 0.004 and 0.012 of it, a lava sea 1.4. As an
// area light such a mesh was met by one gathered ray in some thousands, which brought a window's whole light each time: a
// yellow dot on Mario, on the flowers, on the stones (row 69).
inline constexpr float kGlowScattered = 0.02f;
[[nodiscard]] inline bool glow_scattered(const float lo[3], const float hi[3], float area) noexcept {
    const float longest = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]});
    return area >= 0.0f && std::isfinite(longest) && area < kGlowScattered * longest * longest;
}

// `places`: `count` places of three floats, 12 bytes apart; `normals`: as many, `normal_stride` bytes apart (null: none);
// `list`: `corners` corners, `corner_bytes` (2 or 4) each, three a face (null: each three places in turn). Empty where a
// place is no number, a corner names none, or there are too many.
inline std::vector<RtGlowPane> rt_glow_panes(const std::byte* places, const std::byte* normals, std::uint32_t normal_stride,
                                             std::uint32_t count, const std::byte* list, std::uint32_t corners, std::uint32_t corner_bytes) {
    const bool listed = list != nullptr && corners != 0u;
    corners = listed ? corners : count;
    if (places == nullptr || corners < 3u || corners > kRtPaneCorners || (listed && corner_bytes != 2u && corner_bytes != 4u)) {
        return {};
    }
    struct Face {
        float corner[3][3], at[3], way[3], area;
        bool front;  // its vertices' normals say which side it shows
    };
    std::vector<Face> faces;
    faces.reserve(corners / 3u);
    for (std::uint32_t c = 0; c + 2u < corners; c += 3u) {
        Face f{};
        float normal[3]{};
        for (std::uint32_t k = 0; k < 3u; ++k) {
            std::uint32_t v = c + k;
            if (listed && corner_bytes == 2u) {
                std::uint16_t s = 0u;
                std::memcpy(&s, list + std::size_t{v} * 2u, 2u);
                v = s;
            } else if (listed) {
                std::memcpy(&v, list + std::size_t{v} * 4u, 4u);
            }
            if (v >= count) {
                return {};
            }
            std::memcpy(f.corner[k], places + std::size_t{v} * 12u, 12u);
            float n[3]{};
            if (normals != nullptr) {
                std::memcpy(n, normals + std::size_t{v} * normal_stride, 12u);
            }
            for (unsigned r = 0; r < 3u; ++r) {
                normal[r] += std::isfinite(n[r]) ? n[r] : 0.0f;
                f.at[r] += f.corner[k][r] / 3.0f;
            }
        }
        float u[3], w[3];
        for (unsigned r = 0; r < 3u; ++r) {
            u[r] = f.corner[1][r] - f.corner[0][r];
            w[r] = f.corner[2][r] - f.corner[0][r];
        }
        const float out[3] = {u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
        const float twice = std::sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]);
        if (!std::isfinite(twice + f.at[0] + f.at[1] + f.at[2])) {
            return {};
        }
        if (!(twice > 1e-6f)) {
            continue;  // no surface
        }
        const float side = out[0] * normal[0] + out[1] * normal[1] + out[2] * normal[2];
        f.front = std::fabs(side) > 0.1f * twice;
        for (unsigned r = 0; r < 3u; ++r) {
            f.way[r] = (side < 0.0f ? -out[r] : out[r]) / twice;
        }
        f.area = 0.5f * twice;
        faces.push_back(f);
    }
    struct Gathered {
        double at[3], way[3], area;  // sums over its faces, by surface
        bool front;
    };
    std::vector<Gathered> panes;
    std::vector<std::size_t> in(faces.size());
    for (float wide = kRtPaneWide;; wide *= 2.0f) {
        panes.clear();
        bool fits = true;
        for (std::size_t n = 0; n < faces.size() && fits; ++n) {
            const Face& f = faces[n];
            std::size_t best = panes.size();
            double nearest = double{wide} * wide;
            for (std::size_t p = 0; p < panes.size(); ++p) {
                const Gathered& g = panes[p];
                const double size = std::sqrt(g.way[0] * g.way[0] + g.way[1] * g.way[1] + g.way[2] * g.way[2]);
                double turn = 0.0, deep = 0.0, far2 = 0.0;
                for (unsigned r = 0; r < 3u; ++r) {
                    const double off = f.at[r] - g.at[r] / g.area;
                    turn += f.way[r] * g.way[r];
                    deep += off * f.way[r];
                    far2 += off * off;
                }
                if (g.front == f.front && turn > double{kRtPaneTurn} * size && std::fabs(deep) < kRtPaneDeep * wide && far2 < nearest) {
                    nearest = far2;
                    best = p;
                }
            }
            if (best == panes.size()) {
                fits = panes.size() < kRtPanesMost;
                panes.push_back({{0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}, 0.0, f.front});
            }
            Gathered& g = panes[best];
            for (unsigned r = 0; r < 3u; ++r) {
                g.at[r] += double{f.at[r]} * f.area;
                g.way[r] += double{f.way[r]} * f.area;
            }
            g.area += f.area;
            in[n] = best;
        }
        if (fits) {
            break;
        }
        if (wide > 1e6f) {
            return {};  // faces every way: no scatter of windows
        }
    }
    std::vector<RtGlowPane> out(panes.size());
    for (std::size_t p = 0; p < panes.size(); ++p) {
        const Gathered& g = panes[p];
        const double size = std::sqrt(g.way[0] * g.way[0] + g.way[1] * g.way[1] + g.way[2] * g.way[2]);
        for (unsigned r = 0; r < 3u; ++r) {
            out[p].at[r] = static_cast<float>(g.at[r] / g.area);
            out[p].way[r] = static_cast<float>(g.way[r] / size);
        }
        out[p].radius = 0.0f;
        out[p].area = static_cast<float>(g.area);
        out[p].both_sides = !g.front;
    }
    for (std::size_t n = 0; n < faces.size(); ++n) {
        RtGlowPane& pane = out[in[n]];
        for (const auto& corner : faces[n].corner) {
            const float x = corner[0] - pane.at[0], y = corner[1] - pane.at[1], z = corner[2] - pane.at[2];
            pane.radius = std::max(pane.radius, std::sqrt(x * x + y * y + z * z));
        }
    }
    return out;
}

}  // namespace galaxy::render::core
