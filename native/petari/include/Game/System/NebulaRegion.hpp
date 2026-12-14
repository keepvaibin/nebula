#pragma once

extern "C" char nebula_game_region(void);

// The release the game is: North America (RMGE01), Europe (RMGP01), Japan (RMGJ01) or Korea (RMGK01), from the host
// (NebulaModule.c). Where the releases differ (ScenarioSelectLayout's comet notice, ShockWaveGenerator's camera and
// clipping, the Korean release's own), the native game follows the release it is.
namespace NebulaRegion {
    inline bool isEurope() {
        return nebula_game_region() == 'P';
    }

    inline bool isJapan() {
        return nebula_game_region() == 'J';
    }

    inline bool isKorea() {
        return nebula_game_region() == 'K';
    }

    // Europe's release came after the American and Japanese ones and changed a few objects' code; Korea's, the last, has
    // those changes too (its functions are Europe's, instruction for instruction as long).
    inline bool hasEuropesChanges() {
        return isEurope() || isKorea();
    }
};  // namespace NebulaRegion
