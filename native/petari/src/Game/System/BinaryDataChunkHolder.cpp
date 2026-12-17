#include "Game/System/BinaryDataChunkHolder.hpp"
#include "Game/Util/Array.hpp"
#include "Game/Util/MemoryUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include <nebula_module.h>

namespace {
    const s32 cFirstChunkRoom = 8;

    // A record's head in a file's reader: its name, version and the size of its data, which lies in what is left.
    // False: the head or the data do not lie in the file.
    bool readRecordHead(SaveReader& rReader, const char** ppName, u32* pVersion, u32* pSize) {
        *ppName = rReader.readName();
        *pVersion = rReader.readU32();
        *pSize = rReader.readU32();
        return !rReader.isOver() && *ppName != nullptr && *pSize <= static_cast< u32 >(rReader.getAvailable());
    }
}  // namespace

BinaryDataChunkHolder::BinaryDataChunkHolder()
    : mChunks(new BinaryDataChunkBase*[cFirstChunkRoom]), mChunkRoom(cFirstChunkRoom), mNumChunks(0) {
}

BinaryDataChunkHolder::~BinaryDataChunkHolder() {
    delete[] mChunks;
}

void BinaryDataChunkHolder::addChunk(BinaryDataChunkBase* pChunk) {
    if (mNumChunks == mChunkRoom) {
        mChunks = MR::growArray(mChunks, mChunkRoom);
        mChunkRoom *= 2;
    }
    mChunks[mNumChunks++] = pChunk;
}

u32 BinaryDataChunkHolder::makeFileBinary(u8* pData, u32 capacity) {
    SaveWriter writer(pData, static_cast< s32 >(capacity));
    writer.writeU32(SaveRecordFile::cMagic);
    writer.writeU32(static_cast< u32 >(mNumChunks) + mOthers.getCount());

    for (s32 idx = 0; idx < mNumChunks && !writer.isOver(); idx++) {
        const BinaryDataChunkBase* const pChunk = mChunks[idx];
        writer.writeName(pChunk->getRecordName());
        writer.writeU32(pChunk->getRecordVersion());
        u8* const pSize = writer.take(sizeof(u32));
        const s32 start = writer.getPosition();
        pChunk->writeRecord(writer);
        if (pSize != nullptr && !writer.isOver()) {
            MR::storeSaveU32(pSize, static_cast< u32 >(writer.getPosition() - start));
        }
    }

    mOthers.write(writer);

    return writer.isOver() ? 0 : static_cast< u32 >(writer.getPosition());
}

bool BinaryDataChunkHolder::loadFromFileBinary(const u8* pData, u32 dataSize) {
    for (s32 idx = 0; idx < mNumChunks; idx++) {
        mChunks[idx]->initializeData();
    }
    mOthers.clear();

    SaveReader reader(pData, static_cast< s32 >(dataSize));
    const u32 magic = reader.readU32();
    const u32 count = reader.readU32();
    if (reader.isOver() || magic != SaveRecordFile::cMagic) {
        return false;
    }

    bool success = true;
    for (u32 i = 0; i < count; i++) {
        const char* pName;
        u32 version;
        u32 size;
        const u8* const pRecord = reader.getCursor();
        if (!readRecordHead(reader, &pName, &version, &size)) {
            nebula_log("save: a record does not lie in its file\n");
            return false;
        }

        BinaryDataChunkBase* const pChunk = findFromRecordName(pName);
        if (pChunk == nullptr) {
            nebula_log("save: record %s is not one this game has; it is kept as it is\n", pName);
            if (!mOthers.add(pRecord, static_cast< u32 >(reader.getCursor() - pRecord) + size)) {
                success = false;
            }
        } else if (version != pChunk->getRecordVersion()) {
            nebula_log("save: record %s is version %u; this game reads %u\n", pName, version, pChunk->getRecordVersion());
            success = false;
        } else {
            SaveReader record(reader.getCursor(), static_cast< s32 >(size));
            ChunkRead result = pChunk->readRecord(record);
            // A record is read whole and no further.
            if (record.isOver() || record.getAvailable() != 0) {
                result = ChunkRead::Damaged;
            }
            switch (result) {
            case ChunkRead::Ok:
                break;
            case ChunkRead::Unknown:
                nebula_log("save: record %s holds entries of content this game does not have; they are kept as they are\n", pName);
                break;
            case ChunkRead::Damaged:
                nebula_log("save: record %s is damaged\n", pName);
                success = false;
                break;
            }
        }
        reader.skip(static_cast< s32 >(size));
    }

    if (reader.getAvailable() != 0) {
        nebula_log("save: a file has bytes past its records\n");
        success = false;
    }
    return success;
}

