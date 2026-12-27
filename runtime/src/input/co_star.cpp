// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Co-star mode: player 2 from the controller attached last, or the mouse beside one controller (co_star.h), for every host.

#include "galaxy/input/co_star.h"

#include "galaxy/host_extension.h"
#include "galaxy/input/controls_engine.h"
#include "galaxy/input/host_input.h"
#include "galaxy/input/stick_shape.h"
#include "galaxy/input/haptics_bus.h"
#include "galaxy/input_bindings.h"
#include "galaxy/luma_input_service.h"
#include "galaxy/native_input.h"
#include "galaxy/pointer_control.h"
#include "galaxy/runtime_settings.h"

#include <string_view>
#include <luma_input.h>
#include <nebula_game_api.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#include <optional>

namespace galaxy::host {

namespace {

std::mutex g_co_star_lock;
PlayerTwo g_co_star_by = PlayerTwo::Nobody;   // guarded by g_co_star_lock
galaxy::input::PlayerInput g_co_star_input{};  // guarded by g_co_star_lock
CoStarRumble g_co_star_rumble{};               // guarded by g_co_star_lock
std::uint8_t g_co_star_level = 0;              // guarded by g_co_star_lock
struct SeatMotor {
    std::optional<galaxy::input::DeviceKey> device;
    std::uint8_t strength = 0;
};
std::array<SeatMotor, 4> g_seat_motors{};  // players 2 (without co-star mode) to 4; guarded by g_co_star_lock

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
        if (galaxy::luma_input::seats_wanted() >= 2u) {
            // input.seats: player 2 walks too (the game's co-star only points; an extra player takes the stick).
            const in::StickValue stick = in::nunchuk_stick(logic.stick_x, logic.stick_y);
            player.stick_x = stick.x;
            player.stick_y = stick.y;
            player.buttons.c = held(GameInput::C);
            player.buttons.z = held(GameInput::Z);
            player.shake = held(GameInput::Shake);
        }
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

SeatPads take_seats(std::span<LivePad> pads, std::span<const galaxy::input::DeviceKey> order, std::size_t wanted,
                    bool second_taken, Seats& seats) {
    SeatPads taken{};
    const auto find = [&pads](const galaxy::input::DeviceKey& key) {
        for (std::size_t i = 0; i < pads.size(); ++i) {
            if (pads[i].sample.connected && key_of(pads[i]) == key) return i;
        }
        return pads.size();
    };
    for (std::size_t player = 1; player < kSeatPlayers; ++player) {
        if (player >= wanted || (player == 1u && second_taken) ||
            (seats.device[player] && find(*seats.device[player]) == pads.size())) {
            seats.device[player].reset();
            seats.pressed[player] = 0u;
        }
    }
    // Player 1 keeps the longest attached controller left that no seat holds.
    std::optional<galaxy::input::DeviceKey> first;
    const auto seated = [&seats](const galaxy::input::DeviceKey& key) {
        return std::any_of(seats.device.begin(), seats.device.end(), [&](const auto& held) { return held == key; });
    };
    for (const galaxy::input::DeviceKey& key : order) {
        if (!first && !seated(key) && find(key) != pads.size()) first = key;
    }
    for (std::size_t player = 1; player < wanted && player < kSeatPlayers; ++player) {
        if (player == 1u && second_taken) continue;
        if (!seats.device[player]) {
            for (const galaxy::input::DeviceKey& key : order) {
                if (key != first && !seated(key) && find(key) != pads.size()) {
                    seats.device[player] = key;
                    break;
                }
            }
        }
        if (seats.device[player]) {
            const std::size_t index = find(*seats.device[player]);
            taken[player] = pads[index];
            pads[index] = {};
        }
    }
    return taken;
}

galaxy::input::PlayerInput seat_input(const LivePad& pad, const galaxy::input::ControlsConfig& config,
                                      std::uint32_t& pressed) {
    namespace in = galaxy::input;
    using in::GameInput;
    const in::SchemeTuning& tuning = config.tune(pad.sample.scheme);
    const in::LogicalInput logic = in::evaluate_pad_bindings(
        config.table(pad.sample.scheme), pad.sample, in::usable_trigger_threshold(tuning.trigger_threshold), pressed, false);
    pressed = logic.pressed;
    const auto held = [&logic](GameInput target) { return logic.held(target); };
    in::PlayerInput input{};
    input.buttons.a = held(GameInput::A) || held(GameInput::JumpBack);
    input.buttons.b = held(GameInput::B);
    input.buttons.one = held(GameInput::One);
    input.buttons.two = held(GameInput::Two);
    input.buttons.plus = held(GameInput::Plus);
    input.buttons.minus = held(GameInput::Minus);
    input.buttons.home = held(GameInput::Home);
    input.buttons.up = held(GameInput::DpadUp);
    input.buttons.down = held(GameInput::DpadDown);
    input.buttons.left = held(GameInput::DpadLeft);
    input.buttons.right = held(GameInput::DpadRight);
    input.buttons.c = held(GameInput::C);
    input.buttons.z = held(GameInput::Z);
    const in::StickValue stick = in::nunchuk_stick(logic.stick_x, logic.stick_y);
    input.stick_x = stick.x;
    input.stick_y = stick.y;
    input.shake = held(GameInput::Shake) || pad.shake_remote;
    return input;
}

namespace {

std::uint32_t icons_of(galaxy::input::ControlScheme scheme) noexcept {
    using galaxy::input::ControlScheme;
    switch (scheme) {
    case ControlScheme::Keyboard: return LUMA_INPUT_ICONS_KEYBOARD;
    case ControlScheme::Xbox: return LUMA_INPUT_ICONS_XBOX;
    case ControlScheme::SwitchPro:
    case ControlScheme::SwitchPro2: return LUMA_INPUT_ICONS_SWITCH;
    case ControlScheme::PlayStation: return LUMA_INPUT_ICONS_PLAYSTATION;
    case ControlScheme::Steam: return LUMA_INPUT_ICONS_STEAM;
    case ControlScheme::Generic: break;
    }
    return LUMA_INPUT_ICONS_GENERIC;
}

galaxy::luma_input::Hardware hardware_of(const PublishFrame& frame, const galaxy::input::DeviceKey& key) {
    using galaxy::input::ControlScheme;
    galaxy::luma_input::Hardware hardware{};
    const LivePad* pad = nullptr;
    for (const LivePad& each : frame.pads) {
        if (each.sample.connected && key_of(each) == key) pad = &each;
    }
    if (pad == nullptr) return hardware;
    hardware.present = true;
    hardware.icons = icons_of(key.scheme);
    hardware.capabilities = LUMA_INPUT_CAN_RUMBLE;
    if (key.scheme == ControlScheme::SwitchPro) hardware.capabilities |= LUMA_INPUT_CAN_HD_RUMBLE;
    if (key.scheme == ControlScheme::PlayStation && frame.lights) hardware.capabilities |= LUMA_INPUT_CAN_LIGHT;
    for (const galaxy::input::ControllerInfo& info : frame.infos) {
        if (info.scheme != key.scheme || info.slot != key.slot) continue;
        const std::string_view model = info.model != nullptr ? info.model : "";
        hardware.model[model.copy(hardware.model, sizeof(hardware.model) - 1u)] = '\0';
        hardware.battery = info.battery.known() ? static_cast<std::int32_t>(info.battery.percent) : -1;
        hardware.charging = info.battery.charging;
        hardware.wireless = info.link == galaxy::input::ControllerLink::Bluetooth ||
                            info.link == galaxy::input::ControllerLink::Wireless;
        if (info.sensors && info.gyro) hardware.capabilities |= LUMA_INPUT_CAN_GYRO;
        if (info.touch && (key.scheme == ControlScheme::PlayStation || key.scheme == ControlScheme::Steam)) {
            hardware.capabilities |= LUMA_INPUT_CAN_TOUCH;
        }
    }
    hardware.capabilities &= ~pad->lacks;
    if (pad->raw_motion) {
        hardware.accel_valid = true;
        std::copy(std::begin(pad->accel_g), std::end(pad->accel_g), hardware.accel);
        hardware.gyro_valid = !pad->gyro_missing;
        if (hardware.gyro_valid) std::copy(std::begin(pad->gyro_rad), std::end(pad->gyro_rad), hardware.gyro);
    }
    hardware.touch_surface = pad->touch_surface;
    hardware.touch_down = pad->touch_surface && pad->touch_held;
    hardware.touch_x = hardware.touch_down ? pad->touch_at[0] : 0.0f;
    hardware.touch_y = hardware.touch_down ? pad->touch_at[1] : 0.0f;
    return hardware;
}

NebulaInputSample sample_of(const galaxy::input::PlayerInput& input, bool spin) noexcept {
    NebulaInputSample sample{};
    sample.buttons = galaxy::input::button_bits(input.buttons);
    sample.stick[0] = input.stick_x;
    sample.stick[1] = input.stick_y;
    sample.lean[2] = 1.0f;
    sample.sub_lean[2] = 1.0f;
    sample.spin_presses = spin ? 1u : 0u;
    return sample;
}

}  // namespace

void publish_players(const PublishFrame& frame, Seats& seats) {
    namespace service = galaxy::luma_input;
    std::array<std::optional<galaxy::input::DeviceKey>, kSeatPlayers> device{};
    device[0] = frame.main;
    if (frame.co_star != nullptr && frame.co_star->by == PlayerTwo::Controller) device[1] = key_of(frame.co_star->pad);
    for (std::size_t player = 1; player < kSeatPlayers; ++player) {
        const bool seated = frame.seats != nullptr && (*frame.seats)[player].has_value();
        if (!seated) {
            if (seats.gave[player]) {
                service::player_gone(static_cast<std::uint32_t>(player));
                seats.gave[player] = false;
                seats.shaken[player] = false;
            }
            continue;
        }
        const LivePad& pad = *(*frame.seats)[player];
        device[player] = key_of(pad);
        galaxy::input::PlayerInput input = seat_input(pad, *frame.config, seats.pressed[player]);
        if (frame.menu) input = {};
        NebulaInputSample sample = sample_of(input, input.shake && !seats.shaken[player]);
        seats.shaken[player] = input.shake;
        service::game_read(static_cast<std::uint32_t>(player), &sample, LUMA_INPUT_DEVICE_PAD, frame.motors);
        seats.gave[player] = true;
    }
    {
        const std::lock_guard<std::mutex> lock(g_co_star_lock);
        for (std::size_t player = 1; player < kSeatPlayers; ++player) {
            const bool seated = frame.seats != nullptr && (*frame.seats)[player].has_value();
            g_seat_motors[player] = {};
            if (seated) {
                const galaxy::input::SchemeTuning& tuning = frame.config->tune((*frame.seats)[player]->sample.scheme);
                g_seat_motors[player] = {device[player], tuning.vibration ? tuning.rumble : std::uint8_t{0}};
            }
        }
    }
    if (!service::hardware_wanted()) return;
    for (std::uint32_t player = 0; player < kSeatPlayers; ++player) {
        service::publish_hardware(player, device[player] ? hardware_of(frame, *device[player]) : service::Hardware{});
        if (frame.lights) {
            const service::LightChoice choice = service::light_choice(player);
            galaxy::input::haptics::Light light{};
            if (choice.set && frame.focused) light = {true, {choice.red, choice.green, choice.blue}};
            galaxy::input::haptics::bus().light(player, light);
        }
    }
    if (frame.keys != nullptr) service::publish_keys(frame.keys->keys, frame.focused && !frame.menu && !service::text_open());
}

}  // namespace controls

std::uint32_t seat_of(galaxy::input::DeviceKey device, bool* in_use) noexcept {
    const std::lock_guard<std::mutex> lock(g_co_star_lock);
    std::uint32_t found = 0u;
    bool any = false;
    for (std::uint32_t player = 1; player < 4u; ++player) {
        if (!g_seat_motors[player].device) continue;
        any = true;
        if (*g_seat_motors[player].device == device) found = player;
    }
    if (in_use != nullptr) *in_use = any;
    return found;
}

bool seat_motor(std::uint32_t player, galaxy::input::DeviceKey* device, std::uint8_t* strength) noexcept {
    const std::lock_guard<std::mutex> lock(g_co_star_lock);
    if (player == 0u || player >= 4u || !g_seat_motors[player].device) return false;
    *device = *g_seat_motors[player].device;
    *strength = g_seat_motors[player].strength;
    return true;
}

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
