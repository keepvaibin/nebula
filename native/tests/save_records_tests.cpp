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
        sWritten = new GameDataAllGalaxyStorage();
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
        sRead = new GameDataAllGalaxyStorage();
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
        sFilled = new UserFile();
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
        sLoaded = new UserFile();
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
        sBlank = new UserFile();
        sHandler = new SaveDataHandler(sBlank);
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
            sLoaded = new UserFile();
        }
        if (sHandler == nullptr) {
            sBlank = new UserFile();
            sHandler = new SaveDataHandler(sBlank);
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
            sStart = new SaveDataHandler(sBlank);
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

    // The game's save requests never wait (G8.2, P-235): one asked while the host has another is queued and started when
    // that one ends. A write the host keeps past cStuckNs (a drive that stopped answering) is answered failed (P-272: the
    // game's save-failed message), and the next request waits behind it; a read is waited for however long it takes.
    void testRequestQueue() {
        SaveDataHandler* const pHandler = sHandler;
        const int first = SaveWorld::startedRequests();
        pHandler->requestSaveSaveData();
        expect(SaveWorld::startedRequests() == first + 1 && SaveWorld::lastStartedWrite() && !pHandler->isDone(),
               "queue: a save starts at once and is with the host");
        pHandler->requestSaveSaveData();
        expect(SaveWorld::startedRequests() == first + 1 && !pHandler->isDone(),
               "queue: a save asked meanwhile is queued, not started, and the step goes on");
        SaveWorld::endRequest(SaveRequest::Result_Done);
        expect(!pHandler->isDone() && SaveWorld::startedRequests() == first + 2,
               "queue: the first save's end starts the queued one");
        SaveWorld::endRequest(SaveRequest::Result_Done);
        expect(pHandler->isDone() && pHandler->getLastResult() == SaveRequest::Result_Done, "queue: the queued save is done");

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
        expect(SaveWorld::startedRequests() == started && !pHandler->isDone(), "stuck: the next save waits behind the write");
        SaveWorld::endRequest(SaveRequest::Result_Done);
        expect(!pHandler->isDone() && SaveWorld::startedRequests() == started + 1, "stuck: the write's end starts the next");
        SaveWorld::endRequest(SaveRequest::Result_Done);
        expect(pHandler->isDone() && pHandler->getLastResult() == SaveRequest::Result_Done, "stuck: the next save is written");

        expect(pHandler->requestLoadSaveData(0) && !SaveWorld::lastStartedWrite() && !pHandler->isDone(), "read: started");
        SaveWorld::advanceClockNs(SaveDataHandler::cStuckNs * 6);
        expect(!pHandler->isDone(), "read: a minute on, still waited for");
        SaveWorld::endRequest(SaveRequest::Result_NoFile);
        expect(pHandler->isDone() && pHandler->getLastResult() == SaveRequest::Result_NoFile, "read: its own result");
    }
}  // namespace

int main() {
    testGalaxyRoom();
    testConversion();
    testConsole(NEBULA_CONSOLE_WII_FIXTURE, NebulaSaveFormat::Format::Wii2, "Wii");
    testConsole(NEBULA_CONSOLE_SWITCH_FIXTURE, NebulaSaveFormat::Format::Switch2, "Switch");
    testLoadNames();
    testRequestQueue();

    if (sFailures == 0) {
        printf("save records: all passed\n");
    }
    return sFailures == 0 ? 0 : 1;
}
