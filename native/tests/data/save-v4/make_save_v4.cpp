// SPDX-License-Identifier: GPL-3.0-only
// How Nebula.sav beside this file was made: by the game's save code at the base of G8.1b (5b4b79bec, version 4: each
// user file in the console's chunk layout), filled with the save tests' set of values (save_world.cpp). Not built
// since: the version 4 writer is gone. At 5b4b79bec it was built on the PC (clang) as a native test of these sources with
// save_world.cpp (SAVE_WORLD_FILL_ONLY defined) and the game sources native_save_records_tests lists, and its output
// (the file in hex, 64 bytes a line, between "NEBULA_SAVE_V4 <length>" and "END") written to Nebula.sav.
#include "../../save_world.hpp"

#include "Game/System/SaveDataHandler.hpp"
#include "Game/System/UserFile.hpp"

#include <cstdio>

int main() {
    // As the game's start holds the save: every user file blank, then the set's users stored.
    UserFile* const pBlank = new UserFile();
    SaveDataHandler* const pHandler = new SaveDataHandler(pBlank);
    for (int user = 1; user <= SaveWorld::cFilledUsers; user++) {
        UserFile* const pUserFile = new UserFile();
        SaveWorld::fill(pUserFile, user);
        pHandler->storeUserFile(pUserFile);
    }

    u8* pSave = nullptr;
    u32 length = 0;
    if (!pHandler->makeSave(&pSave, &length)) {
        printf("no memory\n");
        return 1;
    }
    printf("NEBULA_SAVE_V4 %u\n", length);
    for (u32 i = 0; i < length; i++) {
        printf("%02x%s", pSave[i], (i % 64 == 63 || i + 1 == length) ? "\n" : "");
    }
    printf("END\n");
    delete[] pSave;
    return 0;
}
