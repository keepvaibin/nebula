// SPDX-License-Identifier: GPL-3.0-only
// The save as named records (G8.1b): the galaxy record never written past its room (G8.1's proof 4), and a version 4
// Nebula.sav written at the step's base (data/save-v4) converted once to version 5 with every value equal, a version 5
// one read as it is (the card's proof 3; the host keeps the version 4 file: runtime save_files_tests).
#include "save_world.hpp"

#include "Game/System/GameDataGalaxyStorage.hpp"
#include "Game/System/GameDataHolder.hpp"
#include "Game/System/SaveBytes.hpp"
#include "Game/System/SaveDataHandler.hpp"
#include "Game/System/SaveFileId.hpp"
#include "Game/Util/HashUtil.hpp"
#include "Game/System/UserFile.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

#ifndef NEBULA_SAVE_V4_FIXTURE
#error "NEBULA_SAVE_V4_FIXTURE names the version 4 Nebula.sav (native/tests/CMakeLists.txt)"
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
    // must not count them.
    GameDataAllGalaxyStorage* sWritten;
    GameDataAllGalaxyStorage* sRead;
    UserFile* sBlank;
    UserFile* sFilled;
    UserFile* sLoaded;
    SaveDataHandler* sHandler;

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

    std::vector< u8 > readFixture() {
        std::vector< u8 > bytes;
        FILE* const pFile = fopen(NEBULA_SAVE_V4_FIXTURE, "rb");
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
}  // namespace

int main() {
    testGalaxyRoom();
    testConversion();

    if (sFailures == 0) {
        printf("save records: all passed\n");
    }
    return sFailures == 0 ? 0 : 1;
}
