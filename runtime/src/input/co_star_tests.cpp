// SPDX-License-Identifier: GPL-3.0-only
// Co-star mode's player 2 (co_star.h, IN2): its pointer moves as player 1's (the same response curve at its controller's
// pointer speed), starts at the middle whenever player 2 begins, and player 2 stays the controller it was while that one
// is connected.
#include "galaxy/input/co_star.h"

#include "galaxy/input/controls_engine.h"
#include "galaxy/input/host_input.h"
#include "galaxy/input_bindings.h"
#include "galaxy/native_input.h"
#include "galaxy/pointer_control.h"
#include "galaxy/runtime_settings.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
#include <vector>

namespace {

int g_failures = 0;

void expect(bool condition, const char* what, double actual = 0.0) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s (%.6g)\n", what, actual);
        ++g_failures;
    }
}

namespace in = galaxy::input;
using galaxy::host::controls::LivePad;

LivePad pad(in::ControlScheme scheme, std::uint32_t slot, float right_x) {
    LivePad p;
    p.sample.connected = true;
    p.sample.scheme = scheme;
    p.sample.axes[static_cast<std::size_t>(in::PadAxis::RightX)] = right_x;
    p.device_slot = slot;
    return p;
}

// Player 2's pointer x after one update over `pads`.
float pointer_after(std::vector<LivePad> pads, std::size_t newest, const in::ControlsConfig& config) {
    galaxy::host::controls::update_co_star(pads, newest, config);
    in::PlayerInput player;
    if (!galaxy::host::native_game_co_star(&player)) return -9.0f;
    return player.pointer_x;
}

}  // namespace

