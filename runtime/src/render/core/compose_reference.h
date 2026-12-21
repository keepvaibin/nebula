// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The CPU compose the walk made until R5.8 (FRAME-MODEL 2.13's old path: a block's joints at t through its motions, then
// its rows, six per draw matrix), kept for the tests alone as the reference the compose pass (compose_rows.hlsl) is held
// to. No product target builds it.

#include "render/core/compose.h"
#include "render/core/frame_core.h"

#include <cstdint>

namespace galaxy::render::core::reference {

struct ComposeInput {
    const float (*joints)[4] = nullptr;  // three rows per joint
    const std::uint32_t* scale_flags = nullptr;
    const ModelTables* model = nullptr;  // null: each joint is one draw matrix
    std::uint32_t joint_count = 0u;
    const float (*view)[4] = nullptr;    // null: no camera over the joints
    const float (*base)[4] = nullptr;    // calc mode 2
    const float (*world_view)[4] = nullptr; // eye -> world for joints already in eye space
    const float* normal_scale = nullptr;
    // Envelopes' scratch (null: none): three rows and a byte per model joint, the bytes zeroed by the caller once for the
    // joints. Each joint's world rows times its inverse bind is made at its first mix and read by every later one, in this
    // call and the next with the same joints (an envelope mixes those products alone: the bits are the same either way).
    float (*skin)[4] = nullptr;
    std::uint8_t* skin_made = nullptr;
};

[[nodiscard]] inline std::uint32_t draw_matrices_of(const ComposeInput& in) noexcept {
    return in.model != nullptr ? in.model->draw_matrix_count : in.joint_count;
}

// `out` holds draw_matrices_of(in) * kRowsPerMatrix rows of four floats.
void compose_rows(const ComposeInput& in, float (*out)[4]) noexcept;

// The same matrices without the camera: what coordinates generated from world position and normal read.
void compose_world_rows(const ComposeInput& in, float (*out)[4]) noexcept;

// dst = a * b, a and b three rows of four, last row of each taken as 0 0 0 1.
void concat34(const float (*a)[4], const float (*b)[4], float (*dst)[4]) noexcept;

// A block's joints at t through its motions, `out` three rows each. An eye-space block's are eye matrices under `camera_t`.
void joints_at(const ListData& now, const NebulaFrameBlock& block, std::uint32_t block_index, float t, const Affine34* camera_t,
               float (*out)[4]) noexcept;

}  // namespace galaxy::render::core::reference
