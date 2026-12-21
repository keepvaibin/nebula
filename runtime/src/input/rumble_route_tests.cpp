// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/input/rumble_route.h"
#if defined(_WINDOWS_) || defined(_INC_WINDOWS)
#error Rumble routing tests must not include Windows.h
#endif
#include <array>
#include <iostream>

int main() {
    using namespace galaxy::host;
    using galaxy::input::ControlScheme;
    const std::array families{ControlScheme::SwitchPro,ControlScheme::SwitchPro2,ControlScheme::PlayStation,
                              ControlScheme::Steam,ControlScheme::Generic};
    const std::array<std::uint8_t,3> slots{0,1,15};
    unsigned cases = 0, failures = 0;
    for (const auto requested : families) for (const auto connected : families)
        for (const auto wanted : slots) for (const auto actual : slots) {
            const RumbleTarget target{RumbleTarget::Kind::Hid,wanted,requested};
            const bool selected = rumble_targets_hid_device(target,{connected,actual});
            if (selected != (requested == connected && wanted == actual)) ++failures;
            ++cases;
        }
    for (const auto kind : {RumbleTarget::Kind::None,RumbleTarget::Kind::XInput}) {
        if (rumble_targets_hid_device({kind,0,ControlScheme::SwitchPro},{ControlScheme::SwitchPro,0})) ++failures;
        ++cases;
    }
    // Two players (co-star): each controller runs at its own player's level; a controller nobody names is off.
    const auto check = [&](bool ok, const char* what) {
        ++cases;
        if (!ok) {
            ++failures;
            std::cout << "FAIL: " << what << "\n";
        }
    };
    const PlayerMotor one{{RumbleTarget::Kind::XInput, 0}, 200, 50};
    const PlayerMotor two{{RumbleTarget::Kind::Hid, 1, ControlScheme::PlayStation}, 90, 80};
    const std::array players{one, two};
    check(xinput_slot_run(players, 0) == MotorRun{200, 50}, "player 1's XInput pad runs at player 1's level");
    check(xinput_slot_run(players, 1) == MotorRun{}, "another XInput slot stays off");
    check(hid_device_run(players, {ControlScheme::PlayStation, 1}) == MotorRun{90, 80},
          "player 2's DualSense runs at player 2's level and strength");
    check(hid_device_run(players, {ControlScheme::PlayStation, 0}) == MotorRun{}, "a HID pad nobody plays stays off");
    const std::array both{PlayerMotor{{RumbleTarget::Kind::XInput, 2}, 40, 100}, PlayerMotor{{RumbleTarget::Kind::XInput, 2}, 120, 30}};
    check(xinput_slot_run(both, 2) == MotorRun{120, 30}, "two players on one pad: the stronger level");
    const std::array silent{PlayerMotor{{RumbleTarget::Kind::XInput, 3}, 255, 0}};
    check(xinput_slot_run(silent, 3) == MotorRun{}, "vibration off (strength 0) runs nothing");
    std::cout << "Native rumble family/slot matrix cases=" << cases << " mismatches=" << failures
              << "; non-HID targets and two players checked\n";
    return failures ? 1 : 0;
}
