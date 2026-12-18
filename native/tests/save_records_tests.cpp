// SPDX-License-Identifier: GPL-3.0-only
// The save as named records (G8.1b): the galaxy record never written past its room (G8.1's proof 4), and a version 4
// Nebula.sav written at the step's base (data/save-v4) converted once to version 5 with every value equal, a version 5
// one read as it is (the card's proof 3; the host keeps the version 4 file: runtime save_files_tests). Console saves
// only through the importer (G8.1c): a Wii (big-endian) and a Switch (little-endian version 2) GameData.bin made by the
// base's save code (data/console-saves) each converted once to version 5 with every value equal, by the per-file
// import and at the start, the console file left as it was; the game's load names no GameData.bin (G8.1's proof 1;
// the host's half, the file found once and kept: runtime save_transfer_tests).
#include "save_world.hpp"

#include "Game/System/GameDataGalaxyStorage.hpp"
#include "Game/System/GameDataHolder.hpp"
#include "Game/System/GameDataPlayerStatus.hpp"
#include "Game/System/ModGalaxyChunk.hpp"
#include "Game/System/SaveBytes.hpp"
#include "Game/System/SaveDataHandler.hpp"
#include "Game/System/SaveFileFormat.hpp"
#include "Game/System/SaveFileId.hpp"
#include "Game/Util/HashUtil.hpp"
#include "Game/System/UserFile.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

#ifndef NEBULA_SAVE_V4_FIXTURE
#error "NEBULA_SAVE_V4_FIXTURE names the version 4 Nebula.sav (native/tests/CMakeLists.txt)"
#endif
#if !defined(NEBULA_CONSOLE_WII_FIXTURE) || !defined(NEBULA_CONSOLE_SWITCH_FIXTURE)
#error "NEBULA_CONSOLE_WII_FIXTURE and NEBULA_CONSOLE_SWITCH_FIXTURE name the console saves (native/tests/CMakeLists.txt)"
#endif

namespace {
    int sFailures;

    // The game makes its save handler and the users' files once and never frees them (a handler's buffers are the
    // permanent arena's, and it has no destructor). The tests make more of each; every one is kept for the process the
    // same way, so the leak checker of the address sanitizer build sees them held, not lost.
    std::vector< void* > sKept;

    template < typename T > T* kept(T* p) {
        sKept.push_back(p);
        return p;
    }

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    // What the tests make lives as long as the program: the game's holders give nothing back, and a leak checker
    // must not count them. Volatile: an optimiser would otherwise make these pointers main's own (they are this
    // file's alone), and the leak checker would find the objects held by nothing.
    GameDataAllGalaxyStorage* volatile sWritten;
    GameDataAllGalaxyStorage* volatile sRead;
    UserFile* volatile sBlank;
    UserFile* volatile sFilled;
    UserFile* volatile sLoaded;
    SaveDataHandler* volatile sHandler;
    SaveDataHandler* volatile sStart;

    u32 readU32(const u8* pBytes) {
        u32 value;
        memcpy(&value, pBytes, sizeof(value));
        return value;
    }

    void testGalaxyRoom() {
        expect(static_cast< u16 >(MR::getHashCode(SaveWorld::cGarden)) != static_cast< u16 >(MR::getHashCode(SaveWorld::cLong)),
               "galaxies: the test's two galaxies have their own 16-bit hashes (as the old chunk keys them)");
        sWritten = kept(new GameDataAllGalaxyStorage());
        sWritten->makeAccessor(SaveWorld::cGarden, 2).setPowerStarFlag(true);
        sWritten->makeAccessor(SaveWorld::cLong, 11).setFlagAlreadyVisited(true);
        sWritten->makeAccessor(SaveWorld::cLong, 9).updateMaxCoinNum(321);

        static u8 sRoom[1024];
        SaveWriter whole(sRoom, sizeof(sRoom));
        sWritten->writeRecord(whole);
        const s32 size = whole.getPosition();
        expect(!whole.isOver() && size > 0, "galaxies: the record fits a room of its size");

        // Every smaller room: the writer is over and not a byte past the room is written.
        bool bounded = true;
        static u8 sSmall[1024];
        for (s32 room = 0; room < size; room++) {
            memset(sSmall, 0xCD, sizeof(sSmall));
            SaveWriter writer(sSmall, room);
            sWritten->writeRecord(writer);
            bool kept = writer.isOver() && writer.getPosition() <= room;
            for (u32 i = static_cast< u32 >(room); i < sizeof(sSmall); i++) {
                kept = kept && sSmall[i] == 0xCD;
            }
            if (!kept) {
                printf("  a room of %d bytes of %d: written past it\n", room, size);
            }
            bounded = bounded && kept;
        }
        expect(bounded, "galaxies: the record is bounded by its room (G8.1's proof 4)");

        // Read back whole, by name.
        sRead = kept(new GameDataAllGalaxyStorage());
        SaveReader reader(sRoom, size);
        expect(sRead->readRecord(reader) == ChunkRead::Ok && reader.getAvailable() == 0, "galaxies: the record reads whole");
        expect(sRead->makeAccessor(SaveWorld::cGarden, 2).hasPowerStar() && !sRead->makeAccessor(SaveWorld::cGarden, 1).hasPowerStar() &&
                   sRead->makeAccessor(SaveWorld::cLong, 11).isAlreadyVisited() &&
                   sRead->makeAccessor(SaveWorld::cLong, 9).getMaxCoinNum() == 321,
               "galaxies: the values read back");

        // The story's progress past a byte (G8.4, P-192): the record keeps the table's u32 whole.
        GameDataPlayerStatus progressWritten;
        progressWritten.initializeData();
        progressWritten.mStoryProgress = 300;
        static u8 sPlayer[64];
        SaveWriter playerWriter(sPlayer, sizeof(sPlayer));
        progressWritten.writeRecord(playerWriter);
        GameDataPlayerStatus progressRead;
        progressRead.initializeData();
        SaveReader playerReader(sPlayer, playerWriter.getPosition());
        expect(!playerWriter.isOver() && progressRead.readRecord(playerReader) == ChunkRead::Ok && progressRead.mStoryProgress == 300,
               "player: a story progress past 255 reads back whole");

        // A whole file: none made past a room too small for it.
        sFilled = kept(new UserFile());
        SaveWorld::fill(sFilled, 1);
        static u8 sFile[1 << 16];
        const u32 fileSize = sFilled->makeGameDataBinary(sFile, sizeof(sFile));
        memset(sFile, 0xCD, sizeof(sFile));
        const u32 cut = fileSize / 2;
        bool untouched = sFilled->makeGameDataBinary(sFile, cut) == 0;
        for (u32 i = cut; i < sizeof(sFile); i++) {
            untouched = untouched && sFile[i] == 0xCD;
        }
        expect(fileSize != 0 && untouched, "a file: 0 for a room too small, nothing written past it");
    }

