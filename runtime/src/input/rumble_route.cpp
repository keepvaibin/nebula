// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/input/rumble_route.h"
#if defined(_WINDOWS_) || defined(_INC_WINDOWS)
#error Rumble routing must not include Windows.h
#endif

namespace galaxy::host {
bool rumble_targets_hid_device(const RumbleTarget& target, input::DeviceKey device) noexcept {
    return target.kind == RumbleTarget::Kind::Hid && input::scheme_uses_hid(device.scheme) &&
           target.scheme == device.scheme && target.slot == device.slot;
}

namespace {
void take(MotorRun& run, const PlayerMotor& player) noexcept {
    if (player.level == 0u || player.strength == 0u) return;
    if (player.level > run.level || (player.level == run.level && player.strength > run.strength)) {
        run = {player.level, player.strength, player.low, player.high, player.low_hz, player.high_hz};
    }
}
}  // namespace

MotorRun xinput_slot_run(std::span<const PlayerMotor> players, std::uint32_t slot) noexcept {
    MotorRun run;
    for (const PlayerMotor& player : players) {
        if (player.target.kind == RumbleTarget::Kind::XInput && player.target.slot == slot) take(run, player);
    }
    return run;
}

MotorRun hid_device_run(std::span<const PlayerMotor> players, input::DeviceKey device) noexcept {
    MotorRun run;
    for (const PlayerMotor& player : players) {
        if (rumble_targets_hid_device(player.target, device)) take(run, player);
    }
    return run;
}
}  // namespace galaxy::host
