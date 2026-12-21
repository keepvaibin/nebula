// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// 1P gamepad + 2P mouse on the SDL hosts (co_star_mouse_sdl.h): with co-star taking the mouse, a mouse's pointer and
// buttons are player 2's and player 1 has neither; a finger stays player 1's; without co-star nothing changes.
#include "co_star_mouse_sdl.h"
#include "input_mode_sdl.h"

#include <cstdio>

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAILED: %s\n", what);
        ++g_failures;
    }
}

galaxy::host::controls::PointerSample pointer_at(float x, float y) {
    galaxy::host::controls::PointerSample p;
    p.polled = true;
    p.window_focused = true;
    p.absolute_valid = true;
    p.inside_client = true;
    p.projected = {x, y, true};
    return p;
}

constexpr std::uint8_t kLeft = 1u << static_cast<unsigned>(galaxy::input::MouseButton::Left);
constexpr std::uint8_t kRight = 1u << static_cast<unsigned>(galaxy::input::MouseButton::Right);
constexpr std::uint8_t kMiddle = 1u << static_cast<unsigned>(galaxy::input::MouseButton::Middle);

}  // namespace

int main() {
    using galaxy::host::PlayerTwo;
    using galaxy::sdl::co_star_mouse;
    const auto p = pointer_at(0.25f, -0.5f);

    // Co-star takes a mouse: player 2 points where it is, left is A, right is B; player 1 has none of it.
    const auto both = co_star_mouse(PlayerTwo::Mouse, p, static_cast<std::uint8_t>(kLeft | kRight | kMiddle));
    check(both.to_player_two, "a mouse with co-star taking it is player 2's");
    check(!both.player_one_pointer, "player 1 no longer points with player 2's mouse");
    check(both.player_one_buttons == 0u, "player 1's bindings see none of player 2's buttons");
    check(both.player_two.projected.visible && both.player_two.projected.x == 0.25f && both.player_two.projected.y == -0.5f,
          "player 2's pointer is the mouse's place on the picture");
    check(both.player_two.left_button && both.player_two.right_button, "left and right reach player 2");
    const auto left = co_star_mouse(PlayerTwo::Mouse, p, kLeft);
    check(left.player_two.left_button && !left.player_two.right_button, "the left button alone is A alone");
    const auto right = co_star_mouse(PlayerTwo::Mouse, p, kRight);
    check(!right.player_two.left_button && right.player_two.right_button, "the right button alone is B alone");
    const auto middle = co_star_mouse(PlayerTwo::Mouse, p, kMiddle);
    check(!middle.player_two.left_button && !middle.player_two.right_button, "another button is neither A nor B");

    // A finger is no mouse: a tablet's touches stay player 1's, co-star or not.
    const auto there = +[]() noexcept { return true; };
    check(!galaxy::sdl::co_star_mouse_offer(false, false, there).allowed, "a finger is never offered as a mouse");
    check(!galaxy::sdl::co_star_mouse_offer(true, true, there).allowed, "an open Nebula menu keeps the mouse");
    const auto offer = galaxy::sdl::co_star_mouse_offer(true, false, there);
    check(offer.allowed && offer.attached == there, "a mouse is offered in play, and asked for by the route");
    const auto finger = co_star_mouse(PlayerTwo::Nobody, p, kLeft);
    check(!finger.to_player_two && finger.player_one_pointer, "a finger stays player 1's pointer");
    check(finger.player_one_buttons == kLeft, "a finger's frame leaves player 1's buttons as they are");
    const auto second = co_star_mouse(PlayerTwo::Controller, p, static_cast<std::uint8_t>(kLeft | kRight));
    check(!second.to_player_two && second.player_one_pointer && second.player_one_buttons == (kLeft | kRight),
          "with a controller as player 2 the mouse is player 1's");

    // Co-star not taking the mouse (off, two controllers, a menu open): player 1's as before.
    const auto alone = co_star_mouse(PlayerTwo::Nobody, p, static_cast<std::uint8_t>(kLeft | kRight));
    check(!alone.to_player_two && alone.player_one_pointer, "without co-star taking it the mouse is player 1's pointer");
    check(alone.player_one_buttons == (kLeft | kRight), "and player 1's bindings see its buttons");
    check(!alone.player_two.left_button && !alone.player_two.right_button && !alone.player_two.projected.visible,
          "and player 2 gets nothing from it");

    // The input mode's devices (input_mode_sdl.h): the system's HOME is every mode's, the on-screen buttons are not.
    using Mode = galaxy::RuntimeInputMode;
    for (const Mode mode : {Mode::Auto, Mode::KeyboardMouse, Mode::Controller, Mode::Phone, Mode::RealWiimote}) {
        galaxy::sdl::InputState state;
        state.touch_buttons = galaxy::sdl::kTouchHome | galaxy::sdl::kTouchA;
        state.keys.mouse = kLeft;
        state.keys.set_key(0x20u, true);
        state.pads[0].connected = true;
        state.device_motion.imu_live = true;
        state.device_motion.gravity_valid = true;
        state.device_motion.shake_until_us = 1000u;
        galaxy::sdl::keep_input_mode_devices(state, mode);
        const bool phone_motion = mode == Mode::Auto || mode == Mode::Phone;
        check(state.device_motion.gravity_valid == phone_motion && (state.device_motion.shake_until_us != 0u) == phone_motion,
              "the phone's own tilt and shake are the touch controls' and Auto's, never the controller mode's");
        check((state.touch_buttons & galaxy::sdl::kTouchHome) != 0u, "the system's HOME request reaches the game in every input mode");
        check(((state.touch_buttons & galaxy::sdl::kTouchA) != 0u) == (mode == Mode::Auto || mode == Mode::Phone),
              "the on-screen buttons are the phone mode's and Auto's");
        check(state.keys.mouse == kLeft, "the mouse's buttons stay");
        check(state.keys.key(0x20u) == (mode == Mode::Auto || mode == Mode::KeyboardMouse), "the keys are the keyboard mode's and Auto's");
        check(state.pads[0].connected == (mode == Mode::Auto || mode == Mode::Controller), "the controllers are the controller mode's and Auto's");
    }

    if (g_failures == 0) std::puts("co_star_mouse_sdl: all passed");
    return g_failures == 0 ? 0 : 1;
}
