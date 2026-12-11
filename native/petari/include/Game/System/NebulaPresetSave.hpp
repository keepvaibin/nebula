#pragma once

// Dev Mode's 120-star preset save (--dev-save preset:120stars, CONTRACT-M1-M2 7): the first start on the preset's own
// save folder, with no save there yet, gets user file 1 as a finished game, made from the game's own data.

#include <nebula_types.h>

class SaveDataHandler;
class UserFile;

namespace NebulaPresetSave {
    // Whether the host asks for the preset (NEBULA_OPTION_DEV_PRESET_SAVE).
    bool isAsked();
    // `pFile` made Mario's user file 1, finished, by the game's own tables (the scenario data, the progression table,
    // the story progress table): every Power Star of the game's own galaxies but the Grand Finale's (the 121st), each
    // scenario seen, the story at its last event, every galaxy's hungry Luma fed, every saved progression row the game
    // would set by then set as it sets them, the ending seen. `pScratch` (`room` bytes) holds a blank file while it is
    // made. The Power Stars given.
    s32 fillComplete(UserFile* pFile, u8* pScratch, u32 room);
    // SaveDataHandleSequence's start with no save at all: when the preset is asked, file 1 made a finished game in the
    // handler's files (storeUserFile), to be written at once as an import is. False when it is not asked.
    bool start(SaveDataHandler* pHandler);
}  // namespace NebulaPresetSave
