// P-232's faults in the save, and the records that replace the console's chunks (G8.1a, G8.1b): the event values read
// whole, a damaged record or chunk failing the file's load while an entry of content this game does not have is not
// damage, a file never made past its room, two archive names with one lower-case hash kept apart, and two event flags
// with one 15-bit save hash saved and loaded each by its name.
#include "Game/System/BinaryDataChunkHolder.hpp"
#include "Game/System/GameEventFlag.hpp"
#include "Game/System/GameEventFlagStorage.hpp"
#include "Game/System/GameEventFlagTable.hpp"
#include "Game/System/GameEventValueChecker.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/ResourceHolderManager.hpp"
#include "Game/Screen/ReplaceTagProcessor.hpp"
#include "Game/System/NebulaDataTables.hpp"
#include "Game/Util/HashUtil.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include "Game/Util/Table.hpp"
#include "Game/Util/TextRunBuffer.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// The code under test takes memory from the arenas: the C library's here.
// The root: a place for the singletons' arena scope (SingletonHolder::init) to name, holding nothing.
namespace {
    alignas(16) unsigned char sRootPlace[64];
}  // namespace

NebulaArena* NebulaArena::sRoot = reinterpret_cast< NebulaArena* >(sRootPlace);

NebulaArena* NebulaArena::makeCurrent() {
    return this;
}

