// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/input/wiimote_motion.h"
#include "galaxy/input/wiimote_lean.h"

#include <algorithm>
#include <cmath>

namespace galaxy::input::wiimote {

namespace {
// The most the remote's and the Nunchuk's sensors read, in g, and how far each game frame moves the eased tilt toward the
// newest report (once a frame, whatever the rate the remote reports at).
constexpr float kMainLimit = 3.4f;
constexpr float kSubLimit = 2.1f;
constexpr float kFollow = 0.15f;
constexpr int kHistory = 128;
// A swing: this far from where the hand was 20 frames ago. The Nunchuk's takes more.
constexpr float kMainSwing = 1.0f;
constexpr float kSubSwing = 2.0f;
constexpr int kSwingBack = 20;
constexpr int kUnlatchFrames = 6;
// A hand turning in circles: the rise over the last 15 frames, and how long it keeps counting as one.
constexpr float kCentrifugal = 0.4f;
constexpr int kCentrifugalBack = 15;
constexpr int kCentrifugalRelease = 8;
constexpr int kPulseAfter = 30;
constexpr int kPulseEvery = 15;
// The camera loses the bar for a moment now and then: reports before the pointer comes on, and after it stays.
constexpr int kValidBeforeOn = 5;
constexpr int kInvalidBeforeOff = 10;
// A steady click: how far the pointer may move with A down (of half the screen) before the press is a drag.
constexpr float kClickSteady = 0.05f;

float clamped(float value, float limit) {
    return std::clamp(value, -limit, limit);
}
}  // namespace

Motion::Motion() {
    main_.swing_distance = kMainSwing;
    sub_.swing_distance = kSubSwing;
}

void Motion::reset() {
    const std::lock_guard<std::mutex> lock(lock_);
    const float main_distance = main_.swing_distance;
    const float sub_distance = sub_.swing_distance;
    main_ = Hand{};
    sub_ = Hand{};
    main_.swing_distance = main_distance;
    sub_.swing_distance = sub_distance;
    in_screen_ = false;
    pointer_passed_ = false;
    have_report_ = false;
    reported_ = false;
    silent_reads_ = 0;
    click_held_ = click_dragged_ = false;
    valid_samples_ = invalid_samples_ = 0;
}

void Motion::restart() {
    reset();
    const std::lock_guard<std::mutex> lock(lock_);
    newest_ = PlayerInput{};
    pressed_ = ButtonState{};
}

void Motion::push(Hand& hand, const std::array<float, 3>& value) {
    hand.newest = (hand.newest + 1) % kHistory;
    hand.history[static_cast<std::size_t>(hand.newest)] = value;
    hand.count = std::min(hand.count + 1, kHistory);
}

bool Motion::past(const Hand& hand, int index, std::array<float, 3>& out) const {
    if (index >= hand.count) {
        return false;
    }
    out = hand.history[static_cast<std::size_t>((hand.newest - index + kHistory) % kHistory)];
    return true;
}

void Motion::add(const PlayerInput& report) {
    const std::lock_guard<std::mutex> lock(lock_);
    newest_ = report;
    add_presses(pressed_, report.buttons);
    have_report_ = true;
    reported_ = true;

    if (!report.pointer_on) {
        valid_samples_ = 0;
        ++invalid_samples_;
        return;
    }
    if ((!in_screen_ && valid_samples_ >= kValidBeforeOn) || (in_screen_ && invalid_samples_ <= kInvalidBeforeOff)) {
        pointer_x_ = report.pointer_x;
        pointer_y_ = report.pointer_y;
        has_roll_ = report.has_roll;
        has_distance_ = report.has_distance;
        roll_x_ = report.roll_x;
        roll_y_ = report.roll_y;
        distance_ = report.distance;
        pointer_passed_ = true;
    }
    invalid_samples_ = 0;
    ++valid_samples_;
}

// A frame's look at a hand: the tilt eased toward the newest report once, one history entry, and whether a spin starts now.
// The history counts game frames (a remote reports faster than 60 a second).
bool Motion::update(Hand& hand, const std::array<float, 3>& gravity, float limit) {
    if (have_report_) {
        for (std::size_t i = 0; i < 3; ++i) {
            hand.eased[i] += kFollow * (clamped(gravity[i], limit) - hand.eased[i]);
        }
    }
    push(hand, hand.eased);

    std::array<float, 3> now{};
    std::array<float, 3> then{};
    const bool known = past(hand, 0, now) && past(hand, kSwingBack, then);
    bool swing = false;
    if (known) {
        const float dx = now[0] - then[0];
        const float dy = now[1] - then[1];
        const float dz = now[2] - then[2];
        swing = std::sqrt(dx * dx + dy * dy + dz * dz) >= hand.swing_distance;
    }
    hand.below_frames = swing ? 0 : hand.below_frames + 1;
    if (hand.latched) {
        if (hand.below_frames > kUnlatchFrames) {
            hand.latched = false;
        }
    } else if (swing) {
        hand.latched = true;
    }
    hand.latched_frames = hand.latched ? hand.latched_frames + 1 : 0;

    if (!known) {
        hand.centrifugal = false;
        hand.held_frames = 0;
        hand.cooldown_frames = 0;
    }
    float rise = 0.0f;
    float peak = 0.0f;
    if (hand.count >= kCentrifugalBack) {
        for (int i = 1; i < kCentrifugalBack; ++i) {
            std::array<float, 3> newer{};
            std::array<float, 3> older{};
            (void)past(hand, i - 1, newer);
            (void)past(hand, i, older);
            rise += newer[1] - older[1];
            peak = std::max(peak, rise);
        }
    }
    const bool detected = peak > kCentrifugal;
    hand.cooldown_frames = detected ? 0 : hand.cooldown_frames + 1;
    if (hand.centrifugal) {
        if (hand.cooldown_frames > kCentrifugalRelease) {
            hand.centrifugal = false;
        }
    } else if (detected) {
        hand.centrifugal = true;
    }
    hand.held_frames = hand.centrifugal ? hand.held_frames + 1 : 0;

    if (hand.latched_frames == 1) {
        return true;
    }
    return hand.held_frames >= kPulseAfter && (hand.held_frames - kPulseAfter) % kPulseEvery == 0 &&
           hand.cooldown_frames < kPulseEvery;
}

PlayerInput Motion::read(tilt::Section section, MotionFrame& frame, bool steady_click) {
    const std::lock_guard<std::mutex> lock(lock_);
    frame.spin_presses = update(main_, newest_.gravity, kMainLimit) ? 1u : 0u;
    frame.sub_spin_presses = update(sub_, newest_.nunchuk_gravity, kSubLimit) ? 1u : 0u;
    frame.lean = lean_from_remote(section, main_.eased);
    // The Nunchuk lies flat in its hand.
    frame.sub_lean = lean_from_remote(tilt::Section::None, sub_.eased);

    // A read with no report since the last one (reports come unevenly over Bluetooth, and two game steps may follow at
    // once) leaves the pointer as it was; only a remote silent for longer loses it.
    if (reported_) {
        in_screen_ = pointer_passed_;
        silent_reads_ = 0;
    } else if (++silent_reads_ > kInvalidBeforeOff) {
        in_screen_ = false;
    }
    reported_ = false;
    pointer_passed_ = false;
    PlayerInput out = newest_;
    add_presses(out.buttons, pressed_);
    pressed_ = {};
    out.pointer_on = in_screen_;
    out.pointer_x = pointer_x_;
    out.pointer_y = pointer_y_;
    out.has_roll = has_roll_;
    out.has_distance = has_distance_;
    out.roll_x = roll_x_;
    out.roll_y = roll_y_;
    out.distance = distance_;
    const bool down = out.buttons.a && steady_click && out.pointer_on;
    if (down && !click_held_) {
        click_dragged_ = false;
        click_x_ = out.pointer_x;
        click_y_ = out.pointer_y;
    }
    if (down && std::hypot(out.pointer_x - click_x_, out.pointer_y - click_y_) > kClickSteady) {
        click_dragged_ = true;
    }
    // Held, and at the read that lets go.
    if ((down || click_held_) && steady_click && !click_dragged_) {
        out.pointer_x = click_x_;
        out.pointer_y = click_y_;
    }
    click_held_ = down;
    return out;
}

}  // namespace galaxy::input::wiimote
