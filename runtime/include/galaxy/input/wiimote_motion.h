// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A real Wii Remote's sensors as what the player did: its reports go in as they arrive, and each game frame takes the
// lean (for the tilt section the game names, wiimote_lean.h), the spins and whether the pointer is usable. Nothing past
// this reads a sensor.

#include "galaxy/native_input.h"
#include "galaxy/tilt.h"

#include <array>
#include <cstdint>
#include <mutex>

namespace galaxy::input::wiimote {

struct MotionFrame {
    Lean lean{0.0f, 0.0f, 1.0f};
    Lean sub_lean{0.0f, 0.0f, 1.0f};
    std::uint8_t spin_presses = 0;
    std::uint8_t sub_spin_presses = 0;
};

class Motion {
public:
    Motion();

    void reset();
    // Another remote, or the same one connected again: nothing of the last one's reports is left (a button it held as it went).
    void restart();
    // A report, read (wiimote_input.h Reader).
    void add(const PlayerInput& report);
    // This frame, in the game's tilt section `section`: the newest report, with the pointer as it should be used, and
    // `frame`. `steady_click` (in menus): the pointer holds where A went down, through the shake that pressing and letting
    // go give the remote, until it moves far enough to be a drag (GitHub 148).
    [[nodiscard]] PlayerInput read(tilt::Section section, MotionFrame& frame, bool steady_click = false);

private:
    struct Hand {
        std::array<std::array<float, 3>, 128> history{};
        int newest = -1;
        int count = 0;
        std::array<float, 3> eased{0.0f, 0.0f, 1.0f};
        float swing_distance = 1.0f;
        bool latched = false;
        int latched_frames = 0;
        int below_frames = 0;
        bool centrifugal = false;
        int held_frames = 0;
        int cooldown_frames = 0;
    };

    void push(Hand& hand, const std::array<float, 3>& value);
    [[nodiscard]] bool past(const Hand& hand, int index, std::array<float, 3>& out) const;
    [[nodiscard]] bool update(Hand& hand, const std::array<float, 3>& gravity, float limit);

    std::mutex lock_;
    PlayerInput newest_{};
    // Every button down in a report since the last read (P-075): a press between two reads is read once.
    ButtonState pressed_{};
    Hand main_;
    Hand sub_;
    bool in_screen_ = false;
    bool pointer_passed_ = false;
    bool have_report_ = false;  // a report since the last reset: the tilt eases toward it
    bool reported_ = false;     // a report since the last read
    int silent_reads_ = 0;      // reads in a row with none
    bool click_held_ = false;   // A down under a steady click
    bool click_dragged_ = false;
    float click_x_ = 0.0f;
    float click_y_ = 0.0f;
    int valid_samples_ = 0;
    int invalid_samples_ = 0;
    float pointer_x_ = 0.0f;
    float pointer_y_ = 0.0f;
    bool has_roll_ = false;
    bool has_distance_ = false;
    float roll_x_ = 1.0f;
    float roll_y_ = 0.0f;
    float distance_ = 0.0f;
};

}  // namespace galaxy::input::wiimote
