// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// A kept strip's shape at a picture's time (FRAME-MODEL 2.12's kept meshes: ropes, trapezes, vines, the web, flags,
// ribbons, water plants, the flight trail, shadow polygons). The game hands a changed shape as a new mesh and names the
// one it replaces (NEBULA_ITEM_BEFORE_MESH). A picture between the two steps draws each corner on the line between them,
// as it draws the ring's vertices, so that the shape moves with the Mario who hangs on it and not a step ahead of him.
// No GPU, no Windows: tested offline (pairing_tests.cpp).
#include <nebula_frame_list.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace galaxy::render::core {

// A kept mesh's vertices and indices, as the registries keep them.
struct ShapeMesh {
    const std::byte* vertices = nullptr;
    std::uint32_t vertex_bytes = 0u, stride = 0u;
    const std::uint32_t* indices = nullptr;
    std::uint32_t index_count = 0u;
};

// The floats at a corner's start that move from step to step: its point, and a band record's side and front with it
// (VertexBand: the corner is point + side x + front y).
inline std::uint32_t shape_floats(const NebulaFrameItem& item) noexcept {
    return (item.flags & NEBULA_ITEM_BAND) != 0u ? 9u : 3u;
}

// Whether kept strip `now` has its corners in the draw `before` a list before: the mesh it names as its motion is that
// draw's, with as many indices. A shape that grew or changed otherwise shows its newest corners, as a ring draw does.
inline bool shape_pair_matches(const NebulaFrameItem& now, const NebulaFrameItem& before) noexcept {
    return (now.flags & NEBULA_ITEM_BEFORE_MESH) != 0u && now.ring_count == before.mesh && now.count == before.count;
}

// The corners one draw names, `count` indices from `first` in `mesh` and from `from_first` in `from`, the draw's pair a
// list before: corner by corner, `out` (vertices laid as `mesh`'s) takes the place at `t` on the line from `from`'s to
// `mesh`'s (0: `from`'s own, 1: `mesh`'s). A pair's corners need not stand in the same order in the two meshes (shadow
// polygons sorted far to near): each draw is paired with itself. False, `out` untouched, where either run leaves its
// mesh or the vertices are not laid alike.
inline bool blend_shape(const ShapeMesh& mesh, std::uint32_t first, const ShapeMesh& from, std::uint32_t from_first, std::uint32_t count,
                        std::uint32_t floats, float t, std::byte* out) noexcept {
    const std::uint32_t stride = mesh.stride;
    if (stride != from.stride || floats > 9u || std::size_t{floats} * 4u > stride || first > mesh.index_count ||
        count > mesh.index_count - first || from_first > from.index_count || count > from.index_count - from_first) {
        return false;
    }
    const std::uint32_t vertices = mesh.vertex_bytes / stride, from_vertices = from.vertex_bytes / stride;
    for (std::uint32_t c = 0u; c < count; ++c) {
        if (mesh.indices[first + c] >= vertices || from.indices[from_first + c] >= from_vertices) {
            return false;
        }
    }
    for (std::uint32_t c = 0u; c < count; ++c) {
        const std::uint32_t to = mesh.indices[first + c];
        float a[9], b[9];
        std::memcpy(a, from.vertices + std::size_t{from.indices[from_first + c]} * stride, std::size_t{floats} * 4u);
        std::memcpy(b, mesh.vertices + std::size_t{to} * stride, std::size_t{floats} * 4u);
        for (std::uint32_t f = 0u; f < floats; ++f) {
            b[f] = a[f] + (b[f] - a[f]) * t;
        }
        std::memcpy(out + std::size_t{to} * stride, b, std::size_t{floats} * 4u);
    }
    return true;
}

}  // namespace galaxy::render::core
