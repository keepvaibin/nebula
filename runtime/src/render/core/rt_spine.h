#pragma once

// A model mesh's spine (GpuMesh::spine) and where its points stand as the mesh is drawn: what a glowing model part's chain
// of lamps is made from (rt_glue.cpp rt_scene_items, core::rt_glow_chain).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>

namespace galaxy::render::core {

inline constexpr std::size_t kMeshSpineMost = 64u;
// A mesh whose vertices name their own matrices keeps each matrix's vertices apart, so it needs more points.
inline constexpr std::size_t kMeshSpineMostPosed = 256u;

struct RtSpine {
    std::vector<float> points;            // three floats each, in the space of its matrix
    std::vector<std::uint32_t> matrices;  // one a point, its draw matrix; empty where the mesh has one
};

// The mesh's vertices gathered by cubic cell, a cell a 32nd of the longest side, grown until few enough cells hold them;
// each cell's mean. `matrices` (a uint32 a vertex, or null): vertices of two matrices never share a cell, their places
// being in two spaces. Empty where a position is no number.
inline RtSpine rt_mesh_spine(const std::byte* positions, const std::byte* matrices, std::uint32_t count, const float* min,
                             float longest) {
    struct Cell {
        double sum[3];
        std::uint32_t count;
    };
    const std::size_t most = matrices != nullptr ? kMeshSpineMostPosed : kMeshSpineMost;
    std::map<std::array<std::int64_t, 4>, Cell> cells;
    for (float cell = longest / 32.0f;; cell *= 2.0f) {
        cells.clear();
        const bool last = cell > 2.0f * longest;  // more matrices than cells allowed: one cell each
        bool fits = true;
        for (std::uint32_t v = 0; v < count && fits; ++v) {
            float p[3];
            std::memcpy(p, positions + std::size_t{v} * 12u, sizeof(p));
            if (!std::isfinite(p[0] + p[1] + p[2])) {
                return {};
            }
            std::uint32_t matrix = 0u;
            if (matrices != nullptr) {
                std::memcpy(&matrix, matrices + std::size_t{v} * 4u, sizeof(matrix));
            }
            std::array<std::int64_t, 4> key{std::int64_t{matrix}, 0, 0, 0};
            for (unsigned r = 0; r < 3u; ++r) {
                key[r + 1u] = static_cast<std::int64_t>(std::floor((p[r] - min[r]) / cell));
            }
            Cell& c = cells[key];
            for (unsigned r = 0; r < 3u; ++r) {
                c.sum[r] += p[r];
            }
            ++c.count;
            fits = last || cells.size() <= most;
        }
        if (fits) {
            break;
        }
    }
    RtSpine spine;
    spine.points.reserve(cells.size() * 3u);
    for (const auto& [key, c] : cells) {
        for (unsigned r = 0; r < 3u; ++r) {
            spine.points.push_back(static_cast<float>(c.sum[r] / c.count));
        }
        if (matrices != nullptr) {
            spine.matrices.push_back(static_cast<std::uint32_t>(key[0]));
        }
    }
    return spine;
}

// A spine of several matrices stood where it is drawn: each point under its own joint's rows (three rows of four floats a
// joint; `joint_of` gives a draw matrix's joint), written in the axes of the first point's joint without their scale, and
// `rows` set to carry them back, so core::rt_glow_chain reads it as one part that turns and moves with that joint. The
// RingBeamer's ring is drawn through three joints of three scales: all under one, it stood as three rings, at half, once
// and one and a half times the ring's radius (SH4). False where a joint is not there.
template <class JointOf>
inline bool rt_spine_posed(const RtSpine& spine, const float (*joints)[4], std::uint32_t joint_count, const JointOf& joint_of,
                           std::vector<float>& points, float (&rows)[3][4]) {
    const std::size_t count = spine.matrices.size();
    if (count == 0u || spine.points.size() != 3u * count || joints == nullptr) {
        return false;
    }
    const std::uint32_t first = joint_of(spine.matrices[0]);
    if (first >= joint_count) {
        return false;
    }
    const float (*reference)[4] = joints + 3u * first;
    float axes[3][3]{};  // axes[i]: the reference joint's i-th axis, unit length
    for (unsigned i = 0; i < 3u; ++i) {
        float axis[3] = {reference[0][i], reference[1][i], reference[2][i]};
        for (unsigned j = 0; j < i; ++j) {
            const float on = axis[0] * axes[j][0] + axis[1] * axes[j][1] + axis[2] * axes[j][2];
            for (unsigned r = 0; r < 3u; ++r) {
                axis[r] -= on * axes[j][r];
            }
        }
        const float length = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
        if (!(length > 1e-6f)) {  // a joint scaled to nothing: the world's axes serve
            for (unsigned a = 0; a < 3u; ++a) {
                for (unsigned r = 0; r < 3u; ++r) {
                    axes[a][r] = a == r ? 1.0f : 0.0f;
                }
            }
            break;
        }
        for (unsigned r = 0; r < 3u; ++r) {
            axes[i][r] = axis[r] / length;
        }
    }
    points.resize(3u * count);
    for (std::size_t p = 0; p < count; ++p) {
        const std::uint32_t joint = joint_of(spine.matrices[p]);
        if (joint >= joint_count) {
            return false;
        }
        const float (*m)[4] = joints + 3u * joint;
        float from[3];
        for (unsigned r = 0; r < 3u; ++r) {
            from[r] = m[r][3] - reference[r][3];
            for (unsigned c = 0; c < 3u; ++c) {
                from[r] += m[r][c] * spine.points[3u * p + c];
            }
        }
        for (unsigned i = 0; i < 3u; ++i) {
            points[3u * p + i] = from[0] * axes[i][0] + from[1] * axes[i][1] + from[2] * axes[i][2];
        }
    }
    for (unsigned r = 0; r < 3u; ++r) {
        for (unsigned i = 0; i < 3u; ++i) {
            rows[r][i] = axes[i][r];
        }
        rows[r][3] = reference[r][3];
    }
    return true;
}

}  // namespace galaxy::render::core
