// SPDX-License-Identifier: GPL-3.0-only
// The save tests' world (save_world.cpp): three galaxies of the tests' own in place of the game's tables, the rest of
// the game and the host stood in for, and one set of save values. The same file built at the base of G8.1b wrote the
// version 4 Nebula.sav in data/save-v4 (make_save_v4.cpp there); save_records_tests.cpp converts it and checks every
// value of the set.
#pragma once

#include <nebula_types.h>

class UserFile;

namespace SaveWorld {
    // The galaxies: three missions; eleven missions (past the console's eight); one with no star (spin paths only).
    extern const char cGarden[];
    extern const char cLong[];
    extern const char cNoStar[];

    // The galaxies as they are with a mod away that brought the garden and the long one's missions past its third; what is made then has
    // room for those alone.
    void setModAway(bool isAway);

    // The users the set fills; the others stay as a blank user file is.
    const int cFilledUsers = 2;

    // pUserFile as user `user`'s file (1 or 2; user 1 plays Mario, user 2 Luigi): every value of the set.
    // `console`: as a console's file holds it, with no mods' values (a console never wrote them).
    void fill(UserFile* pUserFile, int user, bool console = false);
    // The failures of user `user`'s values in pUserFile (each printed with pWhere); for a user past cFilledUsers, of a
    // blank user's. `chunks`: the file was read in the console's chunk layout (to convert it), so its lives are as saved.
    // `console`: the file came from a console's (fill's `console`), so it holds no mods' values.
    int check(UserFile* pUserFile, int user, const char* pWhere, bool chunks = false, bool console = false);

    // The module's log since the last call, its lines kept (nebula_log).
    const char* takeLog();

    // The host's save requests, stood in for: taken in order (the host's one worker), a started request stays with the
    // host until endRequest ends the oldest with `result` (a SaveRequest::Result). The requests started so far, those
    // still with the host, and whether the last started was a write.
    int startedRequests();
    int pendingRequests();
    bool lastStartedWrite();
    void endRequest(int result);
    // The bytes of the last write started, and those the reads the world ends from now on give.
    const u8* lastWritten(u32* pSize);
    void setReadBytes(const u8* pBytes, u32 size);
    // The host's steady clock (NebulaClock), moved on.
    void advanceClockNs(s64 ns);
}  // namespace SaveWorld
