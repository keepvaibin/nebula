// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The device's own sensors moving a controller that has no gyroscope (RuntimeSettings::device_motion, Android): which
// controller they move, and what that controller's tuning then is.
#pragma once

#include "galaxy/input_bindings.h"
#include "galaxy/runtime_settings.h"

#include <span>

namespace galaxy::input {

// One controller slot, as the host has it.
struct MotionPad {
    bool connected = false;
    bool own_gyro = false;       // it reports a gyroscope of its own
    bool second_player = false;  // co-star mode's player 2
};

// The slot the device's sensors move while the setting (`enabled`) is on, or -1. A real Wii Remote, the Phone and the keyboard modes never borrow; a
// player-1 controller with a gyroscope of its own keeps the device's sensors off (never both). Gravity is what tilts
// and shakes, so a device with no accelerometer lends nothing.
[[nodiscard]] constexpr int device_motion_pad(bool enabled, std::span<const MotionPad> pads, RuntimeInputMode mode, bool wii_remote,
                                              bool device_accelerometer) noexcept {
    if (!enabled || (mode != RuntimeInputMode::Auto && mode != RuntimeInputMode::Controller) || wii_remote || !device_accelerometer) {
        return -1;
    }
    int borrower = -1;
    for (std::size_t i = 0; i < pads.size(); ++i) {
        const MotionPad& pad = pads[i];
        if (!pad.connected || pad.second_player) continue;
        if (pad.own_gyro) return -1;
        if (borrower < 0) borrower = static_cast<int>(i);
    }
    return borrower;
}

// A controller's tuning on a device that lends its sensors: with the setting on, a family with no motion of its own
// points by the gyroscope and shakes the Wii Remote, at its gyro and shake sensitivities. Every other family, and every
// family with the setting off, is as it was.
[[nodiscard]] inline SchemeTuning device_motion_tuning(bool enabled, ControlScheme scheme, SchemeTuning tuning) noexcept {
    if (enabled && scheme_is_gamepad(scheme) && !scheme_has_motion(scheme)) {
        tuning.gyro_pointer = true;
        tuning.motion_shake = MotionShake::Remote;
    }
    return tuning;
}

[[nodiscard]] inline ControlsConfig device_motion_controls(bool enabled, ControlsConfig config) noexcept {
    for (std::size_t s = 0; s < kControlSchemeCount; ++s) {
        config.tuning[s] = device_motion_tuning(enabled, static_cast<ControlScheme>(s), config.tuning[s]);
    }
    return config;
}

// The device's sensors, on the screen's axes as it is turned (x right, y up, z out of the glass), in a controller's
// frame (switch_controller.h ImuSample: x right, y out of the face, z toward the player).
constexpr void screen_to_pad_axes(const float (&screen)[3], float (&pad)[3]) noexcept {
    pad[0] = screen[0];
    pad[1] = screen[2];
    pad[2] = -screen[1];
}

}  // namespace galaxy::input
