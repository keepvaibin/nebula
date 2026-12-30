// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The CONTROLS page's rows that change a setting: which of them a controller has, and what a step of each does to the draft.
// Every row here is one of galaxy/ui/settings_keys.inc by its name; settings_transaction_tests.cpp holds the two together.

#include "galaxy/runtime_settings.h"
#include "galaxy/input/device_motion.h"
#include "galaxy/input_bindings.h"
#include "galaxy/ui/settings_transaction.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace galaxy::ui {

enum class ControlsRow {
    InputMode,
    CoStar,  // runtime_settings co_star: the last of two or more controllers is a second player (input/co_star.h)
    Device,
    Binding,
    PointerSpeed,
    InvertPointerY,
    StickDeadzone,
    StickOuter,  // input_bindings.h SchemeTuning stick_outer, stick_curve, trigger_threshold (stick_shape.h)
    StickCurve,
    TriggerThreshold,
    PointerDeadzone,
    PointerHide,
    Vibration,
    VibrationStrength,
    MotionShake,
    ShakeSensitivity,
    Pointer,
    DeviceMotion,  // runtime_settings device_motion (Android): one value, on every controller's page (input/device_motion.h)
    GyroSensitivity,
    TouchSensitivity,
    WiimoteStatus,  // the Wii Remote modes: what the remote has and how it points (shown, not changed)
    PairJoyCon,
    ArrangeTouch,
    TouchSize,  // the phone's on-screen controls
    TouchOpacity,
    TouchVibration,
    TouchPlaces,
    ModAction,  // a mod's input action (services/input.md): its place in mod_actions::list
    Reset,
    PhonePointer,  // the phone's own motion while it is played by touch (Android; runtime_settings phone_*)
    PhoneGyroSensitivity,
    PhoneInvertX,
    PhoneInvertY,
    PhoneRecentre,  // a button: the gyroscope's pointer back to the middle once the menu has closed
    PhoneTilt,  // what steers the Star Ball and the ray: the device's tilt or the on-screen stick
    PhoneShake,
    PhoneShakeSensitivity,
    MouseShake,  // the keyboard and mouse's: a shake of the mouse or pen spins (input/impulses.h)
};

// What the controller being set up has: its family's sensors, less what this one lacks.
struct ControlsSensors {
    bool sensors = false;
    bool gyro = false;
    bool touch = false;
    bool own_gyro = false;   // this controller reports a gyroscope of its own (used only by input::game_uses_own_gyro)
    bool device = false;     // this device can lend its own sensors to a controller (Android)
    bool device_on = false;  // and the player has asked it to (RuntimeSettings::device_motion)
    bool device_gyroscope = true;
    bool stands_in = false;  // the rows set SchemeTuning's stand_in_ choices (with_device_motion)
};

// `have` with what the device lends: a controller whose own gyroscope the game does not use, while the setting is on, has the
// device's sensors, and their rows.
inline ControlsSensors with_device_motion(input::ControlScheme scheme, ControlsSensors have) {
    if (have.device && have.device_on && input::scheme_is_gamepad(scheme) && !input::game_uses_own_gyro(scheme, have.own_gyro)) {
        have.sensors = true;
        have.gyro = have.device_gyroscope;
        have.stands_in = !input::scheme_has_motion(scheme);
    }
    return have;
}

// The Pointer row's motion source and the Motion Shake row's choice, as the rows show and set them.
inline bool pointer_by_gyro(const input::SchemeTuning& tuning, const ControlsSensors& have) {
    return have.stands_in ? tuning.stand_in_pointer : tuning.gyro_pointer;
}
inline input::MotionShake shake_of(const input::SchemeTuning& tuning, const ControlsSensors& have) {
    return have.stands_in ? tuning.stand_in_shake : tuning.motion_shake;
}

// BUTTON SIZE's steps, in percent; 0 (Auto): as large as the game makes them for this screen. Kept for the screen as it
// is now: each size and turn of a screen has its own.
inline constexpr unsigned kTouchSizes[] = {0u,   40u,  50u,  60u,  70u,  80u,  90u,  100u,
                                           110u, 120u, 130u, 140u, 150u, 160u, 180u, 200u};