    std::vector< u8 > readFixture(const char* pPath = NEBULA_SAVE_V4_FIXTURE) {
        std::vector< u8 > bytes;
        FILE* const pFile = fopen(pPath, "rb");
        if (pFile == nullptr) {
            return bytes;
        }
        static u8 chunk[4096];
        size_t read;
        while ((read = fread(chunk, 1, sizeof(chunk), pFile)) != 0) {
            bytes.insert(bytes.end(), chunk, chunk + read);
        }
        fclose(pFile);
        return bytes;
    }

    // User `user`'s files of a Nebula.sav split into ppParts (SaveDataHandler::splitSave's order), loaded into sLoaded:
    // the game data of the character the set fills (user 1 Mario, 2 Luigi, the others Mario) and the config, read as
    // records or, when chunks, as the old layout. False when one does not load.
    bool loadUser(const u8* const ppParts[], const u32 pSizes[], int user, bool chunks) {
        const SaveFileId::Kind kind = user == 2 ? SaveFileId::Kind_Luigi : SaveFileId::Kind_Mario;
        const u32 base = static_cast< u32 >(user - 1) * SaveFileId::Kind_Num;
        const SaveFileId game = {kind, user};
        const SaveFileId config = {SaveFileId::Kind_Config, user};
        sLoaded->resetAllData();
        if (chunks) {
            sLoaded->loadFromChunkGameDataBinary(game, ppParts[base + kind], pSizes[base + kind]);
            sLoaded->loadFromChunkConfigDataBinary(config, ppParts[base + SaveFileId::Kind_Config], pSizes[base + SaveFileId::Kind_Config]);
        } else {
            sLoaded->loadFromGameDataBinary(game, ppParts[base + kind], pSizes[base + kind]);
            sLoaded->loadFromConfigDataBinary(config, ppParts[base + SaveFileId::Kind_Config], pSizes[base + SaveFileId::Kind_Config]);
        }
        return !sLoaded->mIsGameDataCorrupted && !sLoaded->mIsConfigDataCorrupted;
    }

    // A version 4 Nebula.sav's files (the rows splitSave reads, of any version).
    bool splitRows(const u8* pSave, u32 length, const u8* ppParts[], u32 pSizes[]) {
        static const char* const cKinds[] = {"mario", "luigi", "config"};
        if (length < 16 || readU32(pSave) != 0x5653424E) {
            return false;
        }
        const u32 count = readU32(pSave + 12);
        u32 place = 16 + count * 20;
        for (u32 i = 0; i < count; i++) {
            const u8* const pRow = pSave + 16 + i * 20;
            const u32 size = readU32(pRow + 16);
            if (place > length || size > length - place) {
                return false;
            }
            for (u32 kind = 0; kind < SaveFileId::Kind_Num; kind++) {
                for (u32 user = 1; user <= 6; user++) {
                    char name[16] = {};
                    snprintf(name, sizeof(name), "%s%u", cKinds[kind], user);
                    if (memcmp(pRow, name, sizeof(name)) == 0) {
                        ppParts[(user - 1) * SaveFileId::Kind_Num + kind] = pSave + place;
                        pSizes[(user - 1) * SaveFileId::Kind_Num + kind] = size;
                    }
                }
            }
            place += size;
        }
        return true;
    }

