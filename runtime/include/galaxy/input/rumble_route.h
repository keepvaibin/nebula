// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "galaxy/controller_hid.h"

#include <cstdint>
#include <span>

namespace galaxy::host {
// A paired Joy-Con half supplies its pair's logical slot.
bool rumble_targets_hid_device(const RumbleTarget& target, input::DeviceKey device) noexcept;

// One player's vibration as the controller worker runs it: its controller, the game's level after the gate (0: off)
// and its strength in percent. Player 1, then player 2 (co-star).
struct PlayerMotor {
    RumbleTarget target{};
    std::uint8_t level = 0;
    std::uint8_t strength = 0;
    std::uint8_t low = 0, high = 0;  // RumbleRequest's split
    float low_hz = 0.0f, high_hz = 0.0f;
};
struct MotorRun {
    std::uint8_t level = 0;
    std::uint8_t strength = 0;
    std::uint8_t low = 0, high = 0;
    float low_hz = 0.0f, high_hz = 0.0f;
    friend bool operator==(MotorRun, MotorRun) = default;
};
// What an XInput slot's motors, or a HID controller's, run at: the player's whose controller it is; where both players
// name the same controller (a co-star on player 1's own pad cannot happen, but a stale target can) the stronger. None: off.
[[nodiscard]] MotorRun xinput_slot_run(std::span<const PlayerMotor> players, std::uint32_t slot) noexcept;
[[nodiscard]] MotorRun hid_device_run(std::span<const PlayerMotor> players, input::DeviceKey device) noexcept;

// Player 2's vibration (co-star mode) to the controller worker, as publish_rumble_request is player 1's: renewed with
// every input sample, a stale one stops. Windows (controller_hid.cpp).
void publish_co_star_rumble_request(const RumbleRequest& request) noexcept;
}  // namespace galaxy::host