NebulaArena* NebulaArena::kept() {
    return root();
}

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

    // A record named mName of version mVersion: mWritten bytes written, mReadBytes read back, the read giving mRead.
    // The same in the console's chunk layout under signature 'TEST'.
    class TestChunk : public BinaryDataChunkBase {
    public:
        TestChunk(const char* pName, u32 version, ChunkRead read, u32 written, u32 readBytes)
            : mName(pName), mVersion(version), mRead(read), mWritten(written), mReadBytes(readBytes), mValue(0) {
        }

        virtual const char* getRecordName() const override {
            return mName;
        }
        virtual u32 getRecordVersion() const override {
            return mVersion;
        }
        virtual void writeRecord(SaveWriter& rWriter) const override {
            for (u32 i = 0; i < mWritten; i++) {
                rWriter.writeU8(static_cast< u8 >(mValue + i));
            }
        }
        virtual ChunkRead readRecord(SaveReader& rReader) override {
            mValue = rReader.readU8();
            for (u32 i = 1; i < mReadBytes; i++) {
                (void)rReader.readU8();
            }
            return mRead;
        }
        virtual void initializeData() override {
            mValue = 0;
        }
        virtual u32 makeHeaderHashCode() const override {
            return 0x54455354;
        }
        virtual u32 getSignature() const override {
            return 0x54455354;
        }
        virtual ChunkRead deserialize(const u8*, u32) override {
            return mRead;
        }

        const char* mName;
        u32 mVersion;
        ChunkRead mRead;
        u32 mWritten;
        u32 mReadBytes;
        u8 mValue;
    };

    u8 sFile[4096];

    u16 valueHash(const char* pName) {
        return static_cast< u16 >(MR::getHashCode(pName));
    }

    // A record of event values: each name and its value.
    s32 makeValueRecord(u8* pData, s32 room, const char* const* ppNames, const u32* pValues, u32 count) {
        SaveWriter writer(pData, room);
        writer.writeU32(count);
        for (u32 i = 0; i < count; i++) {
            writer.writeName(ppNames[i]);
            writer.writeU32(pValues[i]);
        }
        return writer.getPosition();
    }

    void testValues() {
        // The record: every value by name, read back as written.
        GameEventValueChecker written;
        for (s32 i = 0; i < written.mNumValues; i++) {
            written.mValues[i] = static_cast< u16 >(0x1000 + 37 * i);
        }
        static u8 data[2048];
        SaveWriter writer(data, sizeof(data));
        written.writeRecord(writer);
        GameEventValueChecker read;
        SaveReader reader(data, writer.getPosition());
        expect(!writer.isOver() && read.readRecord(reader) == ChunkRead::Ok && reader.getAvailable() == 0,
               "values: the record reads whole and Ok");
        bool same = true;
        for (s32 i = 0; i < read.mNumValues; i++) {
            same = same && read.mValues[i] == written.mValues[i];
        }
        expect(same, "values: every value as written");

        // A name this game does not have is skipped and said; a value past what the game keeps is damage.
        const char* const names[] = {"MissNum", "NebulaTestNoSuchValue"};
        const u32 values[] = {9, 3};
        GameEventValueChecker withUnknown;
        SaveReader unknown(data, makeValueRecord(data, sizeof(data), names, values, 2));
        expect(withUnknown.readRecord(unknown) == ChunkRead::Unknown && withUnknown.getValue("MissNum") == 9,
               "values: an unknown name is Unknown, the known value read");
        const u32 tooLarge[] = {0x10000};
        GameEventValueChecker withLarge;
        SaveReader large(data, makeValueRecord(data, sizeof(data), names, tooLarge, 1));
        expect(withLarge.readRecord(large) == ChunkRead::Damaged, "values: a value past 16 bits is damage");

        // The console's chunk, read to convert: entries of four bytes (the name's hash, the value).
        const u16 chunk[] = {valueHash("MissNum"), 321, valueHash("Comet1Status"), 0x1234};
        GameEventValueChecker fromChunk;
        expect(fromChunk.deserialize(reinterpret_cast< const u8* >(chunk), sizeof(chunk)) == ChunkRead::Ok &&
                   fromChunk.getValue("MissNum") == 321 && fromChunk.getValue("Comet1Status") == 0x1234,
               "values: the old chunk reads size / 4 entries");
        expect(fromChunk.deserialize(reinterpret_cast< const u8* >(chunk), sizeof(chunk) - 2) == ChunkRead::Damaged,
               "values: an old chunk's half entry is damage");
        expect(fromChunk.findIndexFromHashCode(0xFFFF) < 0, "values: the test's unknown hash is no name's");
        const u16 withUnknownHash[] = {valueHash("MissNum"), 5, 0xFFFF, 9};
        expect(fromChunk.deserialize(reinterpret_cast< const u8* >(withUnknownHash), sizeof(withUnknownHash)) == ChunkRead::Unknown &&
                   fromChunk.getValue("MissNum") == 5,
               "values: an old chunk's unknown hash is Unknown, the known value read");

        // P-378: the console keys the eleven values with Japanese names by the hash of their Shift-JIS bytes (written
        // here as bytes); a console chunk of all eleven reads each into its value, and this game's old UTF-8 hash still
        // reads too.
        struct JapaneseValue {
            const char* pName;
            const char* pShiftJis;
        };
        const JapaneseValue japanese[] = {
            {"ペンギンレース[オーシャンリング]/hi", "\x83y\x83\x93\x83M\x83\x93\x83\x8C\x81[\x83X[\x83I\x81[\x83V\x83\x83\x83\x93\x83\x8A\x83\x93\x83O]/hi"},
            {"ペンギンレース[オーシャンリング]/lo", "\x83y\x83\x93\x83M\x83\x93\x83\x8C\x81[\x83X[\x83I\x81[\x83V\x83\x83\x83\x93\x83\x8A\x83\x93\x83O]/lo"},
            {"テレサレース[ファントム]/hi", "\x83" "e\x83\x8C\x83T\x83\x8C\x81[\x83X[\x83t\x83@\x83\x93\x83g\x83\x80]/hi"},
            {"テレサレース[ファントム]/lo", "\x83" "e\x83\x8C\x83T\x83\x8C\x81[\x83X[\x83t\x83@\x83\x93\x83g\x83\x80]/lo"},
            {"テレサレース[デスプロムナード]/hi", "\x83" "e\x83\x8C\x83T\x83\x8C\x81[\x83X[\x83" "f\x83X\x83v\x83\x8D\x83\x80\x83i\x81[\x83h]/hi"},
            {"テレサレース[デスプロムナード]/lo", "\x83" "e\x83\x8C\x83T\x83\x8C\x81[\x83X[\x83" "f\x83X\x83v\x83\x8D\x83\x80\x83i\x81[\x83h]/lo"},
            {"サーフィン[トライアル]/hi", "\x83T\x81[\x83t\x83" "B\x83\x93[\x83g\x83\x89\x83" "C\x83" "A\x83\x8B]/hi"},
            {"サーフィン[トライアル]/lo", "\x83T\x81[\x83t\x83" "B\x83\x93[\x83g\x83\x89\x83" "C\x83" "A\x83\x8B]/lo"},
            {"サーフィン[チャレンジ]/hi", "\x83T\x81[\x83t\x83" "B\x83\x93[\x83`\x83\x83\x83\x8C\x83\x93\x83W]/hi"},
            {"サーフィン[チャレンジ]/lo", "\x83T\x81[\x83t\x83" "B\x83\x93[\x83`\x83\x83\x83\x8C\x83\x93\x83W]/lo"},
            {"絵本既読章", "\x8AG\x96{\x8A\xF9\x93\xC7\x8F\xCD"},
        };
        u16 consoleChunk[2 * 11] = {};
        for (u32 i = 0; i < 11; i++) {
            consoleChunk[2 * i] = valueHash(japanese[i].pShiftJis);
            consoleChunk[2 * i + 1] = static_cast< u16 >(100 + i);
        }
        GameEventValueChecker fromConsole;
        expect(fromConsole.deserialize(reinterpret_cast< const u8* >(consoleChunk), sizeof(consoleChunk)) == ChunkRead::Ok,
               "values: a console chunk of the eleven Japanese names has no unknown entry");
        for (u32 i = 0; i < 11; i++) {
            expect(fromConsole.getValue(japanese[i].pName) == 100 + i, "values: a Japanese name's console entry reads");
        }
        const u16 utf8Chunk[] = {valueHash(japanese[10].pName), 7};
        GameEventValueChecker fromOwn;
        expect(fromOwn.deserialize(reinterpret_cast< const u8* >(utf8Chunk), sizeof(utf8Chunk)) == ChunkRead::Ok &&
                   fromOwn.getValue(japanese[10].pName) == 7,
               "values: a Japanese name's UTF-8 hash (this game's old chunk) still reads");
    }

    // A file of the console's chunk layout with one chunk: its header (the count in byte 1), then the chunk's signature,
    // header hash and size (header included), then its data.
    u32 makeChunkFile(u8* pFile, u32 signature, u32 hash, const void* pData, u32 size) {
        const u8 header[4] = {2, 1, 0, 0};
        memcpy(pFile, header, 4);
        const u32 chunkSize = BinaryDataChunk::cDataOffset + size;
        memcpy(pFile + 4 + BinaryDataChunk::cSignature, &signature, 4);
        memcpy(pFile + 4 + BinaryDataChunk::cHash, &hash, 4);
        memcpy(pFile + 4 + BinaryDataChunk::cSize, &chunkSize, 4);
        memcpy(pFile + 4 + BinaryDataChunk::cDataOffset, pData, size);
        return 4 + chunkSize;
    }

    void testHolder() {
        // A good file: every record read, the load succeeds.
        GameEventValueChecker values;
        values.mValues[0] = 42;
        BinaryDataChunkHolder good;
        good.addChunk(&values);
        const u32 goodSize = good.makeFileBinary(sFile, sizeof(sFile));
        GameEventValueChecker loaded;
        BinaryDataChunkHolder loader;
        loader.addChunk(&loaded);
        expect(goodSize != 0 && loader.loadFromFileBinary(sFile, goodSize), "holder: a good file loads");
        expect(loaded.mValues[0] == 42, "holder: the value record's value");

        // Bytes past the records, or a file cut short, fail the load.
        expect(!loader.loadFromFileBinary(sFile, goodSize - 1), "holder: a file cut short fails the load");
        sFile[goodSize] = 0;
        expect(!loader.loadFromFileBinary(sFile, goodSize + 1), "holder: bytes past the records fail the load");

        // Never made past its room: 0, and nothing written past the room.
        static u8 sRoom[4096];
        memset(sRoom, 0xCD, sizeof(sRoom));
        bool kept = good.makeFileBinary(sRoom, goodSize - 1) == 0;
        for (u32 i = goodSize - 1; i < sizeof(sRoom); i++) {
            kept = kept && sRoom[i] == 0xCD;
        }
        expect(kept, "holder: a room too small makes no file and nothing past it");

        // Each read result: Ok and Unknown load, Damaged does not; a record not read whole is damage.
        const ChunkRead results[] = {ChunkRead::Ok, ChunkRead::Unknown, ChunkRead::Damaged};
        for (ChunkRead result : results) {
            TestChunk chunk("test", 1, result, 4, 4);
            BinaryDataChunkHolder holder;
            holder.addChunk(&chunk);
            const u32 size = holder.makeFileBinary(sFile, sizeof(sFile));
            expect(holder.loadFromFileBinary(sFile, size) == (result != ChunkRead::Damaged), "holder: a record's result decides the load");
        }
        TestChunk shortRead("test", 1, ChunkRead::Ok, 8, 4);
        BinaryDataChunkHolder shortHolder;
        shortHolder.addChunk(&shortRead);
        const u32 shortSize = shortHolder.makeFileBinary(sFile, sizeof(sFile));
        expect(!shortHolder.loadFromFileBinary(sFile, shortSize), "holder: a record not read whole is damage");

        // A record this game does not have is skipped; one of another version fails the load.
        TestChunk alpha("alpha", 1, ChunkRead::Ok, 4, 4);
        TestChunk beta("beta", 1, ChunkRead::Ok, 4, 4);
        alpha.mValue = 7;
        beta.mValue = 9;
        BinaryDataChunkHolder both;
        both.addChunk(&alpha);
        both.addChunk(&beta);
        const u32 bothSize = both.makeFileBinary(sFile, sizeof(sFile));
        TestChunk betaOnly("beta", 1, ChunkRead::Ok, 4, 4);
        BinaryDataChunkHolder betaHolder;
        betaHolder.addChunk(&betaOnly);
        expect(betaHolder.loadFromFileBinary(sFile, bothSize) && betaOnly.mValue == 9, "holder: an unknown record is skipped");
        TestChunk betaTwo("beta", 2, ChunkRead::Ok, 4, 4);
        BinaryDataChunkHolder twoHolder;
        twoHolder.addChunk(&betaTwo);
        expect(!twoHolder.loadFromFileBinary(sFile, bothSize), "holder: a record of another version fails the load");

        // The console's chunk layout, read to convert: a good value chunk loads; one not of whole entries fails.
        GameEventValueChecker fromChunk;
        BinaryDataChunkHolder chunkHolder;
        chunkHolder.addChunk(&fromChunk);
        const u16 entry[] = {valueHash("MissNum"), 77};
        u32 size = makeChunkFile(sFile, fromChunk.getSignature(), fromChunk.makeHeaderHashCode(), entry, sizeof(entry));
        expect(chunkHolder.loadFromChunkBinary(sFile, size) && fromChunk.getValue("MissNum") == 77, "holder: an old chunk file loads");
        size = makeChunkFile(sFile, fromChunk.getSignature(), fromChunk.makeHeaderHashCode(), entry, 6);
        expect(!chunkHolder.loadFromChunkBinary(sFile, size), "holder: a damaged old chunk fails the load");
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
        // What an entry holds is only compared with null here.
        ResourceHolder* const pModels = reinterpret_cast< ResourceHolder* >(entries);
        LayoutHolder* const pLayouts = reinterpret_cast< LayoutHolder* >(entries);
        entries[0].mResourceHolder = pModels;
        entries[1].mResourceHolder = pModels;

        expect(ResourceHolderManager::findIn(entries, entries + 2, pFirst, false) == &entries[0], "archives: the first by its name");
        expect(ResourceHolderManager::findIn(entries, entries + 2, pSecond, false) == &entries[1], "archives: the second by its name, not the first");
        expect(ResourceHolderManager::findIn(entries, entries + 1, pSecond, false) == nullptr, "archives: a name with a held hash is not that archive");
        expect(ResourceHolderManager::findIn(entries, entries + 2, "AZ.ARC", false) == &entries[0], "archives: case-free");
        expect(ResourceHolderManager::findIn(entries, entries + 2, "Cz.arc", false) == nullptr, "archives: an unheld name");
        // One name held as a model's archive and as a layout's: each is found as what it is, and one held alone is no other.
        expect(ResourceHolderManager::findIn(entries, entries + 2, pFirst, true) == nullptr, "archives: a model's archive is no layout");
        char third[] = "Az.arc";
        entries[1].mName = third;
        entries[1].mHash = entries[0].mHash;
        entries[1].mResourceHolder = nullptr;
        entries[1].mLayoutHolder = pLayouts;
        expect(ResourceHolderManager::findIn(entries, entries + 2, pFirst, true) == &entries[1], "archives: the layout of the name");
        expect(ResourceHolderManager::findIn(entries, entries + 2, pFirst, false) == &entries[0], "archives: the model of the name");
        expect(ResourceHolderManager::findIn(entries + 1, entries + 2, pFirst, false) == nullptr, "archives: a layout is no model");
    }

    // A name no game flag has ("NebulaTestGalaxy<n>") whose save hash is `hash`; it stays as long as the program, as an
    // added flag holds it.
    const char* nameWithSaveHash(u16 hash) {
        static char sName[32];
        for (u32 n = 0;; n++) {
            snprintf(sName, sizeof(sName), "NebulaTestGalaxy%u", n);
            if (GameEventFlagTable::getSaveHash(sName) == hash) {
                return sName;
            }
        }
    }

    // The flag storages live as long as the program (their bits are never given back). Volatile: an optimiser would
    // otherwise make these pointers main's own, and the leak checker would find the storages held by nothing.
    GameEventFlagStorage* volatile sWritten;
    GameEventFlagStorage* volatile sRead;

    void testFlagsByName() {
        // The table's saved flags each have their own save hash: an old file's flags convert to the flags they were.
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

        // A galaxy whose 15-bit save hash a saved flag of the table holds: added, and saved apart from that flag.
        const char* const pName = nameWithSaveHash(GameEventFlagTable::getSaveHash(pSaved->mName));
        expect(GameEventFlagTable::addGalaxy(pName), "flags: a galaxy with a table flag's save hash is added");
        // As the game: the flags added first, then the table's name index made (GameEventFlagChecker's).
        SingletonHolder< GameEventFlagTableInstance >::init();
        // The table moved to its merged rows with the add: the saved flag found again in them, by its name.
        pSaved = GameEventFlagTable::findFlag(pSaved->mName);
        const GameEventFlag* const pAdded = GameEventFlagTable::findFlag(pName);
        expect(pAdded != nullptr && pAdded != pSaved && (pAdded->mSaveFlag & 0x1) == 0, "flags: the galaxy's flag is saved");
        if (pAdded == nullptr) {
            return;
        }

        // Each on alone, saved and loaded: the other stays off (G8.1's proof 3, its flag half).
        sWritten = new GameEventFlagStorage();
        sRead = new GameEventFlagStorage();
        for (int first = 0; first < 2; first++) {
            sWritten->initializeData();
            sWritten->set(pSaved, first == 1);
            sWritten->set(pAdded, first == 0);
            static u8 data[16384];
            SaveWriter writer(data, sizeof(data));
            sWritten->writeRecord(writer);
            sRead->initializeData();
            SaveReader reader(data, writer.getPosition());
            expect(!writer.isOver() && sRead->readRecord(reader) == ChunkRead::Ok && reader.getAvailable() == 0,
                   "flags: the record reads whole and Ok");
            expect(sRead->isOn(pSaved) == (first == 1) && sRead->isOn(pAdded) == (first == 0),
                   "flags: two flags with one save hash are saved and loaded apart");
        }

        // A name this game has no flag of is skipped and said.
        u8 unknown[64];
        SaveWriter writer(unknown, sizeof(unknown));
        writer.writeU32(1);
        writer.writeName("NebulaTestNoSuchFlag");
        writer.writeU8(1);
        SaveReader reader(unknown, writer.getPosition());
        expect(sRead->readRecord(reader) == ChunkRead::Unknown, "flags: an unknown name is Unknown");
    }
}  // namespace

int main() {
    testValues();
    testHolder();
    testArchiveNames();
    testFlagsByName();

    if (sFailures == 0) {
        printf("save faults: all passed\n");
    }
    return sFailures == 0 ? 0 : 1;
}