    void testConversion() {
        const std::vector< u8 > fixture = readFixture();
        const bool isVersion4 = fixture.size() > 16 && readU32(fixture.data()) == 0x5653424E && readU32(fixture.data() + 4) == 4;
        expect(isVersion4, "conversion: the test file is a version 4 Nebula.sav (" NEBULA_SAVE_V4_FIXTURE ")");
        if (!isVersion4) {
            return;
        }
        sLoaded = kept(new UserFile());
        char where[64];

        // The file holds the set as the base wrote it, in the console's chunk layout.
        const u8* parts[SaveDataHandler::cFileNum] = {};
        u32 sizes[SaveDataHandler::cFileNum] = {};
        expect(splitRows(fixture.data(), static_cast< u32 >(fixture.size()), parts, sizes), "conversion: the version 4 file's rows");
        for (int user = 1; user <= 6; user++) {
            snprintf(where, sizeof(where), "version 4, user %d", user);
            expect(loadUser(parts, sizes, user, true), "conversion: a version 4 user's files load as chunks");
            sFailures += SaveWorld::check(sLoaded, user, where, true);
        }

        // Converted once: every file made again as records.
        sBlank = kept(new UserFile());
        sHandler = kept(new SaveDataHandler(sBlank));
        (void)SaveWorld::takeLog();
        std::vector< u8 > copy = fixture;
        u8* pConverted = nullptr;
        u32 convertedLength = 0;
        expect(sHandler->convertSave(copy.data(), static_cast< u32 >(copy.size()), &pConverted, &convertedLength),
               "conversion: the version 4 save is read");
        expect(sHandler->wasConverted(), "conversion: it was converted");
        expect(strstr(SaveWorld::takeLog(), "save format 4: its files converted once to format 5") != nullptr,
               "conversion: the log says it was converted");
        if (pConverted == nullptr) {
            return;
        }
        expect(readU32(pConverted + 4) == 5, "conversion: the save is version 5");
        expect(SaveDataHandler::splitSave(pConverted, convertedLength, parts, sizes), "conversion: the version 5 save splits");
        for (int user = 1; user <= 6; user++) {
            snprintf(where, sizeof(where), "version 5, user %d", user);
            expect(loadUser(parts, sizes, user, false), "conversion: a converted user's files load as records");
            sFailures += SaveWorld::check(sLoaded, user, where);
            // The other character's file of a user the set fills is blank.
            const SaveFileId::Kind other = user == 2 ? SaveFileId::Kind_Mario : SaveFileId::Kind_Luigi;
            const u32 at = static_cast< u32 >(user - 1) * SaveFileId::Kind_Num + other;
            sLoaded->loadFromGameDataBinary({other, user}, parts[at], sizes[at]);
            expect(!sLoaded->mIsGameDataCorrupted && sLoaded->getPowerStarNum() == 0 && sLoaded->getStarPieceNum() == 0,
                   "conversion: the other character's file is blank");
        }

        // The next read: version 5, nothing converted, the same bytes.
        std::vector< u8 > again(pConverted, pConverted + convertedLength);
        u8* pAgain = nullptr;
        u32 againLength = 0;
        expect(sHandler->convertSave(again.data(), static_cast< u32 >(again.size()), &pAgain, &againLength),
               "conversion: the version 5 save is read");
        expect(!sHandler->wasConverted(), "conversion: a version 5 save is not converted again");
        expect(strstr(SaveWorld::takeLog(), "converted") == nullptr, "conversion: the log says nothing was converted");
        expect(pAgain != nullptr && againLength == convertedLength && memcmp(pAgain, pConverted, convertedLength) == 0,
               "conversion: a version 5 save reads as it was written");
        delete[] pAgain;
        delete[] pConverted;
    }

    // Every user of a version 5 save (pSave) holds the set: read as records, each value equal; the other character's
    // file of a filled user blank.
    void checkConverted(const u8* pSave, u32 length, const char* pName) {
        const u8* parts[SaveDataHandler::cFileNum] = {};
        u32 sizes[SaveDataHandler::cFileNum] = {};
        char where[96];
        snprintf(where, sizeof(where), "%s: the version 5 save splits", pName);
        expect(length > 8 && readU32(pSave + 4) == 5 && SaveDataHandler::splitSave(pSave, length, parts, sizes), where);
        for (int user = 1; user <= 6; user++) {
            snprintf(where, sizeof(where), "%s, user %d", pName, user);
            expect(loadUser(parts, sizes, user, false), "console: a converted user's files load as records");
            sFailures += SaveWorld::check(sLoaded, user, where, false, true);
            const SaveFileId::Kind other = user == 2 ? SaveFileId::Kind_Mario : SaveFileId::Kind_Luigi;
            const u32 at = static_cast< u32 >(user - 1) * SaveFileId::Kind_Num + other;
            sLoaded->loadFromGameDataBinary({other, user}, parts[at], sizes[at]);
            expect(!sLoaded->mIsGameDataCorrupted && sLoaded->getPowerStarNum() == 0 && sLoaded->getStarPieceNum() == 0,
                   "console: the other character's file is blank");
        }
    }

    // A console GameData.bin (pPath, of `format`) converted once by the importer: the settings' per-file import
    // (convertSave) and the start (setStartImport, acceptStartImport), every value equal; the file left as it was.
    void testConsole(const char* pPath, NebulaSaveFormat::Format format, const char* pName) {
        const std::vector< u8 > fixture = readFixture(pPath);
        NebulaSaveFormat::Header header;
        const bool isConsole = NebulaSaveFormat::validate(fixture.data(), fixture.size(), header) == NebulaSaveFormat::Error::None &&
                               header.format == format;
        char what[128];
        snprintf(what, sizeof(what), "console: the test file is a %s GameData.bin (%s)", pName, pPath);
        expect(isConsole, what);
        if (!isConsole) {
            return;
        }
        if (sLoaded == nullptr) {
            sLoaded = kept(new UserFile());
        }
        if (sHandler == nullptr) {
            sBlank = kept(new UserFile());
            sHandler = kept(new SaveDataHandler(sBlank));
        }

        // The per-file import: the module's conversion of a picked file.
        (void)SaveWorld::takeLog();
        std::vector< u8 > copy = fixture;
        u8* pConverted = nullptr;
        u32 convertedLength = 0;
        expect(sHandler->convertSave(copy.data(), static_cast< u32 >(copy.size()), &pConverted, &convertedLength) &&
                   sHandler->wasConverted(),
               "console: the import converts it");
        expect(strstr(SaveWorld::takeLog(), "a console save: its files converted once to format 5") != nullptr,
               "console: the log says it was converted");
        if (pConverted != nullptr) {
            snprintf(what, sizeof(what), "%s, imported", pName);
            checkConverted(pConverted, convertedLength, what);
        }

        // The start: the host's bytes, converted by the first load into memory, and taken once.
        if (sStart == nullptr) {
            sStart = kept(new SaveDataHandler(sBlank));
        }
        SaveDataHandler* const pStart = sStart;
        SaveDataHandler::setStartImport(fixture.data(), static_cast< u32 >(fixture.size()));
        expect(pStart->acceptStartImport() && pStart->wasConverted(), "console: the start's load converts it");
        u8* pStarted = nullptr;
        u32 startedLength = 0;
        expect(pStart->makeSave(&pStarted, &startedLength), "console: the converted save is made");
        if (pStarted != nullptr) {
            snprintf(what, sizeof(what), "%s, at the start", pName);
            checkConverted(pStarted, startedLength, what);
            expect(pConverted != nullptr && startedLength == convertedLength && memcmp(pStarted, pConverted, convertedLength) == 0,
                   "console: the start and the import make the same save");
        }
        expect(!pStart->acceptStartImport(), "console: the start's file is converted once");
        const std::vector< u8 > after = readFixture(pPath);
        expect(after == fixture, "console: the console file is left as it was");
        delete[] pStarted;
        delete[] pConverted;
    }

