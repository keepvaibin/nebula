// SPDX-FileCopyrightText: 2026 keepvaibin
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

// The blocks the pass makes (now.gpu_block): every block of joints in calc mode 0, 1 or 2, under a camera or in the eye's
// space, whose model (if any) has its joints. `models`: each block's tables, or null. Returns how many.
std::uint32_t select_compose(ListData& now, const std::vector<const ModelTables*>& models);

// now.gpu_block's inputs into now.compose_inputs, now.compose_jobs and now.compose_inverses. `rows` and `world`: each
// block's rows and world rows from the walk's first. `moving`: a joint's motion stands for it (the reference's joints_at), and a
// calc-mode-2 block's base is mixed with its pair's in `before`. `lights`: each light set's first row (its header) from
// the walk's first; each world light of a set under a camera gets a light job (compose::kJobLight). `pinned` (G2.6):
// blocks (1 each) packed as not moving, drawn at the step's pose, whose views a pointer move places.
void pack_compose(ListData& now, const ListData* before, bool moving, const std::vector<const ModelTables*>& models,
                  const std::vector<std::uint32_t>& rows, const std::vector<std::uint32_t>& world,
                  const std::vector<std::uint32_t>& lights, const std::vector<std::uint8_t>* pinned = nullptr);

// The world lights of the list's sets under a camera: the light jobs pack_compose makes.
[[nodiscard]] std::uint32_t world_lights(const NebulaFrameList& list) noexcept;

// The most bytes pack_compose can make of `list`'s inputs, known before the walk packs them: every block of joints the
// pass's, a world job and a shared normal job for each draw matrix, a motion for every joint and a base pair for every
// block. `models`: each block's model, or null. begin_walk_frame counts it where the matrix ring's kept region has no room
// for it, since the walk then copies the inputs into its frame (keep_compose_inputs).
[[nodiscard]] std::size_t compose_inputs_bound(const NebulaFrameList& list, const std::vector<const GpuModel*>& models) noexcept;

// R5.7's cull bound (FRAME-MODEL 2.13): a world sphere (x, y, z, radius) that holds the box (lo, hi) under a joint at
// every t from 0 to 1 of its motion (affine_motion_at: the translation on a line, the turn on the sphere, the stretch on
// a line, or every value on a line), or under the joint alone when it has none. Through a view V it holds the sphere the
// pass's rows hold at t (V times the joint, a billboard's turn included: the pass keeps its columns'
// lengths): centre V * centre, radius radius * view_stretch(V). A still joint's centre is the box's own; a billboard's,
// and a moving joint's, the joint's place. The radius is negative where a value is not finite.
[[nodiscard]] std::array<float, 4> joint_bound(const AffineMotion* motion, const float (*joint)[4], bool billboard,
                                               const float lo[3], const float hi[3]) noexcept;
// An upper bound of a view's largest stretch (the root of Gershgorin's bound on the largest eigenvalue of V V^T, its 3x3
// part's): 1 for a turn, to the rounding.
[[nodiscard]] float view_stretch(const Affine34& view) noexcept;

// The rows a walk writes at its Constants::cameras_at: each camera at t, three rows, then where a world job reads them
// (now.compose_inverses) each one's inverse, the identity for one of no inverse (the pass's world job then takes the
// joint as it is).
[[nodiscard]] std::size_t compose_camera_rows(const ListData& now) noexcept;
// `sky_tilt`: rows of a turn in the game's world (3 x 3) every sky centred on the camera takes before the view (the ray
// traced look's, rt_records.h rt_sky_tilt); null: none. A sky's jobs read camera rows of their own, after the others'.
void write_compose_cameras(const ListData& now, const std::vector<Affine34>& cameras, float (*out)[4], const float* sky_tilt = nullptr) noexcept;

}  // namespace galaxy::render::core
