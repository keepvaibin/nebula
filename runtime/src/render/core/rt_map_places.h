// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Where a surface record's pictures lie, for the tracer: on the mesh's first coordinate (the vertex the tracer reads carries that one), on
// a later one of its own, or, for a light alone, at the thing's place in the world. rt_glue.cpp puts what this gives in the item table;
// rt_shade.hlsli rt_corners and rt_place_light read it.
#pragma once

#include "galaxy/render/pbr/surface_record.h"
#include "galaxy/render/gpu_types.h"

#include <nebula_model.h>

#include <array>
#include <cmath>
#include <cstdint>

namespace galaxy::render::core {

// A map word's bits 20-22 (surface_record.h): the mesh's coordinate from 0, or kRtMapByPlace, of the emission's map alone: the place in the
// world through the rows of the coordinate the draw reads it by (rt_shade.hlsli kMapByPlace; the importer's place_light.rs PLACE).
inline constexpr std::uint32_t kRtMapByPlace = 7u;
[[nodiscard]] constexpr std::uint32_t rt_map_coordinate(std::uint32_t word) noexcept {
    const bool tiled = (word >> 23u & 3u) == 3u || (word >> 25u & 3u) == 3u;  // those bits are a made picture's tiles, on the first
    return (word & pbr::kNoTexture) == pbr::kNoTexture || tiled ? 0u : word >> 20u & 7u;
}
// The mesh's coordinate a record's pictures lie by: its colour's (the importer keeps the others on it), 0 where it has none.
[[nodiscard]] constexpr std::uint32_t rt_record_coordinate(const pbr::SurfaceRecord& record) noexcept {
    const std::uint32_t n = rt_map_coordinate(record.words[11]);
    return n < kRtMapByPlace ? n : 0u;
}
// The material's coordinate its colour's picture is read through, from 1, where that is not the first its stages read a colour through
// (RtLook::base_coord, the one the file's record of the material names); 0: that one. The draw's rows of it move the picture: a
// saucer's brushed rim is read at a tenth of its map's length, a volcano's column at a seventh, and by the first colour's rows they were
// at the whole of it and at ten times.
[[nodiscard]] constexpr std::uint32_t rt_record_read_by(const pbr::SurfaceRecord& record) noexcept { return record.words[12] >> 27u & 15u; }
// The coordinate the tracer moves a draw's colour map by, from 1 (0: by none): its record's own where it says one, else `base`, the
// material's first colour's. A cutout's holes and the second layer's covers are the program's own map, which is read by `base`.
[[nodiscard]] constexpr std::uint32_t rt_colour_read_by(const pbr::SurfaceRecord& record, std::uint32_t base, bool second, bool cutout) noexcept {
    const std::uint32_t own = second || cutout ? 0u : rt_record_read_by(record);
    return own != 0u ? own : base;
}
// Whether a record's light is a ramp laid by the place.
[[nodiscard]] constexpr bool rt_record_lit_by_place(const pbr::SurfaceRecord& record) noexcept {
    constexpr std::uint32_t kSlotBits = (1u << 27u) - 1u;
    return (record.words[11] & kSlotBits) != record.words[14] && rt_map_coordinate(record.words[14]) == kRtMapByPlace;
}

// A mesh's later coordinates: each one's first byte in a vertex of its further stream (NebulaModelMeshCoord), kNone where it has none.
struct RtLaterCoordinates {
    static constexpr std::uint16_t kNone = 0xFFFFu;
    std::array<std::uint16_t, 8> at{kNone, kNone, kNone, kNone, kNone, kNone, kNone, kNone};
};
[[nodiscard]] inline RtLaterCoordinates rt_later_coordinates(const NebulaModelMesh& mesh) noexcept {
    RtLaterCoordinates out;
    for (std::uint32_t n = 1u; n < out.at.size(); ++n) {
        if (nebula_mesh_has_coord(&mesh, n) != 0 && nebula_mesh_coords(&mesh)[n].stream == 3u) {
            out.at[n] = nebula_mesh_coords(&mesh)[n].offset;
        }
    }
    return out;
}
// Item word 22: the first word of coordinate `n` in the mesh's arena (bits 0-27) and its words a vertex (28-31), as word 19 names the
// gains; 0 (the first coordinate) where the record asks for none past it, or the mesh has it not, or not where these bits reach.
[[nodiscard]] inline std::uint32_t rt_later_word(const RtLaterCoordinates& later, std::uint32_t n, gpu::Address further, std::uint32_t stride,
                                                 gpu::Address arena) noexcept {
    if (n == 0u || n >= later.at.size() || later.at[n] == RtLaterCoordinates::kNone || further < arena || further == 0u) {
        return 0u;
    }
    const gpu::Address at = further - arena + later.at[n];
    const bool reached = (at & 3u) == 0u && at / 4u < (gpu::Address{1} << 28u) && (stride & 3u) == 0u && stride >= 8u && stride / 4u < 16u;
    return reached ? static_cast<std::uint32_t>(at / 4u) | stride / 4u << 28u : 0u;
}

// The two rows a light laid by the place is read by, from its coordinate's three as the draw has them (program.hlsli divides the first
// two by the third): `out` the first two over the third, which has to be one number everywhere. A picture thrown from a point, whose
// third changes with the place, is no ramp by height: false.
[[nodiscard]] inline bool rt_place_rows(const float (&rows)[3][4], float (&out)[2][4]) noexcept {
    const float w = rows[2][3];
    if (rows[2][0] != 0.0f || rows[2][1] != 0.0f || rows[2][2] != 0.0f || !std::isfinite(w) || !(w >= 1e-6f || w <= -1e-6f)) {
        return false;
    }
    for (unsigned r = 0; r < 2u; ++r) {
        for (unsigned c = 0; c < 4u; ++c) {
            out[r][c] = rows[r][c] / w;
            if (!std::isfinite(out[r][c])) {
                return false;
            }
        }
    }
    return true;
}

}  // namespace galaxy::render::core
