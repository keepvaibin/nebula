// SPDX-License-Identifier: GPL-3.0-only
// Co-star mode: player 2 from the controller attached last (co_star.h), for every host.

#include "galaxy/input/co_star.h"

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
bool g_co_star_on = false;                    // guarded by g_co_star_lock
galaxy::input::PlayerInput g_co_star_input{};  // guarded by g_co_star_lock
CoStarRumble g_co_star_rumble{};               // guarded by g_co_star_lock
std::uint8_t g_co_star_level = 0;              // guarded by g_co_star_lock

// Player 2, update_co_star's thread only (IN2): the controller that is player 2 (kept while it stays connected, so a
// controller attached later never takes its place) and its pointer, back at the middle whenever player 2 begins.
struct CoStarPlayer {
    std::optional<galaxy::input::DeviceKey> device;
    float x = 0.0f;
    float y = 0.0f;
};
CoStarPlayer g_player2;

// Seconds since the last call, at most 0.1 s: a pause in the samples (a stall, the menu) does not throw the pointer.
float seconds_since_last_sample() noexcept {
    static auto last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(now - last).count();
    last = now;
    return static_cast<float>(std::min(seconds, 0.1));
}

}  // namespace

namespace controls {

void update_co_star(std::span<LivePad> pads, std::size_t newest, const galaxy::input::ControlsConfig& config) {
    namespace in = galaxy::input;
    using in::GameInput;
    const float seconds = seconds_since_last_sample();
    in::PlayerInput player{};
    bool on = false;
    const auto connected = std::count_if(pads.begin(), pads.end(), [](const LivePad& pad) { return pad.sample.connected; });
    // Player 2 stays the controller it was while that one is connected; else the one attached last becomes it.
    std::size_t second_index = pads.size();
    if (g_player2.device) {
        for (std::size_t i = 0; i < pads.size(); ++i) {
            const in::DeviceKey key{pads[i].sample.scheme, pads[i].device_slot};
            if (pads[i].sample.connected && key == *g_player2.device) second_index = i;
        }
    }
    if (second_index == pads.size() && newest < pads.size() && pads[newest].sample.connected) second_index = newest;
    if (galaxy::get_runtime_settings().co_star && second_index < pads.size() && connected >= 2) {
        LivePad& second = pads[second_index];
        const in::DeviceKey key{second.sample.scheme, second.device_slot};
        if (!g_player2.device || !(*g_player2.device == key)) {
            g_player2 = {key, 0.0f, 0.0f};  // a new player 2: its pointer starts at the middle
        }
        {
            // IN2: player 1's pointer and tuning (live_controls_engine.cpp): the same trigger level for digital targets,
            // the same response curve (0.3 s + 0.7 s^3) at the controller's own pointer speed, the same y inversion,
            // the same bounds.
            const in::SchemeTuning& tuning = config.tune(second.sample.scheme);
            const float trigger_threshold = in::usable_trigger_threshold(tuning.trigger_threshold);
            in::LogicalInput logic = in::evaluate_pad_bindings(config.table(second.sample.scheme), second.sample, trigger_threshold);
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
            second = {};
            on = true;
        }
    } else {
        g_player2 = {};  // co-star off, or one controller: the next player 2 begins afresh
    }
    CoStarRumble rumble{};
    if (on && g_player2.device) {
        const in::SchemeTuning& tuning = config.tune(g_player2.device->scheme);
        rumble = {true, *g_player2.device, tuning.vibration ? tuning.rumble : std::uint8_t{0}};
    }
    const std::lock_guard<std::mutex> lock(g_co_star_lock);
    g_co_star_on = on;
    g_co_star_input = player;
    g_co_star_rumble = rumble;
}

void rest_co_star() noexcept {
    const std::lock_guard<std::mutex> lock(g_co_star_lock);
    g_co_star_on = false;
    g_co_star_input = {};
    g_co_star_rumble = {};
}

std::size_t PadArrivals::newest(std::span<const LivePad> pads) {
    const auto key_of = [](const LivePad& pad) { return galaxy::input::DeviceKey{pad.sample.scheme, pad.device_slot}; };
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

bool co_star_takes_mouse(std::span<const LivePad> pads, bool mouse_attached, bool host_menu) noexcept {
    const auto connected = std::count_if(pads.begin(), pads.end(), [](const LivePad& pad) { return pad.sample.connected; });
    return galaxy::get_runtime_settings().co_star && connected == 1 && mouse_attached && !host_menu;
}

void update_co_star_mouse(const PointerSample& mouse) noexcept {
    galaxy::input::PlayerInput player;
    const bool on_picture = mouse.window_focused && mouse.projected.visible;
    galaxy::input::set_pointer(player, on_picture ? mouse.projected.x : 0.0f, on_picture ? mouse.projected.y : 0.0f, on_picture);
    player.buttons.a = mouse.window_focused && mouse.left_button;
    player.buttons.b = mouse.window_focused && mouse.right_button;
    const std::lock_guard<std::mutex> lock(g_co_star_lock);
    g_co_star_on = true;
    g_co_star_input = player;
    g_co_star_rumble = {};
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

bool native_game_co_star(galaxy::input::PlayerInput* input) noexcept {
    const std::lock_guard<std::mutex> lock(g_co_star_lock);
    if (!g_co_star_on) {
        return false;
    }
    *input = g_co_star_input;
    return true;
}

}  // namespace galaxy::host
