// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Key numbers from the game window's key messages.
#pragma once

#include "galaxy/native_input.h"
#include <array>
#include <atomic>
#include <cstdint>

namespace galaxy::input {

// Some injected Windows keyboard events carry a virtual key but no scan code.
// Map generic Shift/Control to the left/right bindings.
[[nodiscard]] constexpr std::uint32_t normalize_native_window_key(
    std::uint32_t key, std::uint32_t mapped_shift, bool right_control) noexcept {
    if (key == 0x10u) { // VK_SHIFT
        return mapped_shift == 0xa0u || mapped_shift == 0xa1u
            ? mapped_shift : 0xa0u;
    }
    if (key == 0x11u) return right_control ? 0xa3u : 0xa2u; // VK_CONTROL
    return key;
}

// The window's system command for the menu bar's keys (WM_SYSCOMMAND with SC_KEYMENU, 0xF100, its low four bits
// Windows' own): F10 or a lone Alt (no character: 0) and Alt with a letter (the letter) would have Windows wait for the
// next key press in a menu bar the game window does not have, and that press never reaches the game (MODQA-025). The
// game keeps those keys. Alt+Space (' ') still opens Windows' system menu, and other commands (Alt+F4's close) are
// Windows' as before.
[[nodiscard]] constexpr bool window_keeps_key_menu(std::uintptr_t command, std::intptr_t character) noexcept {
    return (command & 0xFFF0u) == 0xF100u && character != ' ';
}

} // namespace galaxy::input
