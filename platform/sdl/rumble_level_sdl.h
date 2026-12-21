// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The motor value the SDL hosts hand SDL_RumbleGamepad (0..1, scaled to its 16 bits by the window, host_window_sdl.cpp):
// the game's level (a byte: native_game_rumble's strength, native_game_co_star_rumble's level) at the player's
// vibration strength, a percent (rumble.h: 10..100 from the controls, 0 with vibration off). A percent, not a byte:
// read as one of 255, full strength once ran the motors at 39% at most.
#pragma once

#include <cstdint>

namespace galaxy::sdl {

[[nodiscard]] constexpr float motor_level(std::uint8_t level, std::uint8_t strength_percent) noexcept {
    const unsigned percent = strength_percent > 100u ? 100u : strength_percent;
    return (static_cast<float>(level) / 255.0f) * (static_cast<float>(percent) / 100.0f);
}

}  // namespace galaxy::sdl
