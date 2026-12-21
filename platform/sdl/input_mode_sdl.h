// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The input mode's own devices on the SDL and Apple hosts: what the others gave is let go before the controls read it.
#pragma once

#include "galaxy/runtime_settings.h"
#include "sdl_host.h"

namespace galaxy::sdl {

inline void keep_input_mode_devices(InputState& state, galaxy::RuntimeInputMode mode) noexcept {
    using Mode = galaxy::RuntimeInputMode;
    if (mode != Mode::Auto && mode != Mode::KeyboardMouse) {
        const std::uint8_t mouse = state.keys.mouse;
        state.keys = {};
        state.keys.mouse = mouse;
    }
    if (mode != Mode::Auto && mode != Mode::Phone) {
        // The system's own HOME (Android's back gesture) comes the on-screen buttons' way and is every mode's.
        state.touch_buttons &= kTouchHome;
        state.touch_stick_x = 0.0f;
        state.touch_stick_y = 0.0f;
    }
    if (mode != Mode::Auto && mode != Mode::Controller) {
        state.pads.fill({});
        state.motion.fill({});
    }
    // The phone's own sensors (its tilt and shake) are the touch controls' remote: never a controller's or a keyboard's
    // mode's, where a hand holding the phone near a controller would spin Mario.
    if (mode != Mode::Auto && mode != Mode::Phone) {
        state.device_motion = {};
    }
}

}  // namespace galaxy::sdl
