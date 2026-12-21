// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A controller's battery out of each kind's report, and when the corner sign shows it (galaxy/pad_battery.h).
#include "galaxy/pad_battery.h"

#include <array>
#include <iostream>
#include <string_view>

namespace {
using namespace galaxy::input;
using galaxy::BatterySign;
int failures = 0;
void expect(bool ok, std::string_view what) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << what << '\n';
    }
}
}  // namespace

int main() {
    std::array<std::uint8_t, 64> state{};
    state[29] = 0x03u;
    expect(dualshock4_battery(state) == PadBattery{35u, false}, "a DualShock 4 on its battery");
    state[29] = 0x1Au;
    expect(dualshock4_battery(state) == PadBattery{100u, true}, "a DualShock 4 on its cable");
    state[29] = 0x1Bu;
    expect(dualshock4_battery(state) == PadBattery{100u, false}, "a DualShock 4 full");
    expect(!dualshock4_battery(std::span(state).first(20)).known(), "a short report says nothing");
    state[52] = 0x01u;
    expect(dualsense_battery(state) == PadBattery{15u, false}, "a DualSense nearly empty");
    state[52] = 0x17u;
    expect(dualsense_battery(state) == PadBattery{75u, true}, "a DualSense charging");
    state[52] = 0x20u;
    expect(dualsense_battery(state) == PadBattery{100u, false}, "a DualSense full");
    state[52] = 0xB0u;
    expect(!dualsense_battery(state).known(), "a battery fault is no level");
    const std::array<std::uint8_t, 3> pro{0x30u, 0x11u, 0x50u};
    expect(switch_battery(pro) == PadBattery{50u, true}, "a Pro Controller at half, charging");
    const std::array<std::uint8_t, 3> simple{0x3Fu, 0x11u, 0x20u};
    expect(!switch_battery(simple).known(), "its simple report has no battery");
    const std::array<std::uint8_t, 3> low{0x30u, 0x11u, 0x00u};
    expect(switch_battery(low).percent == 5u, "empty is not nothing");
    expect(!xinput_battery(1u, 3u).known() && !xinput_battery(0xFFu, 0u).known() && xinput_battery(2u, 1u).percent == 20u &&
               xinput_battery(3u, 9u).percent == 100u, "XInput's kinds and levels");
    expect(sdl_battery(1, 42) == PadBattery{42u, false} && sdl_battery(3, 10).charging && !sdl_battery(2, 50).known() &&
               !sdl_battery(1, -1).known() && !sdl_battery(-1, 50).known(), "SDL's power states");
    expect(remote_battery(0u).percent == 5u && remote_battery(1u).percent == 25u && remote_battery(9u).percent == 100u, "a Wii Remote's bars");
    for (unsigned percent = 0u; percent <= 255u; ++percent) {
        for (const bool charging : {false, true}) {
            const PadBattery battery{static_cast<std::uint8_t>(percent), charging};
            if (unpack_battery(pack(battery)) != battery) expect(false, "the word keeps it");
        }
    }
    const PadBattery at_20{20u, false};
    const PadBattery at_21{21u, false};
    const PadBattery wired{};
    expect(battery_sign_word(at_20, BatterySign::Low) == 21u && battery_sign_word(at_21, BatterySign::Low) == 0u, "low: 20% and less");
    expect(battery_sign_word({10u, true}, BatterySign::Low) == 0u, "low, but it is charging");
    expect(battery_sign_word({10u, true}, BatterySign::Always) == 0x10Bu && battery_sign_word(at_21, BatterySign::Always) == 22u, "always");
    expect(battery_sign_word(at_20, BatterySign::Off) == 0u && battery_sign_word(wired, BatterySign::Always) == 0u, "off, or no battery");
    if (failures == 0) std::cout << "pad battery: all passed\n";
    return failures == 0 ? 0 : 1;
}