    // The game's load reads Nebula.sav and its two copies, no other name: a fourth read is refused before any request.
    void testLoadNames() {
        const int started = SaveWorld::startedRequests();
        expect(!sHandler->requestLoadSaveData(3) && SaveWorld::startedRequests() == started,
               "load: no read past Nebula.sav's copies (no GameData.bin)");
        expect(!sHandler->acceptStartImport(), "load: no console save is converted unless the importer gave one");
    }

    // The game's save requests never wait (G8.2, P-235). SV7: one asked while the host has another goes to the host at
    // once on a request of its own (SaveDataHandler::cWriteSlots), so the exit's wait for the host's saves counts it;
    // the host takes them in order, so the latest lands last. Only with every request with the host is one held, and
    // started when one ends. A write the host keeps past cStuckNs (a drive that stopped answering) is answered failed
    // (P-272: the game's save-failed message); the next request goes to the host behind it. A read is waited for however
    // long it takes; past the same bound the load is told it is stuck (SV8).
    void testRequestQueue() {
        SaveDataHandler* const pHandler = sHandler;
        while (SaveWorld::pendingRequests() != 0) {
            SaveWorld::endRequest(SaveRequest::Result_Done);
        }
        (void)pHandler->isDone();
        const int first = SaveWorld::startedRequests();
        pHandler->requestSaveSaveData();
        expect(SaveWorld::startedRequests() == first + 1 && SaveWorld::lastStartedWrite() && !pHandler->isDone(),
               "queue: a save starts at once and is with the host");
        pHandler->requestSaveSaveData();
        expect(SaveWorld::startedRequests() == first + 2 && SaveWorld::pendingRequests() == 2 && !pHandler->isDone(),
               "SV7: a save asked meanwhile goes to the host at once (the exit's wait counts it), and the step goes on");
        pHandler->requestSaveSaveData();
        expect(SaveWorld::startedRequests() == first + 3 && SaveWorld::pendingRequests() == 3, "SV7: a third, too");
        pHandler->requestSaveSaveData();
        expect(SaveWorld::startedRequests() == first + 3 && !pHandler->isDone(),
               "SV7: with every request with the host, the next is held");
        SaveWorld::endRequest(SaveRequest::Result_Done);
        expect(!pHandler->isDone() && SaveWorld::startedRequests() == first + 4 && SaveWorld::pendingRequests() == 3,
               "SV7: the first save's end starts the held one");
        SaveWorld::endRequest(SaveRequest::Result_Done);
        SaveWorld::endRequest(SaveRequest::Result_Done);
        expect(!pHandler->isDone(), "SV7: the latest is still with the host");
        SaveWorld::endRequest(SaveRequest::Result_Done);
        expect(pHandler->isDone() && pHandler->getLastResult() == SaveRequest::Result_Done, "queue: the latest save is done");

        (void)SaveWorld::takeLog();
        pHandler->requestSaveSaveData();
        SaveWorld::advanceClockNs(SaveDataHandler::cStuckNs - 1);
        expect(!pHandler->isDone(), "stuck: a write within the bound is waited for");
        SaveWorld::advanceClockNs(1);
        expect(pHandler->isDone() && pHandler->getLastResult() == SaveRequest::Result_Failed,
               "stuck: past the bound the save is answered failed");
        expect(strstr(SaveWorld::takeLog(), "the game is told the save failed") != nullptr, "stuck: the log says so");
        const int started = SaveWorld::startedRequests();
        pHandler->requestSaveSaveData();
        expect(SaveWorld::startedRequests() == started + 1 && !pHandler->isDone(),
               "stuck: the next save goes to the host behind the write");
        SaveWorld::endRequest(SaveRequest::Result_Done);
        expect(!pHandler->isDone(), "stuck: the stuck write's end leaves the next with the host");
        SaveWorld::endRequest(SaveRequest::Result_Done);
        expect(pHandler->isDone() && pHandler->getLastResult() == SaveRequest::Result_Done, "stuck: the next save is written");

        expect(pHandler->requestLoadSaveData(0) && !SaveWorld::lastStartedWrite() && !pHandler->isDone(), "read: started");
        SaveWorld::advanceClockNs(SaveDataHandler::cStuckNs - 1);
        expect(!pHandler->isDone() && !pHandler->isLoadStuck(), "SV8: a read within the bound is waited for");
        (void)SaveWorld::takeLog();
        SaveWorld::advanceClockNs(1);
        expect(!pHandler->isDone() && pHandler->isLoadStuck(), "SV8: past the bound the read is still waited for, and stuck");
        expect(strstr(SaveWorld::takeLog(), "the player is asked whether to wait on") != nullptr, "SV8: the log says so");
        pHandler->keepWaiting();
        expect(!pHandler->isDone() && !pHandler->isLoadStuck(), "SV8: the player waits on");
        SaveWorld::advanceClockNs(SaveDataHandler::cStuckNs * 6);
        expect(!pHandler->isDone() && pHandler->isLoadStuck(), "read: a minute on, still waited for (and stuck again)");
        SaveWorld::endRequest(SaveRequest::Result_NoFile);
        expect(pHandler->isDone() && pHandler->getLastResult() == SaveRequest::Result_NoFile, "read: its own result");
    }