int main() {
    galaxy::RuntimeSettings settings = galaxy::get_runtime_settings();
    settings.co_star = true;
    galaxy::set_runtime_settings(settings);
    const in::ControlsConfig config = in::default_controls_config();
    const in::ControlScheme scheme = in::ControlScheme::Xbox;

    // Half the stick for about half a second, in steps: the pointer moves as player 1's curve says at the controller's
    // speed (0.3 s + 0.7 s^3: 0.2375 of the speed at half), not the old straight 1.5 units a second (0.75 at half).
    std::vector<LivePad> pads = {pad(scheme, 0u, 0.0f), pad(scheme, 1u, 0.5f)};
    (void)pointer_after(pads, 1u, config);  // player 2 begins (the clock's first step)
    float x = 0.0f;
    double seconds = 0.0;
    for (int i = 0; i < 10; ++i) {
        const auto begin = std::chrono::steady_clock::now();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        x = pointer_after(pads, 1u, config);
    }
    const in::LogicalInput logic = in::evaluate_pad_bindings(config.table(scheme), pads[1].sample,
                                                             static_cast<float>(galaxy::host::controls::kXInputTriggerThreshold) / 255.0f);
    const in::StickVector velocity = in::stick_pointer_velocity({logic.pointer_x, logic.pointer_y},
                                                                config.tune(scheme).pointer_speed);
    // The pointer as the game reads it is the picture's -1..1 mapped by set_pointer; read it against the same mapping.
    in::PlayerInput expected_input;
    in::set_pointer(expected_input, static_cast<float>(velocity.x * seconds), 0.0f, true);
    in::PlayerInput old_input;
    in::set_pointer(old_input, static_cast<float>(logic.pointer_x * 1.5 * seconds), 0.0f, true);
    expect(std::fabs(x - expected_input.pointer_x) <= std::fabs(expected_input.pointer_x) * 0.2 + 1e-3,
           "IN2: player 2's pointer moves on player 1's curve at the controller's speed", x);
    expect(std::fabs(x - old_input.pointer_x) > std::fabs(old_input.pointer_x - expected_input.pointer_x) * 0.5,
           "IN2: (not the old straight 1.5 a second)", x);

    // A controller attached later never takes player 2's place while player 2 stays connected.
    std::vector<LivePad> three = {pad(scheme, 0u, 0.0f), pad(scheme, 1u, 0.0f), pad(in::ControlScheme::PlayStation, 7u, 0.0f)};
    const float kept = pointer_after(three, 2u, config);
    expect(std::fabs(kept - x) < 1e-6f, "IN2: player 2 stays the controller it was (its pointer kept)", kept);

    // Co-star off, then on: player 2 begins again, its pointer at the middle.
    settings.co_star = false;
    galaxy::set_runtime_settings(settings);
    expect(pointer_after(three, 2u, config) == -9.0f, "co-star off: no player 2");
    settings.co_star = true;
    galaxy::set_runtime_settings(settings);
    in::PlayerInput middle;
    in::set_pointer(middle, 0.0f, 0.0f, true);
    const float again = pointer_after(three, 2u, config);
    expect(std::fabs(again - middle.pointer_x) < 1e-3f, "IN2: a new player 2's pointer starts at the middle", again);

    // Player 2 gone: the controller attached last is player 2 now, again from the middle.
    std::vector<LivePad> after = {pad(scheme, 0u, 0.0f), pad(in::ControlScheme::PlayStation, 7u, 0.0f)};
    const float other = pointer_after(after, 1u, config);
    expect(std::fabs(other - middle.pointer_x) < 1e-3f, "IN2: the next player 2 begins at the middle", other);

    // Player 2's vibration: the game's second channel goes to player 2's own controller at that controller's strength,
    // and to nobody while nobody plays player 2.
    in::ControlsConfig quiet = config;
    quiet.tune(in::ControlScheme::PlayStation).rumble = 40u;
    galaxy::host::native_game_co_star_rumble(200u);
    (void)pointer_after(after, 1u, quiet);
    const galaxy::host::CoStarRumble rumble = galaxy::host::co_star_rumble();
    expect(rumble.on && rumble.device == in::DeviceKey{in::ControlScheme::PlayStation, 7u},
           "player 2's vibration goes to player 2's controller");
    expect(rumble.level == 200u, "player 2's vibration is the game's second channel", rumble.level);
    expect(rumble.strength == 40u, "player 2's vibration at player 2's controller's strength", rumble.strength);
    quiet.tune(in::ControlScheme::PlayStation).vibration = false;
    (void)pointer_after(after, 1u, quiet);
    expect(galaxy::host::co_star_rumble().strength == 0u, "player 2's controller with vibration off: strength 0");
    settings.co_star = false;
    galaxy::set_runtime_settings(settings);
    (void)pointer_after(after, 1u, quiet);
    const galaxy::host::CoStarRumble nobody = galaxy::host::co_star_rumble();
    expect(!nobody.on && nobody.level == 0u, "no player 2: no second vibration", nobody.level);

    // The controller that came last, whatever the list's order (an XInput user is listed before every HID slot), and a
    // window away for a while keeps player 2's controller and place.
    {
        settings.co_star = true;
        galaxy::set_runtime_settings(settings);
        galaxy::host::controls::update_co_star(std::span<LivePad>(), 0u, config);
        galaxy::host::controls::PadArrivals arrivals;
        const auto sony = [](std::uint32_t slot) { return pad(in::ControlScheme::PlayStation, slot, 1.0f); };
        std::vector<LivePad> list = {sony(0u)};
        expect(arrivals.newest(list) == 0u, "one controller is the newest");
        list = {pad(scheme, 0u, 1.0f), sony(0u)};
        expect(arrivals.newest(list) == 0u, "an Xbox controller that joins is the newest, though it is listed first");
        (void)pointer_after(list, arrivals.newest(list), config);
        expect(galaxy::host::co_star_rumble().device == in::DeviceKey{scheme, 0u}, "so it is player 2");
        list = {pad(scheme, 0u, 1.0f), sony(0u), sony(1u)};
        expect(arrivals.newest(list) == 2u, "a third is the newest");
        list = {pad(scheme, 0u, 1.0f), sony(1u)};
        expect(arrivals.newest(list) == 1u, "one that leaves changes nothing for the others");
        list = {pad(scheme, 0u, 1.0f), sony(0u), sony(1u)};
        expect(arrivals.newest(list) == 1u, "a freed slot taken again is the newest");
        (void)pointer_after(list, arrivals.newest(list), config);
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        const float before = pointer_after(list, 1u, config);
        expect(before > 0.0f, "player 2 moves its pointer", before);
        galaxy::host::controls::rest_co_star();
        in::PlayerInput none;
        expect(!galaxy::host::native_game_co_star(&none) && !galaxy::host::co_star_rumble().on, "the window away: player 2 gives nothing");
        for (LivePad& each : list) each.sample.axes = {};
        const float back = pointer_after(list, 1u, config);
        expect(back == before && galaxy::host::co_star_rumble().device == in::DeviceKey{scheme, 0u},
               "the window back: the same controller, its pointer where it was", back);
        settings.co_star = false;
        galaxy::set_runtime_settings(settings);
        galaxy::host::controls::update_co_star(std::span<LivePad>(), 0u, config);
        std::vector<LivePad> nobody_here(2u);
        expect(arrivals.newest(nobody_here) == 2u, "no controller: none is the newest");
    }

    // IN3: one controller and a mouse: the mouse is player 2 (its pointer where the cursor is, left button A, right B),
    // never with the setting off, two controllers, no mouse or a host menu open.
    settings.co_star = true;
    galaxy::set_runtime_settings(settings);
    const std::vector<LivePad> one = {pad(scheme, 0u, 0.0f)};
    expect(galaxy::host::controls::co_star_takes_mouse(one, true, false), "IN3: one controller and a mouse: the mouse is player 2");
    expect(!galaxy::host::controls::co_star_takes_mouse(one, false, false), "IN3: no mouse: no player 2");
    expect(!galaxy::host::controls::co_star_takes_mouse(one, true, true), "IN3: a host menu open: the mouse is the menu's");
    expect(!galaxy::host::controls::co_star_takes_mouse(after, true, false), "IN3: two controllers: player 2 is the second controller");
    galaxy::host::controls::PointerSample mouse;
    mouse.polled = true;
    mouse.window_focused = true;
    mouse.left_button = true;
    mouse.projected = {0.25f, -0.5f, true};
    galaxy::host::controls::update_co_star(std::span<LivePad>(), 0u, config);
    galaxy::host::controls::update_co_star_mouse(mouse);
    in::PlayerInput by_mouse;
    in::PlayerInput expected;
    in::set_pointer(expected, 0.25f, -0.5f, true);
    expect(galaxy::host::native_game_co_star(&by_mouse) && by_mouse.pointer_on, "IN3: the mouse's player 2 points");
    expect(std::fabs(by_mouse.pointer_x - expected.pointer_x) < 1e-6f && std::fabs(by_mouse.pointer_y - expected.pointer_y) < 1e-6f,
           "IN3: player 2's pointer is where the cursor is", by_mouse.pointer_x);
    expect(by_mouse.buttons.a && !by_mouse.buttons.b, "IN3: the left button is A");
    expect(!galaxy::host::co_star_rumble().on, "IN3: a mouse has no vibration");
    mouse.projected.visible = false;
    mouse.left_button = false;
    mouse.right_button = true;
    galaxy::host::controls::update_co_star_mouse(mouse);
    expect(galaxy::host::native_game_co_star(&by_mouse) && !by_mouse.pointer_on && by_mouse.buttons.b,
           "IN3: off the picture no pointer; the right button is B");
    mouse.window_focused = false;
    galaxy::host::controls::update_co_star_mouse(mouse);
    expect(galaxy::host::native_game_co_star(&by_mouse) && !by_mouse.buttons.b, "IN3: a window not in front hears no button");

    if (g_failures != 0) {
        std::fprintf(stderr, "co-star: %d failed\n", g_failures);
        return 1;
    }
    std::printf("co-star: all passed\n");
    return 0;
}
