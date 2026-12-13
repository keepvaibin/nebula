// SPDX-License-Identifier: GPL-3.0-only
// A stage's sky for a renderer: a cube of scene-linear light with all its levels (crates/nebula-import/src/cook/
// sky_hdr.rs draws it from the game's own sky, up to 4096 texels a face side) and its stars, which are no texels but
// points with a place and an illuminance, so they stay a pixel wide at every resolution. The pak's section (pbr_pak.h)
// describes it; its texels are a stream of their own, read for the stage that is loaded.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include "galaxy/render/pbr/pbr_pak.h"
#include "galaxy/render/pbr/surface_closure.h"

namespace galaxy::pbr {
// The placing on the cube and on the tracer's picture, the stars' spots and the discs: the shaders' own text.
#include "../../../../shaders/pbr/sky_core.hlsli"

struct SkyCube {
    static constexpr std::uint32_t kSideMost = 4096;
    static constexpr std::uint32_t kStarCells = kSkyStarCells;  // a face's cells a side

    std::uint32_t side = 0;
    float3 fill;                                // its mean light with its bodies left out, for what asks one number
    std::span<const std::uint32_t> texels;      // the whole stream
    std::span<const PakMip> mips;               // the largest level first
    std::span<const PakCell> cells;             // by face, row and column; none without stars
    std::span<const PakStar> stars;

    // A sky of an open pak and its stream, which starts at a word and stays for as long as this does. Nothing, with why:
    // the stream is not the sky's.
    static std::optional<SkyCube> attach(const PbrPak& pak, const PakSky& sky, std::span<const std::byte> stream, std::string& why);

    // A face's texels on a level, rows down: what a copy to a cube's subresource takes. `face` in D3D's and Vulkan's
    // order (+x -x +y -y +z -z).
    std::span<const std::uint32_t> face(std::uint32_t level, std::uint32_t face) const;
    // The light along a direction of the sky's own space, the nearest texel of a level (an even sky is even on each).
    float3 at(float3 toward, std::uint32_t level) const;
};

}  // namespace galaxy::pbr