    // SV1: a write the drive refused is tried once more by itself before the game is told; a second refusal is told.
    void testWriteRetry() {
        SaveDataHandler* const pHandler = sHandler;
        const int first = SaveWorld::startedRequests();
        (void)SaveWorld::takeLog();
        pHandler->requestSaveSaveData();
        SaveWorld::endRequest(SaveRequest::Result_Failed);
        expect(!pHandler->isDone() && SaveWorld::startedRequests() == first + 2 && SaveWorld::lastStartedWrite(),
               "SV1: a refused write is started again");
        expect(strstr(SaveWorld::takeLog(), "tried once more") != nullptr, "SV1: the log says so");
        SaveWorld::endRequest(SaveRequest::Result_Done);
        expect(pHandler->isDone() && pHandler->getLastResult() == SaveRequest::Result_Done, "SV1: the second try is the answer");

        pHandler->requestSaveSaveData();
        SaveWorld::endRequest(SaveRequest::Result_Failed);
        expect(!pHandler->isDone(), "SV1: refused again: tried once more");
        SaveWorld::endRequest(SaveRequest::Result_Failed);
        expect(pHandler->isDone() && pHandler->getLastResult() == SaveRequest::Result_Failed &&
                   SaveWorld::startedRequests() == first + 4,
               "SV1: a second refusal is told, and not tried a third time");
    }

    // RC5: a write that ended done counts as committed, with the Power Stars its asker said it holds; a refused or stuck
    // one does not.
    void testCommitted() {
        SaveDataHandler* const pHandler = sHandler;
        const u32 before = SaveDataHandler::getCommittedSaveNum();
        pHandler->setPowerStarsOfSave(42);
        pHandler->requestSaveSaveData();
        expect(SaveDataHandler::getCommittedSaveNum() == before, "RC5: not committed while with the host");
        SaveWorld::endRequest(SaveRequest::Result_Done);
        expect(pHandler->isDone() && pHandler->isDone(), "RC5: done");
        expect(SaveDataHandler::getCommittedSaveNum() == before + 1 && SaveDataHandler::getCommittedPowerStarNum() == 42,
               "RC5: a done write is committed once, with its stars");
        pHandler->setPowerStarsOfSave(43);
        pHandler->requestSaveSaveData();
        SaveWorld::endRequest(SaveRequest::Result_Failed);
        (void)pHandler->isDone();
        SaveWorld::endRequest(SaveRequest::Result_Failed);
        expect(pHandler->isDone() && SaveDataHandler::getCommittedSaveNum() == before + 1 &&
                   SaveDataHandler::getCommittedPowerStarNum() == 42,
               "RC5: a refused write is not committed");
        pHandler->requestSaveSaveData();
        SaveWorld::advanceClockNs(SaveDataHandler::cStuckNs);
        expect(pHandler->isDone() && SaveDataHandler::getCommittedPowerStarNum() == 42, "RC5: a stuck write is not committed");
        SaveWorld::endRequest(SaveRequest::Result_Done);
        expect(pHandler->isDone() && SaveDataHandler::getCommittedSaveNum() == before + 1,
               "RC5: nor once it ends after its asker was told it failed");
        pHandler->setPowerStarsOfSave(-1);
    }

    // The read of copy `index` ends with `bytes` (read again with room when they are longer than the handler's room).
    bool readCopy(SaveDataHandler* pHandler, int index, const std::vector< u8 >& bytes) {
        SaveWorld::setReadBytes(bytes.data(), static_cast< u32 >(bytes.size()));
        if (!pHandler->requestLoadSaveData(index)) {
            return false;
        }
        for (int i = 0; i < 4 && !pHandler->isDone(); i++) {
            if (SaveWorld::pendingRequests() != 0) {
                SaveWorld::endRequest(SaveRequest::Result_Done);
            }
        }
        return pHandler->isDone() && pHandler->getLastResult() == SaveRequest::Result_Done;
    }

