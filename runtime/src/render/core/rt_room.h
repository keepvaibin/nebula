// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The light a closed room's own air carries, read from what the game lights a thing in it by. rt_reference_tests.cpp runs it.
#pragma once

#include <algorithm>
#include <cmath>

namespace galaxy::render::core {

// The mean light on a surface turned any way, one channel: the game's ambient colour everywhere, and its key light on the half
// turned to it (the colours add as they are written, 0 to 1, and stop at 1; light is the mean of what they show). The ambient
// alone is what the half turned from the key gets: a room lit by that was a third as bright as the game means it.
inline float rt_room_mean(float ambient, float key) {
    const auto light = [](float v) {
        v = std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
        return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
    };
    // Over a ball of ways the cosine to the key is spread evenly from -1 to 1.
    constexpr int kSteps = 8;
    float lit = 0.0f;
    for (int i = 0; i < kSteps; ++i) {
        lit += light(ambient + key * ((static_cast<float>(i) + 0.5f) / kSteps));
    }
    return 0.5f * (light(ambient) + lit / kSteps);
}

}  // namespace galaxy::render::core
