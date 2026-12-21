// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The rows the vertex stage reads: six per draw matrix, three of its place and three of its normal, which the compose
// pass makes (compose_rows.hlsl); and what it reads of a registered model.

#include <nebula_frame_list.h>
#include <nebula_model.h>

#include <cstdint>

namespace galaxy::render::core {

inline constexpr std::uint32_t kRowsPerMatrix = 6u;

// What compose reads of a registered model; the game's block stays mapped while it is registered.
struct ModelTables {
    const NebulaModelJoint* joints = nullptr;
    const NebulaModelDrawMatrix* draw_matrices = nullptr;
    const NebulaModelEnvelope* envelopes = nullptr;
    const NebulaModelMix* mixes = nullptr;
    const float (*inverse_binds)[4] = nullptr;  // three rows per joint
    std::uint32_t draw_matrix_count = 0u;
    std::uint32_t joint_count = 0u;
    std::uint32_t inverse_bind_count = 0u;
    bool has_billboard = false;
    bool has_weighted = false;  // a draw matrix mixes joints (an envelope)
};

}  // namespace galaxy::render::core