    // SV3: each file of a version 5 save carries its own CRC (the "slotcrc" row). A save whose whole CRC fails keeps
    // the files whose own CRC holds: over the older copy that loads next, or alone when no copy loads.
    void testSalvage() {
        const std::vector< u8 > fixture = readFixture();
        std::vector< u8 > copy = fixture;
        u8* pConverted = nullptr;
        u32 convertedLength = 0;
        if (!sHandler->convertSave(copy.data(), static_cast< u32 >(copy.size()), &pConverted, &convertedLength) ||
            pConverted == nullptr) {
            expect(false, "SV3: a filled version 5 save to damage");
            return;
        }
        const std::vector< u8 > save(pConverted, pConverted + convertedLength);
        delete[] pConverted;
        const u8* parts[SaveDataHandler::cFileNum] = {};
        u32 sizes[SaveDataHandler::cFileNum] = {};
        expect(SaveDataHandler::splitSave(save.data(), static_cast< u32 >(save.size()), parts, sizes), "SV3: the save splits");
        const u32 marioOne = SaveFileId::Kind_Mario;  // user 1's Mario file
        const u32 configOne = SaveFileId::Kind_Config;
        expect(sizes[marioOne] > 8 && sizes[configOne] > 0, "SV3: user 1's files hold the set");
        bool rowThere = false;
        for (u32 i = 0; i < readU32(save.data() + 12); i++) {
            rowThere = rowThere || memcmp(save.data() + 16 + i * 20, "slotcrc", 8) == 0;
        }
        expect(rowThere && readU32(save.data() + 12) == SaveDataHandler::cFileNum + 1 && readU32(save.data() + 4) == 5,
               "SV3: the save holds the slotcrc row beside its 18 files, still version 5");

        // User 1's Mario file damaged in the middle: the whole CRC fails.
        std::vector< u8 > damaged = save;
        damaged[static_cast< size_t >(parts[marioOne] - save.data()) + sizes[marioOne] / 2] ^= 0x5A;

        // An older copy: the blank save of a new handler.
        SaveDataHandler* const pBlank = kept(new SaveDataHandler(sBlank));
        u8* pOlder = nullptr;
        u32 olderLength = 0;
        expect(pBlank->makeSave(&pOlder, &olderLength), "SV3: a blank older copy");
        const std::vector< u8 > older(pOlder, pOlder + olderLength);
        delete[] pOlder;

        SaveDataHandler* const pHandler = kept(new SaveDataHandler(sBlank));
        (void)SaveWorld::takeLog();
        expect(readCopy(pHandler, 0, damaged) && !pHandler->acceptLoaded(), "SV3: the damaged save does not load whole");
        expect(strstr(SaveWorld::takeLog(), "17 of its files' own checks hold") != nullptr,
               "SV3: 17 of its 18 files are salvaged (the log says so)");
        expect(readCopy(pHandler, 1, older) && pHandler->acceptLoaded(), "SV3: the older copy loads");
        expect(pHandler->getRestoredNum() == 17, "SV3: the salvaged files are kept over the older copy's");
        u32 size = 0;
        const u8* pConfig = pHandler->getFile({SaveFileId::Kind_Config, 1}, &size);
        expect(size == sizes[configOne] && pConfig != nullptr && memcmp(pConfig, parts[configOne], size) == 0,
               "SV3: user 1's config is the damaged save's, which held its check");
        const u8* pMario = pHandler->getFile({SaveFileId::Kind_Mario, 1}, &size);
        u32 blankSize = 0;
        const u8* pBlankMario = pBlank->getFile({SaveFileId::Kind_Mario, 1}, &blankSize);
        expect(size == blankSize && (size == 0 || memcmp(pMario, pBlankMario, size) == 0),
               "SV3: user 1's Mario file, whose check failed, is the older copy's");

        // No copy loads: the salvaged files alone.
        SaveDataHandler* const pAlone = kept(new SaveDataHandler(sBlank));
        std::vector< u8 > notSave(64, 0xEE);
        expect(readCopy(pAlone, 0, damaged) && !pAlone->acceptLoaded(), "SV3: alone: the damaged save does not load");
        expect(readCopy(pAlone, 1, notSave) && !pAlone->acceptLoaded(), "SV3: alone: nor does the first copy");
        expect(pAlone->acceptSalvage() && pAlone->getRestoredNum() == 17, "SV3: alone: the 17 salvaged files are the save");
        pConfig = pAlone->getFile({SaveFileId::Kind_Config, 1}, &size);
        expect(size == sizes[configOne] && pConfig != nullptr && memcmp(pConfig, parts[configOne], size) == 0,
               "SV3: alone: user 1's config is kept");

        // Planted: the slotcrc row itself damaged too: nothing is salvaged by it.
        std::vector< u8 > noChecks = damaged;
        noChecks[16 + readU32(save.data() + 12) * 20 + 18 * 4 + 2] ^= 0x33;  // the checks' last bytes: the CRC of the CRCs
        SaveDataHandler* const pNone = kept(new SaveDataHandler(sBlank));
        (void)SaveWorld::takeLog();
        expect(readCopy(pNone, 0, noChecks) && !pNone->acceptLoaded() && !pNone->acceptSalvage(),
               "SV3: a damaged slotcrc row salvages nothing");
        expect(strstr(SaveWorld::takeLog(), "has no file checks to salvage by") != nullptr, "SV3: the log says so");
        // A new load from the save forgets what an earlier load salvaged.
        expect(readCopy(pAlone, 0, older) && pAlone->acceptLoaded() && pAlone->getRestoredNum() == 0,
               "SV3: a load whose save reads whole keeps nothing salvaged before");
    }

    // N-10: a save cut off at its end: the files that are whole in it are kept (their checks lie before them).
    void testCutOff() {
        u8* pSave = nullptr;
        u32 length = 0;
        expect(sHandler->makeSave(&pSave, &length), "N-10: a save to cut");
        std::vector< u8 > cut(pSave, pSave + length);
        delete[] pSave;
        const u8* parts[SaveDataHandler::cFileNum] = {};
        u32 sizes[SaveDataHandler::cFileNum] = {};
        expect(SaveDataHandler::splitSave(cut.data(), length, parts, sizes), "N-10: it splits");
        const u32 last = SaveDataHandler::cFileNum - 1;
        cut.resize(static_cast< size_t >(parts[last] - cut.data()) + sizes[last] - 1);
        SaveDataHandler* const pHandler = kept(new SaveDataHandler(sBlank));
        (void)SaveWorld::takeLog();
        expect(readCopy(pHandler, 0, cut) && !pHandler->acceptLoaded(), "N-10: a save cut off does not load whole");
        expect(strstr(SaveWorld::takeLog(), "17 of its files' own checks hold") != nullptr, "N-10: its 17 whole files are kept");
        cut.resize(16 + 20 * 5);
        SaveDataHandler* const pNone = kept(new SaveDataHandler(sBlank));
        expect(readCopy(pNone, 0, cut) && !pNone->acceptLoaded() && !pNone->acceptSalvage(), "N-10: cut off in its table, none");
    }