// The rows under a controller's bindings.
inline std::vector<ControlsRow> controls_tail_rows(input::ControlScheme scheme, const input::SchemeTuning& tuning,
                                                   const ControlsSensors& given) {
    const ControlsSensors have = with_device_motion(scheme, given);
    std::vector<ControlsRow> rows{ControlsRow::PointerSpeed, ControlsRow::InvertPointerY};
    if (!input::scheme_is_gamepad(scheme)) rows.push_back(ControlsRow::MouseShake);
    if (input::scheme_is_gamepad(scheme)) {
        rows.push_back(ControlsRow::StickDeadzone);
        rows.push_back(ControlsRow::StickOuter);
        rows.push_back(ControlsRow::StickCurve);
        rows.push_back(ControlsRow::TriggerThreshold);
        rows.push_back(ControlsRow::PointerDeadzone);
        rows.push_back(ControlsRow::PointerHide);
        // A generic controller has no standard motor report: no vibration.
        if (scheme != input::ControlScheme::Generic) {
            rows.push_back(ControlsRow::Vibration);
            rows.push_back(ControlsRow::VibrationStrength);
        }
    }
    // The pointer's source where the controller has more than its stick, each source's sensitivity while it points.
    if (have.gyro || have.touch) rows.push_back(ControlsRow::Pointer);
    if (have.device && input::scheme_is_gamepad(scheme)) rows.push_back(ControlsRow::DeviceMotion);
    if (pointer_by_gyro(tuning, have) && have.gyro) rows.push_back(ControlsRow::GyroSensitivity);
    if (tuning.touch_pointer && have.touch) rows.push_back(ControlsRow::TouchSensitivity);
    if (have.sensors) {
        rows.push_back(ControlsRow::MotionShake);
        rows.push_back(ControlsRow::ShakeSensitivity);
    }
    rows.push_back(ControlsRow::Reset);
    return rows;
}

// The phone page's motion rows, by what the device has.
inline std::vector<ControlsRow> phone_motion_rows(const RuntimeSettings& settings, bool gyroscope, bool accelerometer) {
    std::vector<ControlsRow> rows;
    if (gyroscope && accelerometer) {
        rows.push_back(ControlsRow::PhonePointer);
        if (settings.phone_gyro_pointer) {
            rows.push_back(ControlsRow::PhoneGyroSensitivity);
            rows.push_back(ControlsRow::PhoneInvertX);
            rows.push_back(ControlsRow::PhoneInvertY);
            rows.push_back(ControlsRow::PhoneRecentre);
        }
    }
    if (accelerometer) {
        rows.push_back(ControlsRow::PhoneTilt);
        rows.push_back(ControlsRow::PhoneShake);
        if (settings.phone_shake) rows.push_back(ControlsRow::PhoneShakeSensitivity);
    }
    return rows;
}

// `delta` steps of one of them. False: another kind of row.
inline bool change_phone_motion(ControlsRow row, RuntimeSettings& settings, int delta) {
    switch (row) {
    case ControlsRow::PhonePointer: settings.phone_gyro_pointer = !settings.phone_gyro_pointer; return true;
    case ControlsRow::PhoneGyroSensitivity: {
        const float steps = settings.phone_gyro_sensitivity / 0.1f;
        const float from = delta > 0 ? std::floor(steps + 1e-3f) : std::ceil(steps - 1e-3f);
        settings.phone_gyro_sensitivity = std::clamp((from + static_cast<float>(delta)) * 0.1f, 0.2f, 5.0f);
        return true;
    }
    case ControlsRow::PhoneInvertX: settings.phone_invert_pointer_x = !settings.phone_invert_pointer_x; return true;
    case ControlsRow::PhoneInvertY: settings.phone_invert_pointer_y = !settings.phone_invert_pointer_y; return true;
    case ControlsRow::PhoneTilt: settings.phone_tilt = !settings.phone_tilt; return true;
    case ControlsRow::PhoneShake: settings.phone_shake = !settings.phone_shake; return true;
    case ControlsRow::PhoneShakeSensitivity:
        settings.phone_shake_sensitivity = static_cast<unsigned>(std::clamp(
            static_cast<int>(settings.phone_shake_sensitivity) + delta, 1, static_cast<int>(input::kShakeSensitivitySteps)));
        return true;
    default: return false;
    }
}

// The motion rows taken out of a controller's tail, for the top of the page: only where the page has DEVICE MOTION
// (a device with sensors to lend), else none and the tail as it is.
inline std::vector<ControlsRow> lift_motion_rows(std::vector<ControlsRow>& tail) {
    std::vector<ControlsRow> top;
    if (std::find(tail.begin(), tail.end(), ControlsRow::DeviceMotion) == tail.end()) return top;
    const auto motion = [](ControlsRow row) {
        return row == ControlsRow::DeviceMotion || row == ControlsRow::Pointer || row == ControlsRow::GyroSensitivity ||
               row == ControlsRow::InvertPointerY || row == ControlsRow::TouchSensitivity || row == ControlsRow::MotionShake ||
               row == ControlsRow::ShakeSensitivity;
    };
    for (const ControlsRow row : tail) {
        if (motion(row)) top.push_back(row);
    }
    std::erase_if(tail, motion);
    return top;
}

