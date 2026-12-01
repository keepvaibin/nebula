// SPDX-License-Identifier: GPL-3.0-only
// How Wii.GameData.sav and Switch.GameData.sav beside this file were made (each a console's GameData.bin, named so the
// repository holds no .bin): by the game's save code at the base of G8.1b
// (5b4b79bec, which still wrote each user file in the console's chunk layout), filled with the save tests' set of values
// (save_world.cpp) as a console holds them (no mods' values), and put in GameData.bin's container: a header (the
// checksum of the rest, version 2, the entry count, the size), a 16-byte entry per file (its 12-byte name, its offset),
// the files, the whole padded to 32 bytes. The Wii's
// is big-endian: at that base the writers were given, for this alone, typed writes and stores that swap while
// gOldSaveOrder is on, the mirror of the reader's typed reads (SaveBytes.hpp's SaveWriter, SaveBinary.hpp's
// storeSaveU16/U32); the Switch release's is little-endian. Not built since: the chunk writer is gone. At 5b4b79bec it was
// built on the PC (clang) as a native test of these sources with save_world.cpp (SAVE_WORLD_FILL_ONLY defined) and the
// game sources native_save_records_tests lists, and its output (each file in hex, 64 bytes a line, between
// "NEBULA_CONSOLE_<WII|SWITCH> <length>" and "END") written to the two files.
#include "../../save_world.hpp"

#include "Game/System/OldSave.hpp"
#include "Game/System/SaveFileId.hpp"
#include "Game/System/UserFile.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

namespace {
    void put32(std::vector< u8 >& rBytes, u32 at, u32 value, bool big) {
        for (u32 i = 0; i < 4; i++) {
            rBytes[at + i] = static_cast< u8 >(big ? value >> (24 - 8 * i) : value >> (8 * i));
        }
    }

    u32 checksum(const u8* pData, u32 bytes, bool big) {
        u32 sum = 0;
        u32 inverse = 0;
        for (u32 i = 0; i + 1 < bytes; i += 2) {
            const u16 word = big ? static_cast< u16 >(pData[i] << 8 | pData[i + 1]) : static_cast< u16 >(pData[i + 1] << 8 | pData[i]);
            sum += word;
            inverse += static_cast< u16 >(~word);
        }
        return (sum & 0xFFFF) << 16 | (inverse & 0xFFFF);
    }

    struct Entry {
        char mName[12];
        std::vector< u8 > mData;
    };

    void print(const char* pTag, const std::vector< u8 >& rBytes) {
        printf("%s %u\n", pTag, static_cast< u32 >(rBytes.size()));
        for (size_t i = 0; i < rBytes.size(); i++) {
            printf("%02x%s", rBytes[i], (i % 64 == 63 || i + 1 == rBytes.size()) ? "\n" : "");
        }
        printf("END\n");
    }
}  // namespace

int main() {
    static const char* const cKinds[] = {"mario", "luigi", "config"};
    static u8 sRoom[1 << 20];

    for (int console = 0; console < 2; console++) {
        const bool big = console == 0;
        // The files made in the console's order from the start: a holder keeps the attribute header it first writes.
        gOldSaveOrder = big;
        UserFile* const pBlank = new UserFile();
        UserFile* pFilled[SaveWorld::cFilledUsers + 1] = {};
        for (int user = 1; user <= SaveWorld::cFilledUsers; user++) {
            pFilled[user] = new UserFile();
            SaveWorld::fill(pFilled[user], user, true);
        }
        std::vector< Entry > entries;
        for (int user = 1; user <= 6; user++) {
            for (u32 kind = 0; kind < SaveFileId::Kind_Num; kind++) {
                const UserFile* pFile = pBlank;
                if (user <= SaveWorld::cFilledUsers &&
                    (kind == SaveFileId::Kind_Config || kind == static_cast< u32 >(pFilled[user]->getGameDataFile().mKind))) {
                    pFile = pFilled[user];
                }
                const u32 size = kind == SaveFileId::Kind_Config ? pFile->makeConfigDataBinary(sRoom, sizeof(sRoom))
                                                                 : pFile->makeGameDataBinary(sRoom, sizeof(sRoom));
                Entry entry = {};
                snprintf(entry.mName, sizeof(entry.mName), "%s%d", cKinds[kind], user);
                entry.mData.assign(sRoom, sRoom + size);
                entries.push_back(entry);
            }
        }
        // The console's system file, which the conversion leaves out: a user file of no chunks.
        Entry sysconf = {};
        snprintf(sysconf.mName, sizeof(sysconf.mName), "sysconf");
        sysconf.mData = {1, 0, 0, 0};
        entries.push_back(sysconf);
        gOldSaveOrder = false;

        const u32 count = static_cast< u32 >(entries.size());
        u32 size = 16 + 16 * count;
        for (const Entry& rEntry : entries) {
            size += static_cast< u32 >(rEntry.mData.size());
        }
        std::vector< u8 > file((size + 31) & ~31u, 0);
        put32(file, 4, 2, big);
        put32(file, 8, count, big);
        put32(file, 12, size, big);
        u32 at = 16 + 16 * count;
        for (u32 i = 0; i < count; i++) {
            memcpy(&file[16 + 16 * i], entries[i].mName, sizeof(entries[i].mName));
            put32(file, 16 + 16 * i + 12, at, big);
            memcpy(&file[at], entries[i].mData.data(), entries[i].mData.size());
            at += static_cast< u32 >(entries[i].mData.size());
        }
        put32(file, 0, checksum(&file[4], size - 4, big), big);
        print(big ? "NEBULA_CONSOLE_WII" : "NEBULA_CONSOLE_SWITCH", file);
    }
    return 0;
}
