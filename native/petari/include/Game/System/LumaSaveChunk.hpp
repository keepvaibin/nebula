#pragma once

// Mods' values in a user file's game data (docs/modding/reference/services/save.md): one record, "luma", registered
// last in GameDataHolder's holder, so a value is written when the game saves, copied with the file and cleared when the
// file is erased or started new. A version 4 Nebula.sav held the same data as a chunk, signature 'LUMA'.
//
// The record's data, the data form version 1, in the save's order: u16 version, u16 mods, then per mod u8 id length,
// the id, u32 bytes of its entries, then the entries: u8 key length, the key, u32 value length, the value.
// Mods in the order their first value was set, keys in the order first set. In memory the chunk keeps exactly the
// mods' part of that form (from the first mod's id length on), so a save copies it as it is.

#include "Game/System/BinaryDataChunkHolder.hpp"

class GameDataHolder;

class LumaSaveChunk : public BinaryDataChunkBase {
public:
    // Limits (item 4): a value, one mod's entries in one file, all mods' values in one file (the documented 1 MiB,
    // cFileMost; the data is cChunkMost, 12 bytes less as when a chunk header was counted in, so a mod meets the limit
    // where it did).
    static const u32 cValueMost = 65536;
    static const u32 cModMost = 262144;
    static const u32 cFileMost = 1048576;
    static const u32 cChunkMost = cFileMost - 12;
    static const u32 cKeyMost = 64;  // a key's name; a key kept for a mod is "<mod id>/<name>", at most 129 bytes
    static const u32 cIdMost = 64;

    // What set and the kept-data calls answer.
    enum Result {
        Result_Ok,
        Result_NotFound,
        Result_Limit,      // a value or the mod's entries past their limit: nothing changed
        Result_ChunkFull,  // all mods' entries in the file past the chunk's limit: nothing changed
        Result_Memory,
    };

    // A file's chunk (its holder names the file in messages), or with a null holder one mod's values across files
    // (services/save.md item 7: save.global's store, its own limits, never a chunk of a holder).
    explicit LumaSaveChunk(const GameDataHolder* pHolder, u32 modMost = cModMost, u32 chunkMost = cChunkMost);
    virtual ~LumaSaveChunk();

    virtual const char* getRecordName() const;
    // The data form (serialize); when it does not fit the writer's room, one Error Save.ChunkTooBig and an empty
    // record (the file saved without mods' data, never corrupted).
    virtual void writeRecord(SaveWriter& rWriter) const;
    // As deserialize.
    virtual ChunkRead readRecord(SaveReader& rReader);
    virtual u32 makeHeaderHashCode() const;
    virtual u32 getSignature() const;
    // The data form, never past `size`: when the data does not fit, 0 and one Error Save.ChunkTooBig.
    s32 serialize(u8* pData, u32 size) const;
    // Data that does not parse whole is dropped and one Error Save.ChunkBroken said; Ok either way, so the file's game
    // data loads as it is (item 3).
    virtual ChunkRead deserialize(const u8* pData, u32 size);
    virtual void initializeData();

    // The data form serialize writes (u16 version, u16 mods, the mods' blocks) read whole, saying nothing:
    // Result_Ok, Result_NotFound when it does not parse (nothing kept), Result_Memory (nothing kept). A later version's
    // data (a newer Nebula wrote it) is Result_Ok and kept as it is: see isNewer.
    Result parse(const u8* pData, u32 size);

    // The data is a later version's, kept byte for byte and written back unchanged by serialize: no value is read or
    // changed in it (the services answer LUMA_E_ABSENT for this file), no mod is listed, nothing is forgotten in it.
    bool isNewer() const { return mNewer; }

    // The data serialize writes, header excluded: the make room the save handler gives on top of the fixed part.
    u32 getDataSize() const { return mNewer ? mSize : (mMods != 0 ? 4 + mSize : 4); }

    // `pModId` is a mod's id, `pKey` a key by the rule (the service checks both before it calls).
    // The value's length, or -1 when not set; copies min(length, room) bytes into pOut.
    s64 get(const char* pModId, const char* pKey, void* pOut, u32 room) const;
    Result set(const char* pModId, const char* pKey, const void* pValue, u32 length);
    Result remove(const char* pModId, const char* pKey);
    // A removed mod's kept data (services/mods.md 8, services/save.md 5): its entries' bytes here, 0 when none.
    u32 getModBytes(const char* pModId) const;
    // The bytes of the entries any mod keeps for `pModId` (its "<id>/" keys), 0 when none.
    u32 getForBytes(const char* pModId) const;
    // FORGET: the mod's entries go, and every other mod's "<id>/" entries for it (written at the file's next save by
    // the game).
    void forgetMod(const char* pModId);
    // takes_over (item 6): the old id's entries move to the new id, unless the new id has entries already.
    Result renameMod(const char* pOldId, const char* pNewId);

    static bool isValidKey(const char* pKey);

    // The luma record in a game-data file (BinaryDataChunkHolder::makeFileBinary's form): the offset of its size field
    // and of its data, and the data's size. False when the file has none or does not hold together.
    static bool findInFile(const u8* pFile, u32 size, u32* pSizeAt, u32* pDataAt, u32* pDataSize);
    // Each mod's block with entries in order: its id (not terminated) and length, and its entries' bytes (a block of 0
    // bytes, which this game never writes, is passed over).
    void forEachMod(void (*pFn)(void* pUser, const char* pId, u32 idLength, u32 bytes), void* pUser) const;
    // Each entry kept for a mod ("<id>/<name>", in any mod's block): that id (not terminated) and length, and the
    // entry's bytes; one call per entry.
    void forEachFor(void (*pFn)(void* pUser, const char* pId, u32 idLength, u32 bytes), void* pUser) const;

private:
    // The offset of the mod's block (its id length byte) in mData, or -1.
    s32 findMod(const char* pModId) const;
    // The offset of the entry (its key length byte) in the mod's block at modAt, or -1.
    s32 findEntry(u32 modAt, const char* pKey) const;
    u32 modBytes(u32 modAt) const;
    // The whole entry at `at` (its key length byte): key, value and both lengths.
    u32 entrySize(u32 at) const;
    // The entry at `at` is kept for the mod `pModId` (its key starts "<id>/").
    bool isKeptFor(u32 at, const char* pModId, u32 idLength) const;
    void setModBytes(u32 modAt, u32 bytes);
    // Replaces mData[at, at + removed) with `inserted` bytes of room (written by the caller); false when no memory.
    bool splice(u32 at, u32 removed, u32 inserted);
    void fileNumber(char (&rText)[4]) const;

    const GameDataHolder* mHolder;
    u32 mModMost;
    u32 mChunkMost;
    u8* mData;
    u32 mSize;
    u32 mRoom;
    u32 mMods;
    bool mNewer;    // mData holds a later version's whole data (its version and count too), mMods 0
};
