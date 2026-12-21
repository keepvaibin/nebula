// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A real Wii Remote's acceleration (wiimote_input.h: g, x out of its left side, y toward its expansion port, z out of
// its A face) as the game's lean (native_input.h Lean: right, forward, upright), by the tilt section the game names.
// The only place the remote's axes become the game's: no other device is written in them.

#include "galaxy/native_input.h"
#include "galaxy/tilt.h"

#include <cmath>

namespace galaxy::input::wiimote {

// The Star Ball is played with the remote held upright like a joystick, and its neutral leans the top this far away
// from the face.
inline constexpr float kStarBallNeutralDegrees = 10.0f;

// The lean `gravity` stands for. The Star Ball: x is the lean right, and y and z, taken about the neutral's 10
// degrees, are the upright and the forward. A Ray and anywhere else: the remote lies flat, pointing at the screen, so
// x, y and z are the lean's own.
[[nodiscard]] inline Lean lean_from_remote(tilt::Section section, const Gravity& gravity) noexcept {
    if (section != tilt::Section::StarBall) {
        return gravity;
    }
    constexpr float kNeutral = kStarBallNeutralDegrees * 3.14159265358979f / 180.0f;
    const float c = std::cos(kNeutral);
    const float s = std::sin(kNeutral);
    return {gravity[0], gravity[1] * s + gravity[2] * c, -(gravity[1] * c - gravity[2] * s)};
}

}  // namespace galaxy::input::wiimote