    // N-11: a write refused late is tried again with the whole time of its own.
    void testRetryTime() {
        SaveDataHandler* const pHandler = sHandler;
        pHandler->requestSaveSaveData();
        SaveWorld::advanceClockNs(SaveDataHandler::cStuckNs - 1);
        SaveWorld::endRequest(SaveRequest::Result_Failed);
        expect(!pHandler->isDone(), "N-11: the second try is started");
        SaveWorld::advanceClockNs(SaveDataHandler::cStuckNs - 1);
        expect(!pHandler->isDone(), "N-11: and is waited for as long as the first");
        SaveWorld::endRequest(SaveRequest::Result_Done);
        expect(pHandler->isDone() && pHandler->getLastResult() == SaveRequest::Result_Done, "N-11: it is the answer");
    }

    // ---- N-09: what a file holds of content that is not there now ----

    std::vector< u8 > fileOf(const UserFile* pUserFile, bool config = false) {
        std::vector< u8 > bytes(1 << 20);
        bytes.resize(config ? pUserFile->makeConfigDataBinary(bytes.data(), static_cast< u32 >(bytes.size())) :
                              pUserFile->makeGameDataBinary(bytes.data(), static_cast< u32 >(bytes.size())));
        return bytes;
    }

    void put32(std::vector< u8 >* pOut, u32 value) {
        pOut->insert(pOut->end(), reinterpret_cast< const u8* >(&value), reinterpret_cast< const u8* >(&value) + 4);
    }
    void putName(std::vector< u8 >* pOut, const char* pName) {
        put32(pOut, static_cast< u32 >(strlen(pName)));
        pOut->insert(pOut->end(), pName, pName + strlen(pName) + 1);
    }

    // The file with one more entry at the end of its record pRecord.
    std::vector< u8 > withEntry(const std::vector< u8 >& file, const char* pRecord, const std::vector< u8 >& entry) {
        u32 sizeAt = 0;
        u32 at = 0;
        u32 size = 0;
        if (!BinaryDataChunkHolder::findRecord(file.data(), static_cast< u32 >(file.size()), pRecord, &sizeAt, &at, &size)) {
            expect(false, pRecord);
            return file;
        }
        std::vector< u8 > out = file;
        const u32 count = readU32(&out[at]) + 1;
        const u32 grown = size + static_cast< u32 >(entry.size());
        memcpy(&out[at], &count, 4);
        memcpy(&out[sizeAt], &grown, 4);
        out.insert(out.begin() + at + size, entry.begin(), entry.end());
        return out;
    }

    bool contains(const std::vector< u8 >& file, const char* pText) {
        const size_t length = strlen(pText);
        for (size_t i = 0; i + length <= file.size(); i++) {
            if (memcmp(&file[i], pText, length) == 0) {
                return true;
            }
        }
        return false;
    }

