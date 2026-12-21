// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The one list of what the Settings, Mods and HOME menus' inputs do, on a keyboard, a controller and a mouse. A
// controller's buttons reach the menus as the keys they stand for (native_settings_pad.h), so a screen answers keys alone.
//
//   What it does                 Keyboard               Controller                 Mouse or remote, touch
//   Move between rows            Up, Down               D-pad, left stick          point; drag or flick the list
//   Change a value               Left, Right            D-pad, left stick          its arrows, its slider
//   Choose                       Space                  A (bottom button)          click, tap
//   Apply                        Enter                  Y (top button)             Apply
//   Undo                         Backspace              X (left button)
//   Back                         Escape                 B (right button), Menu     Back
//   The page before, after       Shift+Tab, Tab;        LB, RB                     its button
//                                Page Up, Page Down
//   A screenful of rows          (the wheel)            right stick up, down       the scroll bar, the wheel
//   The first row, the last      Home, End

#include "galaxy/native_settings_pad.h"

#include <cstdint>

namespace galaxy::ui {

inline constexpr unsigned kMenuScreenful = 8u;  // a row less than a screen shows, so one stays in sight

struct MenuMove {
    unsigned steps = 0u;  // rows; 0: the key moves no list
    bool back = false;
};

[[nodiscard]] constexpr MenuMove menu_move(std::uintptr_t key, bool from_pad) noexcept {
    namespace pad = input::settings_pad;
    if (key == pad::kKeyRowsBack || key == pad::kKeyRowsOn) return {kMenuScreenful, key == pad::kKeyRowsBack};
    // A controller's own home button comes as Home too (it closes the HOME Menu it opened): no move.
    constexpr std::uintptr_t kEnd = 0x23u;
    if (!from_pad && (key == pad::kKeyHome || key == kEnd)) return {4096u, key == pad::kKeyHome};
    return {};
}

}  // namespace galaxy::ui