bool BinaryDataChunkHolder::loadFromChunkBinary(const u8* pData, u32 dataSize) {
    s32 offset = 0;

    if (dataSize < calcBinarySize(pData, dataSize)) {
        return false;
    }

    offset += 4;
    bool hashError = false;
    bool deserializeError = false;

    for (s32 idx = 0; idx < pData[1]; idx++) {
        const u8* chunkData = &pData[offset];
        const u32 chunkSize = MR::loadSaveU32(chunkData + BinaryDataChunk::cSize);
        BinaryDataChunkBase* chunk = findFromSignature(MR::loadSaveU32(chunkData + BinaryDataChunk::cSignature));

        if (chunk != nullptr) {
            if (MR::loadSaveU32(chunkData + BinaryDataChunk::cHash) != chunk->makeHeaderHashCode()) {
                hashError = true;
            }

            const u32 signature = chunk->getSignature();
            switch (chunk->deserialize(chunkData + BinaryDataChunk::cDataOffset, chunkSize - BinaryDataChunk::cDataOffset)) {
            case ChunkRead::Ok:
                break;
            case ChunkRead::Unknown:
                nebula_log("save: chunk %c%c%c%c holds entries of content this game does not have; they are skipped\n",
                           static_cast< char >(signature >> 24), static_cast< char >(signature >> 16),
                           static_cast< char >(signature >> 8), static_cast< char >(signature));
                break;
            case ChunkRead::Damaged:
                nebula_log("save: chunk %c%c%c%c is damaged\n", static_cast< char >(signature >> 24),
                           static_cast< char >(signature >> 16), static_cast< char >(signature >> 8),
                           static_cast< char >(signature));
                deserializeError = true;
                break;
            }
        }
        offset += chunkSize;
    }

    bool success = true;
    // A Wii save being converted keeps its contents whatever its hashes.
    if (hashError && !gOldSaveOrder) {
        success = false;
    }

    if (deserializeError) {
        success = false;
    }

    if (dataSize < offset) {
        success = false;
    }

    return success;
}

BinaryDataChunkBase* BinaryDataChunkHolder::findFromSignature(u32 signature) const {
    for (s32 idx = 0; idx < mNumChunks; idx++) {
        BinaryDataChunkBase* chunk = mChunks[idx];

        if (chunk->getSignature() == signature) {
            return chunk;
        }
    }

    return nullptr;
}

BinaryDataChunkBase* BinaryDataChunkHolder::findFromRecordName(const char* pName) const {
    for (s32 idx = 0; idx < mNumChunks; idx++) {
        if (MR::isEqualString(mChunks[idx]->getRecordName(), pName)) {
            return mChunks[idx];
        }
    }

    return nullptr;
}

// The file's size by its chunks' sizes; past any dataSize when a chunk does not lie in dataSize bytes.
u32 BinaryDataChunkHolder::calcBinarySize(const u8* pData, u32 dataSize) {
    const u32 cDamaged = 0xFFFFFFFF;
    if (dataSize < 4) {
        return cDamaged;
    }

    u32 size = 4;
    for (s32 idx = 0; idx < pData[1]; idx++) {
        if (dataSize - size < BinaryDataChunk::cDataOffset) {
            return cDamaged;
        }

        const u32 chunkSize = MR::loadSaveU32(&pData[size] + BinaryDataChunk::cSize);
        if (chunkSize < BinaryDataChunk::cDataOffset || chunkSize > dataSize - size) {
            return cDamaged;
        }

        size += chunkSize;
    }
    return size;
}

bool BinaryDataChunkHolder::findRecord(const u8* pFile, u32 size, const char* pName, u32* pSizeAt, u32* pDataAt, u32* pDataSize) {
    if (pFile == nullptr) {
        return false;
    }
    SaveReader reader(pFile, static_cast< s32 >(size));
    const u32 magic = reader.readU32();
    const u32 count = reader.readU32();
    if (reader.isOver() || magic != SaveRecordFile::cMagic) {
        return false;
    }
    for (u32 i = 0; i < count; i++) {
        const char* pRecordName;
        u32 version;
        u32 dataSize;
        if (!readRecordHead(reader, &pRecordName, &version, &dataSize)) {
            return false;
        }
        if (MR::isEqualString(pRecordName, pName)) {
            *pSizeAt = static_cast< u32 >(reader.getPosition()) - sizeof(u32);
            *pDataAt = static_cast< u32 >(reader.getPosition());
            *pDataSize = dataSize;
            return true;
        }
        reader.skip(static_cast< s32 >(dataSize));
    }
    return false;
}
