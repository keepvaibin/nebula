// SPDX-License-Identifier: GPL-3.0-only
// 1P gamepad + 2P mouse on the SDL hosts (Linux, a tablet with a mouse), as the Windows host has it (host_input.cpp,
// co_star.h IN3): in co-star mode with one controller and a mouse, the mouse is player 2's. Its place on the picture is
// player 2's pointer, its left button A, its right button B (update_co_star_mouse), and player 1 neither points with it
// nor sees its buttons through the bindings. Never while a Nebula menu is open: co_star_takes_mouse says so with the
// frame's pads. A finger on a touch screen is no mouse: the SDL host's pointer is a mouse's only while InputState says
// so (mouse_pointer), and a tablet's touches stay player 1's.
#pragma once

#include "galaxy/input/live_controls_engine.h"
#include "galaxy/input_bindings.h"

#include <cstdint>

namespace galaxy::sdl {

struct CoStarMouse {
    bool to_player_two = false;                       // the mouse is player 2's this frame
    bool player_one_pointer = true;                   // player 1 keeps the absolute pointer (allow_absolute_pointer)
    std::uint8_t player_one_buttons = 0;              // the mouse buttons player 1's bindings see (KeyboardMouseLevels::mouse)
    galaxy::host::controls::PointerSample player_two{};  // what update_co_star_mouse reads, buttons filled in
};

// `takes`: co_star_takes_mouse for this frame's pads and menus; `mouse_pointer`: the host's pointer is a mouse's, not a
// finger's (InputState::mouse_pointer); `pointer`: the host's pointer sample on the picture; `buttons`: the mouse's
// buttons, a bit per galaxy::input::MouseButton (InputState::keys.mouse).
[[nodiscard]] inline CoStarMouse co_star_mouse(bool takes, bool mouse_pointer,
                                               const galaxy::host::controls::PointerSample& pointer,
                                               std::uint8_t buttons) noexcept {
    CoStarMouse out;
    out.to_player_two = takes && mouse_pointer;
    out.player_one_pointer = !out.to_player_two;
    out.player_one_buttons = out.to_player_two ? std::uint8_t{0} : buttons;
    if (out.to_player_two) {
        constexpr unsigned kLeft = 1u << static_cast<unsigned>(galaxy::input::MouseButton::Left);
        constexpr unsigned kRight = 1u << static_cast<unsigned>(galaxy::input::MouseButton::Right);
        out.player_two = pointer;
        out.player_two.left_button = (buttons & kLeft) != 0u;
        out.player_two.right_button = (buttons & kRight) != 0u;
    }
    return out;
}

}  // namespace galaxy::sdl
