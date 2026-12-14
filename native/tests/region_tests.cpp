// SPDX-License-Identifier: GPL-3.0-only
// Which of the releases' own code the game follows (Game/System/NebulaRegion.hpp), for each release's letter.
#include "Game/System/NebulaRegion.hpp"

#include <stdio.h>

namespace {
    char sRegion;
}

extern "C" char nebula_game_region(void) {
    return sRegion;
}

int main() {
    const struct {
        char region;
        bool europe, japan, korea, changes;
    } cases[] = {{'E', false, false, false, false}, {'P', true, false, false, true}, {'J', false, true, false, false}, {'K', false, false, true, true}};
    int failed = 0;
    for (const auto& rCase : cases) {
        sRegion = rCase.region;
        if (NebulaRegion::isEurope() != rCase.europe || NebulaRegion::isJapan() != rCase.japan || NebulaRegion::isKorea() != rCase.korea ||
            NebulaRegion::hasEuropesChanges() != rCase.changes) {
            printf("FAIL RMG%c01 is taken for another release\n", rCase.region);
            failed++;
        }
    }
    if (failed == 0) {
        printf("region tests passed\n");
    }
    return failed == 0 ? 0 : 1;
}