    void testKept() {
        const SaveFileId mario = {SaveFileId::Kind_Mario, 1};
        UserFile* const pFull = kept(new UserFile());
        SaveWorld::fill(pFull, 1);
        const std::vector< u8 > full = fileOf(pFull);
        // A loaded file starts with the lives a session starts with: set to the saved ones, so the files compare.
        const auto again = [pFull](UserFile* pUserFile) {
            pUserFile->mGameDataHolder->mPlayerStatus->mPlayerLeft = pFull->mGameDataHolder->mPlayerStatus->mPlayerLeft;
            return fileOf(pUserFile);
        };

        // The mod away: the file loads, is saved twice, and with the mod back holds every value it had.
        SaveWorld::setModAway(true);
        UserFile* const pAway = kept(new UserFile());
        pAway->loadFromGameDataBinary(mario, full.data(), static_cast< u32 >(full.size()));
        expect(!pAway->mIsGameDataCorrupted, "N-09: a file with a removed mod's galaxy loads");
        const s32 starsAway = pAway->getPowerStarNum();
        const std::vector< u8 > away = again(pAway);
        UserFile* const pAgain = kept(new UserFile());
        pAgain->loadFromGameDataBinary(mario, away.data(), static_cast< u32 >(away.size()));
        const std::vector< u8 > twice = again(pAgain);
        expect(twice == away, "N-09: saved again, the same bytes");
        pAway->resetAllData();
        const std::vector< u8 > erased = fileOf(pAway);
        SaveWorld::setModAway(false);
        sLoaded->resetAllData();
        const SaveFileId config = {SaveFileId::Kind_Config, 1};
        const std::vector< u8 > fullConfig = fileOf(pFull, true);
        sLoaded->loadFromConfigDataBinary(config, fullConfig.data(), static_cast< u32 >(fullConfig.size()));
        sLoaded->loadFromGameDataBinary(mario, twice.data(), static_cast< u32 >(twice.size()));
        sFailures += SaveWorld::check(sLoaded, 1, "N-09: the mod back");
        expect(starsAway < sLoaded->getPowerStarNum(), "N-09: a removed galaxy's stars do not count while it is away");
        expect(again(sLoaded) == full, "N-09: the mod back, the file is the one before");
        expect(!contains(erased, SaveWorld::cGarden), "N-09: an erased file keeps nothing of it");

        // An entry of something unknown in every record, and a whole unknown record: each comes back as it was, one of each.
        std::vector< u8 > entry;
        putName(&entry, "GoneGalaxy");
        put32(&entry, 2);
        for (u32 i = 0; i < 2; i++) {
            entry.push_back(3);
            put32(&entry, 40 + i);
        }
        std::vector< u8 > known = withEntry(full, "galaxies", entry);
        entry.clear();
        putName(&entry, "GoneGalaxy");
        put32(&entry, 1);  // one scenario: number 2, one path
        put32(&entry, 2);
        put32(&entry, 1);
        put32(&entry, 0);
        put32(&entry, 7);
        const f32 drawn = 0.5f;
        u32 drawnBits;
        memcpy(&drawnBits, &drawn, 4);
        put32(&entry, drawnBits);
        known = withEntry(known, "spinDriverPaths", entry);
        entry.clear();
        putName(&entry, "GoneGalaxy");
        entry.push_back(1);
        known = withEntry(known, "eventFlags", entry);
        entry.clear();
        putName(&entry, "LaterValue");
        put32(&entry, 12345);
        known = withEntry(known, "eventValues", entry);
        entry.clear();
        put32(&entry, 77);
        known = withEntry(known, "starPieceAlms", entry);
        entry.clear();
        putName(&entry, "GoneGalaxy");
        putName(&entry, "gone.mod");
        known = withEntry(known, "modGalaxies", entry);
        putName(&known, "laterRecord");
        put32(&known, 9);
        put32(&known, 3);
        known.insert(known.end(), {1, 2, 3});
        const u32 records = readU32(&known[4]) + 1;
        memcpy(&known[4], &records, 4);
        sLoaded->loadFromGameDataBinary(mario, known.data(), static_cast< u32 >(known.size()));
        expect(!sLoaded->mIsGameDataCorrupted && again(sLoaded) == known, "N-09: an unknown entry of every record is written back as it was");
        for (const char* pRecord : {"galaxies", "spinDriverPaths", "eventFlags", "eventValues", "modGalaxies"}) {
            std::vector< u8 > broken = known;
            u32 sizeAt = 0;
            u32 at = 0;
            u32 size = 0;
            (void)BinaryDataChunkHolder::findRecord(broken.data(), static_cast< u32 >(broken.size()), pRecord, &sizeAt, &at, &size);
            const u32 more = readU32(&broken[at]) + 1;
            memcpy(&broken[at], &more, 4);
            sLoaded->loadFromGameDataBinary(mario, broken.data(), static_cast< u32 >(broken.size()));
            expect(sLoaded->mIsGameDataCorrupted, "N-09: a record that counts an entry it does not have is damaged");
        }

        // The config's unknown record.
        std::vector< u8 > config2 = fullConfig;
        putName(&config2, "laterConfig");
        put32(&config2, 1);
        put32(&config2, 1);
        config2.push_back(9);
        const u32 configRecords = readU32(&config2[4]) + 1;
        memcpy(&config2[4], &configRecords, 4);
        sLoaded->loadFromConfigDataBinary(config, config2.data(), static_cast< u32 >(config2.size()));
        expect(fileOf(sLoaded, true) == config2, "N-09: a config's unknown record is written back");
        sLoaded->resetAllData();
        expect(!contains(fileOf(sLoaded), "Gone") && !contains(fileOf(sLoaded), "laterRecord") && !contains(fileOf(sLoaded, true), "laterConfig"),
               "N-09: a reset file keeps nothing unknown");

        // The REMOVED MODS line: the mod by its id, with the bytes of its galaxy; FORGET takes them out of the stored file, all else stays.
        struct Rows {
            u32 mNum;
            u32 mBytes;
        } rows = {0, 0};
        ModGalaxyChunk::forEachOwned(
            known.data(), static_cast< u32 >(known.size()),
            [](void* pUser, const char* pId, u32 length, u32 bytes) {
                Rows& rRows = *static_cast< Rows* >(pUser);
                rRows.mNum += strcmp(pId, "gone.mod") == 0 && length == 8 ? 1 : 100;
                rRows.mBytes += bytes;
            },
            &rows);
        expect(rows.mNum == 1 && rows.mBytes == 4 + sizeof("GoneGalaxy") + 4 + 2 * 5, "N-09: the mod's galaxy counts as the mod's data");
        SaveDataHandler* const pHandler = kept(new SaveDataHandler(sBlank));
        const std::vector< u8 > blank = fileOf(sBlank);
        const u8* const parts[] = {known.data(), blank.data(), fullConfig.data()};
        const u32 partSizes[] = {static_cast< u32 >(known.size()), static_cast< u32 >(blank.size()), static_cast< u32 >(fullConfig.size())};
        pHandler->replaceUserFile(1, parts, partSizes);
        expect(!pHandler->forgetLumaMod("other.mod"), "N-09: another mod's FORGET changes nothing");
        u32 size = 0;
        const u8* pData = pHandler->getFile(mario, &size);
        expect(std::vector< u8 >(pData, pData + size) == known, "N-09: and writes nothing");
        expect(pHandler->forgetLumaMod("gone.mod"), "N-09: the mod's FORGET finds its galaxy");
        pData = pHandler->getFile(mario, &size);
        const std::vector< u8 > forgotten(pData, pData + size);
        expect(!contains(forgotten, "GoneGalaxy") && !contains(forgotten, "gone.mod"), "N-09: nothing of it is left");
        expect(contains(forgotten, "LaterValue") && contains(forgotten, "laterRecord"), "N-09: what is not the mod's stays");
        expect(!pHandler->forgetLumaMod("gone.mod"), "N-09: a second FORGET has nothing to do");

        // A galaxy a mod adds is written with its mod's id.
        ModGalaxies::add(SaveWorld::cGarden, "garden.mod");
        expect(contains(fileOf(pFull), "garden.mod"), "N-09: a mod's galaxy is written with its mod");
    }
}  // namespace

int main() {
    testGalaxyRoom();
    testConversion();
    testConsole(NEBULA_CONSOLE_WII_FIXTURE, NebulaSaveFormat::Format::Wii2, "Wii");
    testConsole(NEBULA_CONSOLE_SWITCH_FIXTURE, NebulaSaveFormat::Format::Switch2, "Switch");
    testLoadNames();
    testRequestQueue();
    testWriteRetry();
    testCommitted();
    testSalvage();
    testCutOff();
    testRetryTime();
    testKept();

    if (sFailures == 0) {
        printf("save records: all passed\n");
    }
    return sFailures == 0 ? 0 : 1;
}
