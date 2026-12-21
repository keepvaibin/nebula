// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The haptics bus (haptics_bus.h): each player's light, the player colours in co-star mode, the neutral otherwise.
#include "galaxy/input/haptics_bus.h"
#if defined(_WINDOWS_) || defined(_INC_WINDOWS)
#error Haptics bus tests must not include Windows.h
#endif

#include <cstdio>

namespace {
int g_failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++g_failures;
    }
}
}  // namespace

int main() {
    using namespace galaxy::input::haptics;
    Bus bus;
    check(light_of(0, bus.read(0), false) == kNeutralLight, "one player: the neutral light");
    check(light_of(0, bus.read(0), true) == kPlayerLights[0] && light_of(1, bus.read(1), true) == kPlayerLights[1],
          "co-star: player 1 blue, player 2 red");
    check(kPlayerLights[0] != kPlayerLights[1] && kPlayerLights[0] != kNeutralLight, "the colours tell the players apart");
    const std::uint32_t before = bus.generation();
    bus.light(1, {true, {0x10, 0xff, 0x10}});
    check(bus.generation() == before + 1u, "a new light is a change");
    check(light_of(1, bus.read(1), true) == Rgb{0x10, 0xff, 0x10} && light_of(1, bus.read(1), false) == Rgb{0x10, 0xff, 0x10},
          "a light set for a player wins over its colour");
    check(light_of(0, bus.read(0), true) == kPlayerLights[0], "another player's light is its own");
    bus.light(1, {true, {0x10, 0xff, 0x10}});
    check(bus.generation() == before + 1u, "the same light again is no change");
    bus.light(1, {false, {0x99, 0x99, 0x99}});
    check(bus.read(1) == Light{} && bus.generation() == before + 2u, "a light let go forgets its colour");
    bus.light(7, {true, {1, 2, 3}});
    check(bus.generation() == before + 2u && light_of(7, {true, {1, 2, 3}}, true) == kNeutralLight,
          "a player past the two is ignored");
    bus.light(0, {true, {5, 6, 7}});
    bus.clear();
    check(bus.read(0) == Light{} && bus.read(1) == Light{}, "clear: every player's own light again");
    if (g_failures != 0) {
        std::fprintf(stderr, "haptics bus: %d failed\n", g_failures);
        return 1;
    }
    std::printf("haptics bus: all passed\n");
    return 0;
}
