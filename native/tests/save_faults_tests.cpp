// P-232's faults in the save as written today (G8.1a): the event value chunk read as size / 4 entries, a damaged chunk
// failing the file's load while an entry of content this game does not have is not damage, two archive names with one
// lower-case hash kept apart, and a galaxy flag added at run time refused when its 15-bit save hash is taken.
#include "Game/System/BinaryDataChunkHolder.hpp"
#include "Game/System/GameEventFlagTable.hpp"
#include "Game/System/GameEventValueChecker.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/ResourceHolderManager.hpp"
#include "Game/Screen/ReplaceTagProcessor.hpp"
#include "Game/System/NebulaDataTables.hpp"
#include "Game/Util/HashUtil.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/Table.hpp"
#include "Game/Util/TextRunBuffer.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// The code under test takes memory from the arenas: the C library's here.
NebulaArena* NebulaArena::sRoot;

NebulaArena* NebulaArena::findFromRoot(void*) {
    return nullptr;
}

// The global new[], so the delete[] the code under test uses matches it (the address sanitizer checks the pair).
void* operator new[](size_t size, NebulaArena*, int) {
    return ::operator new[](size);
}

void* NebulaArena::alloc(u32 size, int, NebulaArena*) {
    return ::operator new[](size);
}

// StringUtil.cpp is linked; the game functions it calls that no test here reaches.
namespace ReplaceTagProcessor {
    void ReplaceNumbers(TextRunBuffer*, const TextRuns&, const s32*, u32) {
        NEBULA_PANIC("the test reached the message system (ReplaceNumbers), which it leaves out");
    }
}  // namespace ReplaceTagProcessor

namespace MR {
    TextRuns getGameMessageDirect(const char*) {
        return TextRuns::none();
    }

    u32 getRaceBestTime(int) {
        return 0;
    }

    u32 getRaceCurrentTime() {
        return 0;
    }
}  // namespace MR

// GameEventFlagTable.cpp's open conditions read the galaxy table, which no test here reaches.
Table::Table() {
}

Table::~Table() {
}

bool Table::attach(const void*) {
    NEBULA_PANIC("the test reached the galaxy table, which it leaves out");
}

s32 Table::searchItemInfo(const char*) const {
    NEBULA_PANIC("the test reached the galaxy table, which it leaves out");
}

const void* NebulaDataTables::getGalaxyInfoTable() {
    return nullptr;
}

// The module's log: the last line kept, for what a refusal says.
static char sLastLog[512];

