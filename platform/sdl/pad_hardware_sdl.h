// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// What a controller SDL opened has beyond buttons and sticks, and its motors and light (the input service's
// controller_info, rumble_ex and set_light). The window's thread, with SDL's pads (host_window_sdl.cpp).

#include "galaxy/input/haptics_bus.h"
#include "galaxy/rumble.h"
#include "sdl_host.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cstdint>

namespace galaxy::sdl {

[[nodiscard]] inline PadHardware pad_hardware_of(SDL_Gamepad* pad) noexcept {
    PadHardware hardware;
    if (const SDL_PropertiesID has = SDL_GetGamepadProperties(pad); has != 0u) {
        hardware.light = SDL_GetBooleanProperty(has, SDL_PROP_GAMEPAD_CAP_RGB_LED_BOOLEAN, false);
        hardware.motors = SDL_GetBooleanProperty(has, SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false);
    }
    hardware.wireless = SDL_GetGamepadConnectionState(pad) == SDL_JOYSTICK_CONNECTION_WIRELESS;
    hardware.call(SDL_GetGamepadName(pad));
    return hardware;
}

using Motors = std::array<input::rumble::MotorLevels::Level, input::rumble::MotorLevels::kPlayers>;

// The levels of the pad `id`: every player's that plays with it, each motor at the strongest.
[[nodiscard]] inline input::rumble::MotorLevels::Level motors_of(const Motors& motors, std::uint32_t id) noexcept {
    input::rumble::MotorLevels::Level out{id, 0u, 0u};
    for (const auto& motor : motors) {
        if (motor.pad == id) {
            out.low = std::max(out.low, motor.low);
            out.high = std::max(out.high, motor.high);
        }
    }
    return out;
}

[[nodiscard]] inline bool names_pad(const Motors& motors, std::uint32_t id) noexcept {
    return std::any_of(motors.begin(), motors.end(), [id](const auto& motor) { return motor.pad == id; });
}

// Sent for 100 ms, which outlasts the next renewal.
inline void run_motors(SDL_Gamepad* pad, const input::rumble::MotorLevels::Level& level) noexcept {
    (void)SDL_RumbleGamepad(pad, static_cast<Uint16>(level.low), static_cast<Uint16>(level.high),
                            (level.low | level.high) != 0u ? 100u : 0u);
}

// The light a pad has when nobody asks for one: SDL's own for its player number (SDL gives no way to hand a light it was
// told back, so this is its table for the DualShock 4 and the DualSense).
[[nodiscard]] inline input::haptics::Rgb own_light(int player_index) noexcept {
    constexpr input::haptics::Rgb kOwn[] = {{0x00, 0x00, 0x40}, {0x40, 0x00, 0x00}, {0x00, 0x40, 0x00}, {0x20, 0x00, 0x20},
                                            {0x20, 0x10, 0x00}, {0x00, 0x10, 0x10}, {0x10, 0x10, 0x10}};
    return kOwn[player_index >= 0 ? static_cast<std::size_t>(player_index) % std::size(kOwn) : 0u];
}

// The light a player's mod wants on the pad `pad` (0: none), and what the pads were told last.
struct PadLight {
    std::uint32_t pad = 0u;
    input::haptics::Rgb rgb{};
    friend bool operator==(const PadLight&, const PadLight&) = default;
};
using PadLights = std::array<PadLight, input::haptics::kPlayers>;

// `wanted` on the pad when it is one's, its own again when only `sent` had it.
inline void light_pad(SDL_Gamepad* pad, const PadLights& wanted, const PadLights& sent) noexcept {
    const std::uint32_t id = SDL_GetGamepadID(pad);
    const auto find = [id](const PadLights& lights) {
        return std::find_if(lights.begin(), lights.end(), [id](const PadLight& light) { return light.pad == id; });
    };
    if (id == 0u) {
        return;
    }
    if (const auto now = find(wanted); now != wanted.end()) {
        (void)SDL_SetGamepadLED(pad, now->rgb[0], now->rgb[1], now->rgb[2]);
    } else if (find(sent) != sent.end()) {
        const input::haptics::Rgb own = own_light(SDL_GetGamepadPlayerIndex(pad));
        (void)SDL_SetGamepadLED(pad, own[0], own[1], own[2]);
    }
}

}  // namespace galaxy::sdl
