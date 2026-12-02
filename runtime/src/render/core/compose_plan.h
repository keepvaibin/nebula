// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The compose pass's inputs for a list (compose_rows_shape.h; the math is compose_rows.hlsl's): which blocks the pass
// makes, and their jobs, joint records, mixes, motions and inverse binds, packed once a list and again when its motions
// are first ready, and placed in the ring's kept region once each time (draw_walker.cpp); each walk writes its cameras
// at t and, where a world job reads them, their inverses.

#include "galaxy/render/affine.h"
#include "render/core/compose.h"
#include "render/core/frame_core.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace galaxy::render::core {

// The blocks the pass makes (now.gpu_block): NEBULA_BLOCK_GPU_ROWS, in calc mode 0, 1 or 2, under a camera or in the
// eye's space, and no block whose rows the CPU reads (one whose normal rows another block
// copies, one with an item the reflection's occlusion reads), nor one that takes another's normal rows. `models`: each
// block's tables, or null. Returns how many.
std::uint32_t select_compose(ListData& now, const std::vector<const ModelTables*>& models);

// now.gpu_block's inputs into now.compose_inputs, now.compose_jobs and now.compose_inverses. `rows` and `world`: each
// block's rows and world rows from the walk's first. `moving`: a joint's motion stands for it (joints_at's rule), and a
// calc-mode-2 block's base is mixed with its pair's in `before`.
void pack_compose(ListData& now, const ListData* before, bool moving, const std::vector<const ModelTables*>& models,
                  const std::vector<std::uint32_t>& rows, const std::vector<std::uint32_t>& world);

// The rows a walk writes at its Constants::cameras_at: each camera at t, three rows, then where a world job reads them
// (now.compose_inverses) each one's inverse, the identity for one of no inverse (the walk's compose_world_rows then
// takes the joint as it is).
[[nodiscard]] std::size_t compose_camera_rows(const ListData& now) noexcept;
void write_compose_cameras(const ListData& now, const std::vector<Affine34>& cameras, float (*out)[4]) noexcept;

}  // namespace galaxy::render::core