extern "C" void nebula_log(const char* format, ...) {
    va_list args;
    va_start(args, format);
    vsnprintf(sLastLog, sizeof(sLastLog), format, args);
    va_end(args);
}

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    // A chunk that writes `mSize` bytes under the value chunk's signature and header hash: a value chunk of any size.
    class SizedValueChunk : public BinaryDataChunkBase {
    public:
        explicit SizedValueChunk(u32 size) : mSize(size) {
        }

        virtual u32 makeHeaderHashCode() const override {
            return GameEventValueChecker().makeHeaderHashCode();
        }
        virtual u32 getSignature() const override {
            return GameEventValueChecker().getSignature();
        }
        virtual s32 serialize(u8* pData, u32 size) const override {
            const u32 written = mSize < size ? mSize : size;
            memset(pData, 0xA5, written);
            return static_cast< s32 >(written);
        }
        virtual ChunkRead deserialize(const u8*, u32) override {
            return ChunkRead::Ok;
        }
        virtual void initializeData() override {
        }

        u32 mSize;
    };

    // A chunk whose read gives `mRead`.
    class ReadChunk : public BinaryDataChunkBase {
    public:
        explicit ReadChunk(ChunkRead read) : mRead(read) {
        }

        virtual u32 makeHeaderHashCode() const override {
            return 0x54455354;
        }
        virtual u32 getSignature() const override {
            return 0x54455354;
        }
        virtual s32 serialize(u8* pData, u32 size) const override {
            return size >= 4 ? 4 : 0;
        }
        virtual ChunkRead deserialize(const u8*, u32) override {
            return mRead;
        }
        virtual void initializeData() override {
        }

        ChunkRead mRead;
    };

    u8 sFile[4096];

    void testValueChunk() {
        GameEventValueChecker written;
        for (s32 i = 0; i < written.mNumValues; i++) {
            written.mValues[i] = static_cast< u16 >(0x1000 + 37 * i);
        }
        u8 data[512];
        const s32 size = written.serialize(data, sizeof(data));
        expect(size == written.mNumValues * static_cast< s32 >(GameEventValueChecker::cEntrySize), "value chunk: four bytes an entry");

        // Every entry read once, each value as written, and the chunk is not marked failed.
        GameEventValueChecker read;
        expect(read.deserialize(data, static_cast< u32 >(size)) == ChunkRead::Ok, "value chunk: a good chunk reads Ok");
        bool same = true;
        for (s32 i = 0; i < read.mNumValues; i++) {
            same = same && read.mValues[i] == written.mValues[i];
        }
        expect(same, "value chunk: every value as written");

        // A size that is not whole entries is damage.
        expect(read.deserialize(data, static_cast< u32 >(size - 2)) == ChunkRead::Damaged, "value chunk: a half entry is damage");

        // An entry of a name this game does not have is skipped and said, not damage; the others are read.
        u8 more[520];
        memcpy(more, data, static_cast< size_t >(size));
        const u16 unknownHash = 0xFFFF;  // no name of the table has it (checked)
        expect(read.findIndexFromHashCode(unknownHash) < 0, "value chunk: the test's unknown hash is no name's");
        const u16 unknownValue = 9;
        memcpy(more + size, &unknownHash, 2);
        memcpy(more + size + 2, &unknownValue, 2);
        GameEventValueChecker withUnknown;
        expect(withUnknown.deserialize(more, static_cast< u32 >(size + 4)) == ChunkRead::Unknown, "value chunk: an unknown name is Unknown");
        expect(withUnknown.mValues[0] == written.mValues[0], "value chunk: known values read beside an unknown one");
    }

    void testHolder() {
        // A good file: every chunk read, the load succeeds.
        GameEventValueChecker values;
        values.mValues[0] = 42;
        BinaryDataChunkHolder good;
        good.addChunk(&values);
        const u32 goodSize = good.makeFileBinary(sFile, sizeof(sFile));
        GameEventValueChecker loaded;
        BinaryDataChunkHolder loader;
        loader.addChunk(&loaded);
        expect(loader.loadFromFileBinary(sFile, goodSize), "holder: a good file loads");
        expect(loaded.mValues[0] == 42, "holder: the value chunk's value");

        // A value chunk that is not whole entries (six bytes) fails the load.
        SizedValueChunk sixBytes(6);
        BinaryDataChunkHolder bad;
        bad.addChunk(&sixBytes);
        const u32 badSize = bad.makeFileBinary(sFile, sizeof(sFile));
        expect(!loader.loadFromFileBinary(sFile, badSize), "holder: a damaged value chunk fails the load");

        // Each read result: Ok and Unknown load, Damaged does not.
        const ChunkRead results[] = {ChunkRead::Ok, ChunkRead::Unknown, ChunkRead::Damaged};
        for (ChunkRead result : results) {
            ReadChunk chunk(result);
            BinaryDataChunkHolder holder;
            holder.addChunk(&chunk);
            const u32 size = holder.makeFileBinary(sFile, sizeof(sFile));
            expect(holder.loadFromFileBinary(sFile, size) == (result != ChunkRead::Damaged), "holder: a chunk's result decides the load");
        }
    }

    void testArchiveNames() {
        // Two names with one lower-case hash (31 * 'a' + 'z' == 31 * 'b' + '['), and a third.
        const char* const pFirst = "Az.arc";
        const char* const pSecond = "B[.arc";
        expect(MR::getHashCodeLower(pFirst) == MR::getHashCodeLower(pSecond), "archives: the test's two names share a hash");
        char first[] = "Az.arc";
        char second[] = "B[.arc";
        ResourceHolderManagerName2Resource entries[2];
        entries[0].mName = first;
        entries[0].mHash = MR::getHashCodeLower(first);
        entries[1].mName = second;
        entries[1].mHash = MR::getHashCodeLower(second);

        expect(ResourceHolderManager::findIn(entries, entries + 2, pFirst) == &entries[0], "archives: the first by its name");
        expect(ResourceHolderManager::findIn(entries, entries + 2, pSecond) == &entries[1], "archives: the second by its name, not the first");
        expect(ResourceHolderManager::findIn(entries, entries + 1, pSecond) == nullptr, "archives: a name with a held hash is not that archive");
        expect(ResourceHolderManager::findIn(entries, entries + 2, "AZ.ARC") == &entries[0], "archives: case-free");
        expect(ResourceHolderManager::findIn(entries, entries + 2, "Cz.arc") == nullptr, "archives: an unheld name");
    }

    // A name no game flag has ("NebulaTestGalaxy<n>", each call past the last one's n) whose save hash is `hash`; it stays
    // as long as the program, as an added flag holds it.
    const char* nameWithSaveHash(u16 hash) {
        static char sNames[4][32];
        static s32 sUsed;
        static u32 sNext;
        char* const pName = sNames[sUsed++];
        for (;; sNext++) {
            snprintf(pName, sizeof(sNames[0]), "NebulaTestGalaxy%u", sNext);
            if (GameEventFlagTable::getSaveHash(pName) == hash) {
                sNext++;
                return pName;
            }
        }
    }

    void testFlagSaveHashes() {
        // The table's saved flags each have their own save hash.
        const s32 size = GameEventFlagTable::getTableSize();
        const GameEventFlag* pSaved = nullptr;
        bool unique = true;
        for (s32 i = 0; i < size; i++) {
            const GameEventFlag* pFlag = GameEventFlagTable::getFlag(i);
            if ((pFlag->mSaveFlag & 0x1) != 0) {
                continue;
            }
            if (pSaved == nullptr) {
                pSaved = pFlag;
            }
            for (s32 j = i + 1; j < size; j++) {
                const GameEventFlag* pOther = GameEventFlagTable::getFlag(j);
                if ((pOther->mSaveFlag & 0x1) == 0 &&
                    GameEventFlagTable::getSaveHash(pFlag->mName) == GameEventFlagTable::getSaveHash(pOther->mName)) {
                    printf("  %s and %s share a save hash\n", pFlag->mName, pOther->mName);
                    unique = false;
                }
            }
        }
        expect(pSaved != nullptr, "flags: the table has saved flags");
        expect(unique, "flags: no two saved flags of the table share a save hash");
        if (pSaved == nullptr) {
            return;
        }

        // A galaxy whose save hash a saved flag of the table holds is refused, and the log names that flag.
        const char* const pTaken = nameWithSaveHash(GameEventFlagTable::getSaveHash(pSaved->mName));
        sLastLog[0] = '\0';
        expect(!GameEventFlagTable::addGalaxy(pTaken), "flags: a galaxy with a table flag's save hash is refused");
        expect(strstr(sLastLog, pSaved->mName) != nullptr, "flags: the refusal names the flag holding the hash");
        expect(GameEventFlagTable::getTableSize() == size, "flags: the refused galaxy is no row");

        // A galaxy with a free save hash is added; another with its save hash is refused.
        u16 freeHash = 0;
        for (u32 h = 1; h < 0x8000; h++) {
            bool taken = false;
            for (s32 i = 0; i < size && !taken; i++) {
                const GameEventFlag* pFlag = GameEventFlagTable::getFlag(i);
                taken = (pFlag->mSaveFlag & 0x1) == 0 && GameEventFlagTable::getSaveHash(pFlag->mName) == h;
            }
            if (!taken) {
                freeHash = static_cast< u16 >(h);
                break;
            }
        }
        const char* const pAdded = nameWithSaveHash(freeHash);
        expect(GameEventFlagTable::addGalaxy(pAdded), "flags: a galaxy with a free save hash is added");
        const char* const pSecond = nameWithSaveHash(freeHash);
        expect(!GameEventFlagTable::addGalaxy(pSecond), "flags: a galaxy with an added galaxy's save hash is refused");
        expect(strstr(sLastLog, pAdded) != nullptr, "flags: the refusal names the added galaxy");
    }
}  // namespace

int main() {
    testValueChunk();
    testHolder();
    testArchiveNames();
    testFlagSaveHashes();

    if (sFailures == 0) {
        printf("save faults: all passed\n");
    }
    return sFailures == 0 ? 0 : 1;
}
