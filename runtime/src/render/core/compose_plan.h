// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The compose pass's inputs for a list (compose_rows_shape.h; the math is compose_rows.hlsl's): which blocks the pass
// makes, and their jobs, joint records, mixes, motions and inverse binds, packed once a list and again when its motions
// are first ready, and placed in the ring's kept region once each time (draw_walker.cpp); each walk writes its cameras
// at t and, where a world job reads them, their inverses.

#include "galaxy/render/affine.h"
#include "render/core/compose.h"
#include "render/core/frame_core.h"

#include <array>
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

// R5.7's cull bound (FRAME-MODEL 2.13): a world sphere (x, y, z, radius) that holds the box (lo, hi) under a joint at
// every t from 0 to 1 of its motion (affine_motion_at: the translation on a line, the turn on the sphere, the stretch on
// a line, or every value on a line), or under the joint alone when it has none. Through a view V it holds the sphere the
// walk tested on the CPU's rows at t (V times the joint, a billboard's turn included: compose.cpp keeps its columns'
// lengths): centre V * centre, radius radius * view_stretch(V). A still joint's centre is the box's own; a billboard's,
// and a moving joint's, the joint's place. The radius is negative where a value is not finite.
[[nodiscard]] std::array<float, 4> joint_bound(const AffineMotion* motion, const float (*joint)[4], bool billboard,
                                               const float lo[3], const float hi[3]) noexcept;
// An upper bound of a view's largest stretch (the root of Gershgorin's bound on the largest eigenvalue of V V^T, its 3x3
// part's): 1 for a turn, to the rounding.
[[nodiscard]] float view_stretch(const Affine34& view) noexcept;

// The rows a walk writes at its Constants::cameras_at: each camera at t, three rows, then where a world job reads them
// (now.compose_inverses) each one's inverse, the identity for one of no inverse (the walk's compose_world_rows then
// takes the joint as it is).
[[nodiscard]] std::size_t compose_camera_rows(const ListData& now) noexcept;
void write_compose_cameras(const ListData& now, const std::vector<Affine34>& cameras, float (*out)[4]) noexcept;

}  // namespace galaxy::render::core
