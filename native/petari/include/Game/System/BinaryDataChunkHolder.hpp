#pragma once

#include "Game/System/SaveBinary.hpp"
#include "Game/System/SaveBytes.hpp"
#include "Game/System/SaveKept.hpp"

// What a record's or an old chunk's read found.
enum class ChunkRead {
    Ok,       // every entry read
    Unknown,  // read, with entries of content this game does not have (a removed mod's galaxy, say) kept as they are (an old chunk's: skipped)
    Damaged,  // the data does not hold together: the file's load fails
};

// A part of a user file's data (a game file's flags, its galaxies, ...). Nebula.sav version 5 holds it as a named
// record (SaveRecordFile below); the console's chunk of it is read only to convert an older file once.
class BinaryDataChunkBase {
public:
    // The record: its name, the version of its data's form, and its data, written never past the writer's room (the
    // writer is over when it did not fit) and read whole from a reader over exactly the record's data.
    virtual const char* getRecordName() const = 0;
    virtual u32 getRecordVersion() const {
        return 1;
    }
    virtual void writeRecord(SaveWriter& rWriter) const = 0;
    virtual ChunkRead readRecord(SaveReader& rReader) = 0;
    virtual void initializeData() = 0;

    // The console's chunk (a version 4 Nebula.sav's files, a GameData.bin's): its signature, header hash and read.
    virtual u32 makeHeaderHashCode() const = 0;
    virtual u32 getSignature() const = 0;
    virtual ChunkRead deserialize(const u8*, u32) = 0;

protected:
    // A chunk is destroyed as itself, never through this.
    ~BinaryDataChunkBase() = default;
};

// A user file in Nebula.sav version 5: cMagic, the record count, then each record: its name (SaveWriter::writeName),
// its version and its data's size (u32 each), and the data. Host order (little-endian).
namespace SaveRecordFile {
    const u32 cMagic = 0x4655424E;  // "NBUF"
    const u32 cHeaderSize = 8;
};  // namespace SaveRecordFile

// One chunk in a user file of the console's layout (GameData.bin, Nebula.sav version 4): its signature, header hash
// and size (header included), then its data. Read only to convert such a file.
namespace BinaryDataChunk {
    const u32 cSignature = 0x0;
    const u32 cHash = 0x4;
    const u32 cSize = 0x8;
    const u32 cDataOffset = 0xC;
};  // namespace BinaryDataChunk

class BinaryDataChunkHolder {
public:
    BinaryDataChunkHolder();
    // Its chunk list goes; the chunks are their owners'.
    ~BinaryDataChunkHolder();
    BinaryDataChunkHolder(const BinaryDataChunkHolder&) = delete;
    BinaryDataChunkHolder& operator=(const BinaryDataChunkHolder&) = delete;

    void addChunk(BinaryDataChunkBase* pChunk);
    // The file's records into pData; their size, or 0 when they do not fit `capacity` (nothing is written past it).
    u32 makeFileBinary(u8* pData, u32 capacity);
    // A file makeFileBinary made: every part first to its initial values, then each record read. False: the file
    // does not hold together, or a record of a version this game does not read or one that is damaged.
    bool loadFromFileBinary(const u8* pData, u32 dataSize);
    // The records of the file read last that this game has no part for go: a new or an erased file has none.
    void forgetOthers() {
        mOthers.clear();
    }
    // A file of the console's chunk layout, read once to convert it (SaveDataHandler).
    bool loadFromChunkBinary(const u8* pData, u32 dataSize);
    BinaryDataChunkBase* findFromSignature(u32 signature) const;
    BinaryDataChunkBase* findFromRecordName(const char* pName) const;
    static u32 calcBinarySize(const u8* pData, u32 dataSize);
    // The record named pName in a file makeFileBinary made: the offset of its size field and of its data, and the
    // data's size. False when the file has none or does not hold together.
    static bool findRecord(const u8* pFile, u32 size, const char* pName, u32* pSizeAt, u32* pDataAt, u32* pDataSize);

    BinaryDataChunkBase** mChunks;
    s32 mChunkRoom;
    s32 mNumChunks;
    SaveKept mOthers;  // the records this game has no part for, whole
};
