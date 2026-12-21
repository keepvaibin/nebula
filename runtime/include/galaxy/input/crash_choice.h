// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The crash and stall dialogs answered from a controller (no mouse, no keyboard): the d-pad moves between Yes and No, A (or Start) answers the one chosen, B answers No. The buttons are the settings overlay's word
// (native_settings_pad.h: XInput's layout, Nintendo's face buttons swapped by settings_pad_buttons), so A is the
// button each controller confirms with. A press counts on its way down: a button held when the dialog opens (the game
// was being played) answers nothing until it is let go and pressed again.
#include "galaxy/native_settings_pad.h"

#include <cstdint>

namespace galaxy::input {

enum class CrashAnswer : std::uint8_t { None, Yes, No };

struct CrashChoice {
    bool primed = false;
    bool yes_focused = true;  // the dialog's own default (Yes) to begin with
    std::uint16_t held = 0u;
};

// One reading of every controller's buttons (or-ed). Moves the choice or answers.
[[nodiscard]] inline CrashAnswer crash_choice_step(CrashChoice& choice, std::uint16_t buttons) noexcept {
    namespace sp = galaxy::input::settings_pad;
    if (!choice.primed) {
        choice.primed = true;
        choice.held = buttons;
        return CrashAnswer::None;
    }
    const std::uint16_t pressed = static_cast<std::uint16_t>(buttons & ~choice.held);
    choice.held = buttons;
    if ((pressed & sp::kB) != 0u) return CrashAnswer::No;
    if ((pressed & (sp::kA | sp::kStart)) != 0u) return choice.yes_focused ? CrashAnswer::Yes : CrashAnswer::No;
    if ((pressed & (sp::kLeft | sp::kUp)) != 0u) choice.yes_focused = true;
    if ((pressed & (sp::kRight | sp::kDown)) != 0u) choice.yes_focused = false;
    return CrashAnswer::None;
}

}  // namespace galaxy::input
