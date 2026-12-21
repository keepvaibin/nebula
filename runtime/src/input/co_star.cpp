// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Co-star mode: player 2 from the controller attached last, or the mouse beside one controller (co_star.h), for every host.

#include "galaxy/input/co_star.h"

#include "galaxy/host_extension.h"
#include "galaxy/input/controls_engine.h"
#include "galaxy/input/host_input.h"
#include "galaxy/input/stick_shape.h"
#include "galaxy/input_bindings.h"
#include "galaxy/native_input.h"
#include "galaxy/pointer_control.h"
#include "galaxy/runtime_settings.h"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <optional>

namespace galaxy::host {

namespace {

std::mutex g_co_star_lock;
PlayerTwo g_co_star_by = PlayerTwo::Nobody;   // guarded by g_co_star_lock
galaxy::input::PlayerInput g_co_star_input{};  // guarded by g_co_star_lock
CoStarRumble g_co_star_rumble{};               // guarded by g_co_star_lock
std::uint8_t g_co_star_level = 0;              // guarded by g_co_star_lock

// Player 2, the input sample's thread only (IN2): the controller that is player 2 (kept while it stays connected, so a
// controller attached later never takes its place), its pointer, back at the middle whenever player 2 begins, and the
// targets it held last (a stick or trigger near its level lets go a little lower, as player 1's).
struct CoStarPlayer {
    std::optional<galaxy::input::DeviceKey> device;
    float x = 0.0f;
    float y = 0.0f;
    std::uint32_t pressed = 0u;
};
CoStarPlayer g_player2;

galaxy::input::DeviceKey key_of(const controls::LivePad& pad) noexcept {
    return {pad.sample.scheme, pad.device_slot};
}

void publish(PlayerTwo by, const galaxy::input::PlayerInput& input, const CoStarRumble& rumble) noexcept {
    const std::lock_guard<std::mutex> lock(g_co_star_lock);
    g_co_star_by = by;
    g_co_star_input = input;
    g_co_star_rumble = rumble;
}

// Seconds since the last call, at most 0.1 s: a pause in the samples (a stall, the menu) does not throw the pointer. In a
// run on fixed steps (a test's) the game's time is its frame count, so a sample is a frame however fast it runs.
float seconds_since_last_sample() noexcept {
    if ((galaxy::extensions::flags() & NEBULA_EXT_FIXED_STEPS) != 0u) return 1.0f / 60.0f;
    static auto last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(now - last).count();
    last = now;
    return static_cast<float>(std::min(seconds, 0.1));
}

}  // namespace

namespace controls {

CoStarRoute take_co_star(std::span<LivePad> pads, std::size_t newest, const CoStarMouseOffer& mouse) {
    CoStarRoute route;
    if (!galaxy::get_runtime_settings().co_star) {
        g_player2 = {};  // the next player 2 begins afresh
        return route;
    }
    std::size_t connected = 0;
    std::size_t kept = pads.size();
    for (std::size_t i = 0; i < pads.size(); ++i) {
        if (!pads[i].sample.connected) continue;
        ++connected;
        if (g_player2.device && key_of(pads[i]) == *g_player2.device) kept = i;
    }
    if (kept == pads.size()) g_player2 = {};
    if (connected >= 2u) {
        const std::size_t second = kept != pads.size() ? kept : newest;
        if (second < pads.size() && pads[second].sample.connected) {
            if (!g_player2.device) g_player2.device = key_of(pads[second]);
            route.by = PlayerTwo::Controller;
            route.pad = pads[second];
            pads[second] = {};
        }
        return route;
    }
    // Alone, the controller that was player 2 plays player 1; it is player 2 again, from the middle, beside another.
    g_player2 = {g_player2.device};
    if (connected == 1u && mouse.allowed && mouse.attached != nullptr && mouse.attached()) route.by = PlayerTwo::Mouse;
    return route;
}

void play_co_star(const CoStarRoute& route, const galaxy::input::ControlsConfig& config, const PointerSample& mouse_sample) {
    namespace in = galaxy::input;
    using in::GameInput;
    const float seconds = seconds_since_last_sample();
    in::PlayerInput player{};
    CoStarRumble rumble{};
    if (route.by == PlayerTwo::Controller) {
        // IN2: player 1's pointer and tuning (live_controls_engine.cpp): the same trigger level for digital targets, the
        // same response curve (0.3 s + 0.7 s^3) at the controller's own pointer speed, the same y inversion, the same bounds.
        const in::PadSample& sample = route.pad.sample;
        const in::SchemeTuning& tuning = config.tune(sample.scheme);
        in::LogicalInput logic = in::evaluate_pad_bindings(config.table(sample.scheme), sample,
                                                           in::usable_trigger_threshold(tuning.trigger_threshold),
                                                           g_player2.pressed, false);
        g_player2.pressed = logic.pressed;
        if (tuning.invert_pointer_y) logic.pointer_y = -logic.pointer_y;
        const auto held = [&logic](GameInput target) { return logic.held(target); };
        const in::StickVector velocity = in::stick_pointer_velocity({logic.pointer_x, logic.pointer_y}, tuning.pointer_speed);
        g_player2.x = std::clamp(g_player2.x + velocity.x * seconds, -in::kStickPointerLimit, in::kStickPointerLimit);
        g_player2.y = std::clamp(g_player2.y - velocity.y * seconds, -in::kStickPointerLimit, in::kStickPointerLimit);
        in::set_pointer(player, g_player2.x, g_player2.y, true);
        player.buttons.a = held(GameInput::A);
        player.buttons.b = held(GameInput::B);
        player.buttons.one = held(GameInput::One);
        player.buttons.two = held(GameInput::Two);
        player.buttons.plus = held(GameInput::Plus);
        player.buttons.minus = held(GameInput::Minus);
        player.buttons.up = held(GameInput::DpadUp);
        player.buttons.down = held(GameInput::DpadDown);
        player.buttons.left = held(GameInput::DpadLeft);
        player.buttons.right = held(GameInput::DpadRight);
        rumble = {true, key_of(route.pad), tuning.vibration ? tuning.rumble : std::uint8_t{0}};
    } else if (route.by == PlayerTwo::Mouse) {
        const bool on_picture = mouse_sample.window_focused && mouse_sample.projected.visible;
        in::set_pointer(player, on_picture ? mouse_sample.projected.x : 0.0f, on_picture ? mouse_sample.projected.y : 0.0f,
                        on_picture);
        player.buttons.a = mouse_sample.window_focused && mouse_sample.left_button;
        player.buttons.b = mouse_sample.window_focused && mouse_sample.right_button;
    }
    publish(route.by, player, rumble);
}

std::size_t PadArrivals::newest(std::span<const LivePad> pads) {
    std::erase_if(order_, [&](const galaxy::input::DeviceKey& key) {
        return std::none_of(pads.begin(), pads.end(), [&](const LivePad& pad) { return pad.sample.connected && key_of(pad) == key; });
    });
    for (const LivePad& pad : pads) {
        if (pad.sample.connected && std::find(order_.begin(), order_.end(), key_of(pad)) == order_.end()) order_.push_back(key_of(pad));
    }
    for (std::size_t i = 0; i < pads.size(); ++i) {
        if (pads[i].sample.connected && key_of(pads[i]) == order_.back()) return i;
    }
    return pads.size();
}

}  // namespace controls

void native_game_co_star_rumble(std::uint8_t level) noexcept {
    const std::lock_guard<std::mutex> lock(g_co_star_lock);
    g_co_star_level = level;
}

CoStarRumble co_star_rumble() noexcept {
    const std::lock_guard<std::mutex> lock(g_co_star_lock);
    CoStarRumble rumble = g_co_star_rumble;
    rumble.level = rumble.on ? g_co_star_level : std::uint8_t{0};
    return rumble;
}

PlayerTwo native_game_co_star(galaxy::input::PlayerInput* input) noexcept {
    const std::lock_guard<std::mutex> lock(g_co_star_lock);
    if (g_co_star_by != PlayerTwo::Nobody) {
        *input = g_co_star_input;
    }
    return g_co_star_by;
}

void rest_native_game_co_star() noexcept {
    publish(PlayerTwo::Nobody, {}, {});
}

}  // namespace galaxy::host