// `delta` steps of a row that sets a controller's tuning. False: another kind of row.
inline bool change_tuning(ControlsRow row, input::SchemeTuning& tuning, const ControlsSensors& have, int delta) {
    const auto step = [delta](unsigned value, unsigned count) {
        return static_cast<unsigned>(std::clamp(static_cast<int>(value) + delta, 0, static_cast<int>(count) - 1));
    };
    // A value between steps (a default such as the trigger's 96 of 255, a hand-edited file) moves to the next step in
    // the direction pressed, never past it.
    const auto step_float = [delta](float value, float increment, float lo, float hi) {
        const float steps = value / increment;
        const float from = delta > 0 ? std::floor(steps + 1e-3f) : delta < 0 ? std::ceil(steps - 1e-3f) : std::round(steps);
        return std::clamp((from + static_cast<float>(delta)) * increment, lo, hi);
    };
    switch (row) {
    case ControlsRow::PointerSpeed: tuning.pointer_speed = step_float(tuning.pointer_speed, 0.2f, 0.2f, 6.0f); return true;
    case ControlsRow::InvertPointerY: tuning.invert_pointer_y = !tuning.invert_pointer_y; return true;
    case ControlsRow::MouseShake: tuning.mouse_shake = static_cast<std::uint8_t>(step(tuning.mouse_shake, 4u)); return true;
    case ControlsRow::StickDeadzone: tuning.stick_deadzone = step_float(tuning.stick_deadzone, 0.02f, 0.0f, 0.5f); return true;
    case ControlsRow::StickOuter: tuning.stick_outer = step_float(tuning.stick_outer, 0.02f, 0.5f, 1.0f); return true;
    case ControlsRow::StickCurve: tuning.stick_curve = step_float(tuning.stick_curve, 0.1f, 1.0f, 3.0f); return true;
    case ControlsRow::TriggerThreshold:
        tuning.trigger_threshold = step_float(tuning.trigger_threshold, 0.05f, 0.05f, 0.95f);
        return true;
    case ControlsRow::PointerDeadzone:
        tuning.pointer_deadzone = step_float(tuning.pointer_deadzone, 0.02f, 0.0f, 0.5f);
        return true;
    case ControlsRow::PointerHide:
        tuning.pointer_hide_seconds = step_float(tuning.pointer_hide_seconds, 1.0f, 0.0f, 30.0f);
        return true;
    case ControlsRow::Vibration: tuning.vibration = !tuning.vibration; return true;
    case ControlsRow::VibrationStrength: {
        // 10..100 percent in steps of 10 (rumble.h).
        const unsigned index = std::min(9u, (std::max<unsigned>(tuning.rumble, 10u) - 5u) / 10u);
        tuning.rumble = static_cast<std::uint8_t>(10u + step(index, 10u) * 10u);
        return true;
    }
    case ControlsRow::MotionShake:
        (have.stands_in ? tuning.stand_in_shake : tuning.motion_shake) =
            static_cast<input::MotionShake>(step(static_cast<unsigned>(shake_of(tuning, have)), 3u));
        return true;
    case ControlsRow::ShakeSensitivity:
        tuning.shake_sensitivity =
            static_cast<std::uint8_t>(step(tuning.shake_sensitivity - 1u, input::kShakeSensitivitySteps) + 1u);
        return true;
    case ControlsRow::Pointer: {
        // Its sources by the controller's sensors: bit 0 motion, bit 1 the touchpad.
        std::vector<unsigned> choices{0u};
        if (have.gyro) choices.push_back(1u);
        if (have.touch) choices.push_back(2u);
        if (choices.size() == 3u) choices.push_back(3u);
        const unsigned current = (pointer_by_gyro(tuning, have) && have.gyro ? 1u : 0u) | (tuning.touch_pointer && have.touch ? 2u : 0u);
        unsigned index = 0u;
        for (unsigned i = 0; i < choices.size(); ++i) {
            if (choices[i] == current) index = i;
        }
        const unsigned next = choices[step(index, static_cast<unsigned>(choices.size()))];
        (have.stands_in ? tuning.stand_in_pointer : tuning.gyro_pointer) = (next & 1u) != 0u;
        tuning.touch_pointer = (next & 2u) != 0u;
        return true;
    }
    case ControlsRow::GyroSensitivity:
        tuning.gyro_sensitivity = step_float(tuning.gyro_sensitivity, 0.1f, 0.2f, 5.0f);
        return true;
    case ControlsRow::TouchSensitivity:
        tuning.touch_sensitivity = step_float(tuning.touch_sensitivity, 0.1f, 0.2f, 5.0f);
        return true;
    default: return false;
    }
}

// The same of the phone's on-screen controls.
inline bool change_touch(ControlsRow row, TouchChoices& touch, int delta) {
    const auto step = [delta](unsigned value, unsigned count) {
        return static_cast<unsigned>(std::clamp(static_cast<int>(value) + delta, 0, static_cast<int>(count) - 1));
    };
    switch (row) {
    case ControlsRow::TouchSize: {
        unsigned index = 0u;
        for (unsigned i = 0u; i < std::size(kTouchSizes); ++i) {
            if (kTouchSizes[i] == touch.size) index = i;
        }
        touch.size = kTouchSizes[step(index, static_cast<unsigned>(std::size(kTouchSizes)))];
        return true;
    }
    case ControlsRow::TouchOpacity:
        // 20..100 percent in steps of 10.
        touch.opacity = 20u + step((std::clamp(touch.opacity, 20u, 100u) - 20u) / 10u, 9u) * 10u;
        return true;
    case ControlsRow::TouchVibration: touch.vibration = !touch.vibration; return true;
    default: return false;
    }
}

}  // namespace galaxy::ui
