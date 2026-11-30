#pragma once

#include <nebula_types.h>

class SoundID;

namespace AudStageBgmWrap {
    // The scenarios of a group's row of music.
    const s32 cScenarioRow = 6;
    // Whether scenario `scenarioNo` (from 1) is in the row of group `group` of `groups`: a scenario past the disc's six (added
    // content) is not, and plays the stage's own music.
    inline bool inScenarioRow(s32 group, s32 groups, s32 scenarioNo) {
        return group >= 0 && group < groups && scenarioNo >= 1 && scenarioNo <= cScenarioRow;
    }
    SoundID changeStageNameToSoundID(const char*, const char*, s32);
    SoundID getCometEventBgm(const char*);
    SoundID getKoopaFortressAppearBgm(const char*);
};  // namespace AudStageBgmWrap
