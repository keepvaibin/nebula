// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The device's own sensors moving a controller that has no gyroscope (RuntimeSettings::device_motion, Android): which
// controller they move, and what that controller's tuning then is.
#pragma once

#include "galaxy/pointer_control.h"
#include "galaxy/input_bindings.h"
#include "galaxy/runtime_settings.h"
#include "galaxy/switch_controller.h"

#include <atomic>
#include <span>

namespace galaxy::input {

// One controller slot, as the host has it.
struct MotionPad {
    bool connected = false;
    bool own_gyro = false;       // it reports a gyroscope of its own
    bool second_player = false;  // co-star mode's player 2
    bool built_in = false;       // part of the device itself (DeviceMotion.builtIn)
    ControlScheme scheme = ControlScheme::Xbox;
};

// Whether the game uses a gyroscope of this controller: it reports one and its family plays by motion. A pad of another
// family that reports one (an Xbox or generic pad, a handheld's built-in controls listed with the device's sensors) is
// as a pad without: the game reads nothing from it.
[[nodiscard]] constexpr bool game_uses_own_gyro(ControlScheme scheme, bool reports_one) noexcept {
    return reports_one && scheme_has_motion(scheme);
}

// The slot the device's sensors move under the setting (`use`), or -1. Auto lends to a built-in pad alone. A real Wii Remote, the Phone and the keyboard modes never borrow; a
// player-1 controller with a gyroscope of its own keeps the device's sensors off (never both). Gravity is what tilts
// and shakes, so a device with no accelerometer lends nothing.
[[nodiscard]] constexpr int device_motion_pad(DeviceMotionUse use, std::span<const MotionPad> pads, RuntimeInputMode mode, bool wii_remote,
                                              bool device_accelerometer) noexcept {
    if (use == DeviceMotionUse::Off || (mode != RuntimeInputMode::Auto && mode != RuntimeInputMode::Controller) || wii_remote || !device_accelerometer) {
        return -1;
    }
    int borrower = -1;
    for (std::size_t i = 0; i < pads.size(); ++i) {
        const MotionPad& pad = pads[i];
        if (!pad.connected || pad.second_player) continue;
        if (game_uses_own_gyro(pad.scheme, pad.own_gyro)) return -1;
        if (borrower < 0 && (use == DeviceMotionUse::On || pad.built_in)) borrower = static_cast<int>(i);
    }
    return borrower;
}

// The borrower's tuning: a family with no motion of its own points and shakes by its stand_in_ choices, at its own
// sensitivities. A family with motion (a pad whose own sensors Android does not give) plays by its own choices.
[[nodiscard]] inline SchemeTuning device_motion_tuning(ControlScheme scheme, SchemeTuning tuning) noexcept {
    if (scheme_is_gamepad(scheme) && !scheme_has_motion(scheme)) {
        tuning.gyro_pointer = tuning.stand_in_pointer;
        tuning.motion_shake = tuning.stand_in_shake;
    }
    return tuning;
}

// The controls while the family `lent` (a ControlScheme, or -1: none) has the device's sensors.
[[nodiscard]] inline ControlsConfig device_motion_controls(int lent, ControlsConfig config) noexcept {
    if (lent >= 0 && static_cast<std::size_t>(lent) < kControlSchemeCount) {
        config.tuning[lent] = device_motion_tuning(static_cast<ControlScheme>(lent), config.tuning[lent]);
    }
    return config;
}

// The host's word on what is lent now (SDL's thread writes; the game's thread and the menu read).
// Whether the finger is what points on a touch device (the game then draws no Star Pointer and asks for no aim): it
// moved the pointer last, or nothing else can point. The device's own gyroscope can (owner Gyro with no controller).
[[nodiscard]] constexpr bool finger_points(bool mouse, PointerSource owner, bool any_pad, bool wii_remote) noexcept {
    return !mouse && (owner == PointerSource::Mouse ||
                      (!any_pad && !wii_remote && owner != PointerSource::Keys && owner != PointerSource::Gyro));
}

inline std::atomic<int> g_lent_scheme{-1};
// Settings asked for the phone's pointer back at the middle: taken by the next controller read after the menu closes.
inline std::atomic<bool> g_recentre_asked{false};
inline std::atomic<bool> g_device_has_gyroscope{false};
inline std::atomic<bool> g_device_has_accelerometer{false};
inline std::atomic<bool> g_built_in_pad{false};  // a built-in controller is connected: what Auto goes by

// The device's sensors, on the screen's axes as it is turned (x right, y up, z out of the glass), in a controller's
// frame (switch_controller.h ImuSample: x right, y out of the face, z toward the player).
constexpr void screen_to_pad_axes(const float (&screen)[3], float (&pad)[3]) noexcept {
    pad[0] = screen[0];
    pad[1] = screen[2];
    pad[2] = -screen[1];
}

// How the device's sensors point and shake, for the phone's own pointer and for a controller they are lent to alike: the
// player looks at the screen that turns, so they point by its axes (MotionSettings::by_screen).
[[nodiscard]] constexpr switch_hid::MotionSettings device_motion_settings(bool pointer, float sensitivity, bool shake,
                                                                          std::uint8_t shake_sensitivity) noexcept {
    return {.shake = shake, .shake_sensitivity = shake_sensitivity, .gyro_pointer = pointer, .gyro_sensitivity = sensitivity, .by_screen = true};
}

}  // namespace galaxy::input
