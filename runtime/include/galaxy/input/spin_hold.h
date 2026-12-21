// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A spin button held down, as the presses the game reads: one when it goes down and, with SPIN WHILE HELD on, another
// every kAgain seconds while it stays down. The game starts a spin on a press only when Mario can spin, so the presses in
// between do nothing.
#pragma once

#include <cstdint>

namespace galaxy::input {

class SpinHold {
public:
    // Longer than the six game frames a press counts as a swing for, so that each one starts a swing of its own.
    static constexpr double kAgain = 0.125;

    // Presses since the last call, at `now` seconds.
    std::uint8_t update(bool held, bool again, double now) noexcept {
        const bool pressed = held && (!held_ || (again && now - last_ >= kAgain));
        held_ = held;
        if (pressed) last_ = now;
        return pressed ? 1u : 0u;
    }

private:
    bool held_ = false;
    double last_ = 0.0;
};

}  // namespace galaxy::input
