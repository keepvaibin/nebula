// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The maps a ray reads of a draw (rt_glue.cpp rt_scene_items, rt_mirror_sprites): a slot of every texture's array for each
// entry of the draw's table, from the pairs a walk writes there (texture_lists.h walk_list). The raster walks only the
// tables it draws, after the tracer's point for a blended draw, and a table no walk has named for a while gives its pairs
// up (Registries::retire_idle_tables). A draw out of the camera's sight, one far enough to be faded out or one drawn
// after the tracer's point then had none: its map and its surface record were gone from the reflections and the bounce
// light, and a cutout's shadow was a solid sheet. So the tracer walks a draw's table before it reads it; a table already
// walked in this walk costs a compare. Tested on the registries' own tables (gpu_sampler_tests.cpp).

#include "render/core/frame_core.h"

#include <cstddef>
#include <cstdint>

namespace galaxy::render::core {

// Whether the tracer walks the list of a draw's table itself. `arrays`: the draws read every texture from one array
// (bindless()). Without it they bind tables of their own, whose pairs RenderCore::walk_bound_tables writes: there the
// tracer walks only the draws it leaves out of the raster (`clear`), which nothing else walks.
[[nodiscard]] constexpr bool rt_walks_table(std::uint32_t textures, bool arrays, bool clear) noexcept {
    return textures != 0u && (arrays || clear);
}

// A draw's table, walked first where the tracer walks it. walk(id): RenderCore::walk_tables.
template <class Walk>
const TextureTable& rt_walked_table(Registries& registries, std::uint32_t textures, bool arrays, bool clear, Walk&& walk) {
    if (rt_walks_table(textures, arrays, clear)) {
        walk(textures);
    }
    return registries.table(textures);
}

// The map at entry `entry` of a walked table: its slot, or `none` where the table has no such entry, holds a target's
// picture there (the tracer takes none as a map) or a slot over `most`.
[[nodiscard]] inline std::uint32_t rt_table_map(const TextureTable& table, std::uint32_t entry, std::uint32_t most, std::uint32_t none) noexcept {
    const std::size_t at = std::size_t{entry} * 2u;
    return entry < table.count && at + 1u < table.list_pairs.size() && (table.list_pairs[at] & kTargetMap) == 0u && table.list_pairs[at] <= most
               ? table.list_pairs[at]
               : none;
}

}  // namespace galaxy::render::core
