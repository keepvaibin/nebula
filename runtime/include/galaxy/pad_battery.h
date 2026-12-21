// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A controller's battery as its reports say it, and whether the sign in the picture's corner shows it
// (runtime_settings.ini battery_sign). Header only: pad_battery_tests.cpp.

#include "galaxy/runtime_settings.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

namespace galaxy::input {

struct PadBattery {
    static constexpr std::uint8_t kUnknown = 0xFFu;  // a wired controller without a battery, or one that does not say
    std::uint8_t percent = kUnknown;                 // 0 to 100
    bool charging = false;                           // on its cable: no sign but under "always"

    [[nodiscard]] constexpr bool known() const noexcept { return percent <= 100u; }
    friend constexpr bool operator==(const PadBattery&, const PadBattery&) noexcept = default;
};

// One word of it, for an atomic.
[[nodiscard]] constexpr std::uint16_t pack(PadBattery battery) noexcept {
    return static_cast<std::uint16_t>(battery.percent | (battery.charging ? 0x100u : 0u));
}
[[nodiscard]] constexpr PadBattery unpack_battery(std::uint16_t word) noexcept {
    return {static_cast<std::uint8_t>(word & 0xFFu), (word & 0x100u) != 0u};
}

// Sony's status byte in a full input report: the level in tenths in its low four bits. `state` is where the report's state
// starts (after the report's number and, over Bluetooth, its header). DualShock 4: byte 29, bit 4 on a cable, 11 full.
// DualSense: byte 52, its high four bits 1 charging and 2 full; others (a fault of the battery's) are unknown.
[[nodiscard]] inline PadBattery dualshock4_battery(std::span<const std::uint8_t> state) noexcept {
    if (state.size() <= 29u) return {};
    const unsigned level = state[29] & 0x0Fu;
    const bool cable = (state[29] & 0x10u) != 0u;
    return {static_cast<std::uint8_t>(level < 10u ? level * 10u + 5u : 100u), cable && level < 11u};
}
[[nodiscard]] inline PadBattery dualsense_battery(std::span<const std::uint8_t> state) noexcept {
    if (state.size() <= 52u) return {};
    const unsigned level = state[52] & 0x0Fu;
    switch (state[52] >> 4u) {
    case 0u: return {static_cast<std::uint8_t>(std::min(level * 10u + 5u, 100u)), false};
    case 1u: return {static_cast<std::uint8_t>(std::min(level * 10u + 5u, 100u)), true};
    case 2u: return {100u, false};
    default: return {};
    }
}

// The Switch Pro Controller and the Joy-Cons: byte 2 of a state report (0x21, 0x30, 0x31), four steps in its top three
// bits and the charger in the next.
[[nodiscard]] inline PadBattery switch_battery(std::span<const std::uint8_t> report) noexcept {
    if (report.size() < 3u || (report[0] != 0x21u && report[0] != 0x30u && report[0] != 0x31u)) return {};
    const unsigned level = std::min(report[2] >> 5u, 4);
    return {static_cast<std::uint8_t>(level == 0u ? 5u : level * 25u), (report[2] & 0x10u) != 0u};
}

// XInput's battery (XInputGetBatteryInformation): type 2 alkaline and 3 NiMH have a level of 0 empty to 3 full; 1 is wired
// and 0xFF unknown. "Low" is its second step.
[[nodiscard]] constexpr PadBattery xinput_battery(unsigned type, unsigned level) noexcept {
    if (type != 2u && type != 3u) return {};
    constexpr std::uint8_t kLevels[] = {5u, 20u, 60u, 100u};
    return {kLevels[std::min(level, 3u)], false};
}

// SDL's power state (SDL_GetGamepadPowerInfo: 1 on its battery, 2 without one, 3 charging, 4 full) and level, -1 unknown.
[[nodiscard]] constexpr PadBattery sdl_battery(int state, int percent) noexcept {
    if ((state != 1 && state != 3 && state != 4) || percent < 0 || percent > 100) return {};
    return {static_cast<std::uint8_t>(percent), state == 3};
}

// A Wii Remote's four bars.
[[nodiscard]] constexpr PadBattery remote_battery(unsigned bars) noexcept {
    return {static_cast<std::uint8_t>(bars == 0u ? 5u : std::min(bars, 4u) * 25u), false};
}

// Low: what the sign warns of.
inline constexpr unsigned kLowBattery = 20u;

// The corner sign's word (NEBULA_OPTION_PAD_BATTERY): the percent plus 1 with bit 8 for charging, 0 no sign.
[[nodiscard]] constexpr std::uint32_t battery_sign_word(PadBattery battery, BatterySign sign) noexcept {
    if (!battery.known() || sign == BatterySign::Off) return 0u;
    if (sign == BatterySign::Low && (battery.percent > kLowBattery || battery.charging)) return 0u;
    return battery.percent + 1u + (battery.charging ? 0x100u : 0u);
}

}  // namespace galaxy::input
