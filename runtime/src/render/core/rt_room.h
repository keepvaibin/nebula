// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The light a closed room's own air carries, read from what the game lights a thing in it by. rt_reference_tests.cpp runs it.
#pragma once

#include <algorithm>
#include <cmath>

namespace galaxy::render::core {

// The light on a white ball in the room as the eye sees it in the game, one channel: its ambient colour everywhere, and its key light,
// which follows the camera, so that the side shown is the side it lights (the colours add as they are written, 0 to 1, and stop at 1).
// The mean over the ball's picture, where a face at the cosine c to the eye takes 2 c. By the mean of all its sides, half of them turned
// from the key and never seen, a room, Mario and the pipe in it had under half of what the game shows them by.
inline float rt_room_seen(float ambient, float key) {
    const auto light = [](float v) {
        v = std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
        return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
    };
    constexpr int kSteps = 16;
    float lit = 0.0f;
    for (int i = 0; i < kSteps; ++i) {
        const float c = (static_cast<float>(i) + 0.5f) / kSteps;
        lit += 2.0f * c * light(ambient + key * c);
    }
    return lit / kSteps;
}

}  // namespace galaxy::render::core
