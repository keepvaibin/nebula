// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The SDL hosts' motor value (rumble_level_sdl.h): full level at full strength runs a motor at full, the strength is a
// percent, vibration off runs nothing, and a strength past 100 is full.
#include "rumble_level_sdl.h"

#include <cmath>
#include <cstdio>

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAILED: %s\n", what);
        ++g_failures;
    }
}

bool near(float a, float b) {
    return std::fabs(a - b) <= 1e-6f;
}

}  // namespace

int main() {
    using galaxy::sdl::motor_level;
    check(near(motor_level(255, 100), 1.0f), "full level at full strength runs the motor at full (not 39%)");
    check(motor_level(255, 100) > 0.392f, "full strength is above 100/255 of the motor");
    check(near(motor_level(255, 50), 0.5f), "half strength halves the motor");
    check(near(motor_level(255, 10), 0.1f), "the least strength the controls give is a tenth");
    check(near(motor_level(128, 100), 128.0f / 255.0f), "the game's level is a byte");
    check(near(motor_level(51, 50), 0.1f), "level and strength multiply");
    check(motor_level(255, 0) == 0.0f, "vibration off runs nothing");
    check(motor_level(0, 100) == 0.0f, "a still game runs nothing");
    check(near(motor_level(255, 200), 1.0f), "a strength past 100 is full, never past it");
    static_assert(motor_level(255, 100) == 1.0f, "a constant expression");
    using galaxy::sdl::two_motors;
    using galaxy::sdl::TwoMotors;
    check(two_motors(120, {}, false) == TwoMotors{120, 120}, "the game's level runs both motors");
    check(two_motors(120, {200, 0, 0.0f, 0.0f}, false) == TwoMotors{200, 0}, "a mod's stronger pair runs them apart");
    check(two_motors(120, {60, 90, 0.0f, 0.0f}, false) == TwoMotors{120, 120}, "a weaker pair stands back for the game");
    check(two_motors(120, {200, 10, 0.0f, 0.0f}, true) == TwoMotors{}, "a menu holds them");
    if (g_failures == 0) std::puts("rumble_level_sdl: all passed");
    return g_failures == 0 ? 0 : 1;
}
