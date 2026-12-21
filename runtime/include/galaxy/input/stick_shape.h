// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// How a stick's push becomes the game's: one radial dead zone at the centre (P-073: a small push at an angle keeps its
// angle), an outer dead zone (the push at which the stick counts as full: a worn stick or a round gate that never
// reports 1.0 still runs at full speed), and a response curve on what lies between (1 straight; above 1 a finer hold
// near the centre, full still at full). With an outer of 1 and a curve of 1 this is apply_radial_deadzone itself. A
// trigger counts as pressed from its own threshold of travel.
#include "galaxy/pointer_control.h"

#include <algorithm>
#include <cmath>

namespace galaxy::input {

inline constexpr float kStickInnerMost = 0.9f;
// The outer dead zone is never inside half the stick's travel (the settings menu's and the file's least,
// settings_keys.inc); as used it is at least kStickLiveBand past the inner one, so the live band never closes.
inline constexpr float kStickLiveBand = 0.05f;
inline constexpr float kStickOuterLeast = 0.5f;
inline constexpr float kStickCurveLeast = 1.0f;
inline constexpr float kStickCurveMost = 3.0f;
inline constexpr float kTriggerThresholdLeast = 0.05f;
inline constexpr float kTriggerThresholdMost = 0.95f;
// XInput's own XINPUT_GAMEPAD_TRIGGER_THRESHOLD is 30 of 255; the game's default press is deeper (controls_engine.h
// kXInputTriggerThreshold, 96 of 255): a resting finger never presses.
inline constexpr float kTriggerThresholdDefault = 96.0f / 255.0f;

struct StickShape {
    float inner = 0.0f;  // fraction of full deflection that reads as none
    float outer = 1.0f;  // fraction of full deflection that reads as full
    float curve = 1.0f;  // exponent on the live band (kStickCurveLeast..kStickCurveMost)
};

// The shape as it is kept: each value within its own range, a value that is not a number its default. Each is a
// setting of its own (a player may set the inner dead zone past the outer one): shape_stick opens the band as it uses them.
[[nodiscard]] inline StickShape usable_stick_shape(StickShape shape) noexcept {
    StickShape out;
    out.inner = std::isfinite(shape.inner) ? std::clamp(shape.inner, 0.0f, kStickInnerMost) : 0.0f;
    out.outer = std::isfinite(shape.outer) ? std::clamp(shape.outer, kStickOuterLeast, 1.0f) : 1.0f;
    out.curve = std::isfinite(shape.curve) ? std::clamp(shape.curve, kStickCurveLeast, kStickCurveMost) : 1.0f;
    return out;
}

// The stick's push (x, y; any length) shaped: its direction kept, its length 0 within the inner dead zone, 1 from the
// outer one, and ((length - inner) / (outer - inner)) ^ curve between. Not a number: no push.
[[nodiscard]] inline StickVector shape_stick(float x, float y, StickShape shape) noexcept {
    if (!std::isfinite(x) || !std::isfinite(y)) return {};
    const StickShape use = usable_stick_shape(shape);
    const float outer = std::max(use.outer, use.inner + kStickLiveBand);
    const float length = std::sqrt(x * x + y * y);
    if (length <= use.inner || length <= 0.0f) return {};
    const float live = std::min((length - use.inner) / (outer - use.inner), 1.0f);
    const float shaped = use.curve == 1.0f ? live : std::pow(live, use.curve);
    return {x / length * shaped, y / length * shaped};
}

// The threshold as it is used (kTriggerThresholdLeast..kTriggerThresholdMost; not a number: the default).
[[nodiscard]] inline float usable_trigger_threshold(float threshold) noexcept {
    return std::isfinite(threshold) ? std::clamp(threshold, kTriggerThresholdLeast, kTriggerThresholdMost)
                                    : kTriggerThresholdDefault;
}

}  // namespace galaxy::input
