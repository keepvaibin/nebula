#include "Game/System/ModGalaxyChunk.hpp"
#include "Game/System/LumaSaveChunk.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Util/StringUtil.hpp"

#include <cstring>

namespace {
    const char cRecordName[] = "modGalaxies";

    struct Added {
        const char* mGalaxy;
        const char* mMod;
    };
    Added* sAdded = nullptr;
    s32 sAddedNum = 0;

    const char* copyOf(const char* pText) {
        const size_t size = strlen(pText) + 1;
        char* const pCopy = new (NebulaArena::root(), 0) char[size];
        memcpy(pCopy, pText, size);
        return pCopy;
    }

    // The bytes of a galaxy in a file's "galaxies" record (GameDataAllGalaxyStorage::writeRecord): its name, its mission count and five
    // bytes a mission.
    u32 galaxyBytes(const u8* pRecord, u32 size, const char* pGalaxyName) {
        SaveReader reader(pRecord, static_cast< s32 >(size));
        const u32 count = reader.readU32();
        for (u32 i = 0; i < count && !reader.isOver(); i++) {
            const s32 start = reader.getPosition();
            const char* const pName = reader.readName();
            const u32 missions = reader.readU32();
            if (pName == nullptr || missions > static_cast< u32 >(reader.getAvailable()) / 5) {
                return 0;
            }
            reader.skip(static_cast< s32 >(missions * 5));
            if (MR::isEqualString(pName, pGalaxyName)) {
                return static_cast< u32 >(reader.getPosition() - start);
            }
        }
        return 0;
    }
}  // namespace

void ModGalaxies::add(const char* pGalaxyName, const char* pModId) {
    if (pGalaxyName == nullptr || pModId == nullptr || findMod(pGalaxyName) != nullptr) {
        return;
    }
    Added* const pAdded = new (NebulaArena::root(), 0) Added[sAddedNum + 1];
    for (s32 i = 0; i < sAddedNum; i++) {
        pAdded[i] = sAdded[i];
    }
    pAdded[sAddedNum++] = {copyOf(pGalaxyName), copyOf(pModId)};
    delete[] sAdded;
    sAdded = pAdded;
}

const char* ModGalaxies::findMod(const char* pGalaxyName) {
    for (s32 i = 0; i < sAddedNum; i++) {
        if (MR::isEqualString(sAdded[i].mGalaxy, pGalaxyName)) {
            return sAdded[i].mMod;
        }
    }
    return nullptr;
}

const char* ModGalaxyChunk::getRecordName() const {
    return cRecordName;
}

void ModGalaxyChunk::writeRecord(SaveWriter& rWriter) const {
    rWriter.writeU32(static_cast< u32 >(sAddedNum) + mAway.getCount());
    for (s32 i = 0; i < sAddedNum; i++) {
        rWriter.writeName(sAdded[i].mGalaxy);
        rWriter.writeName(sAdded[i].mMod);
    }
    mAway.write(rWriter);
}

ChunkRead ModGalaxyChunk::readRecord(SaveReader& rReader) {
    const u32 count = rReader.readU32();
    for (u32 i = 0; i < count && !rReader.isOver(); i++) {
        const u8* const pEntry = rReader.getCursor();
        const char* const pGalaxy = rReader.readName();
        const char* const pMod = rReader.readName();
        if (pGalaxy == nullptr || pMod == nullptr) {
            return ChunkRead::Damaged;
        }
        if (ModGalaxies::findMod(pGalaxy) == nullptr && !mAway.add(pEntry, static_cast< u32 >(rReader.getCursor() - pEntry))) {
            return ChunkRead::Damaged;
        }
    }
    return ChunkRead::Ok;
}

void ModGalaxyChunk::initializeData() {
    mAway.clear();
}

u32 ModGalaxyChunk::makeHeaderHashCode() const {
    return 0;
}

u32 ModGalaxyChunk::getSignature() const {
    return 'MGAL';
}

ChunkRead ModGalaxyChunk::deserialize(const u8*, u32) {
    return ChunkRead::Ok;
}

const char* ModGalaxyChunk::takeAway(const char* pModId) {
    u32 size;
    for (u32 at = 0; const u8* const pEntry = mAway.next(&at, &size);) {
        SaveReader reader(pEntry, static_cast< s32 >(size));
        const char* const pGalaxy = reader.readName();
        const char* const pMod = reader.readName();
        if (MR::isEqualString(pMod, pModId) && strlen(pGalaxy) < sizeof(mTaken)) {
            strcpy(mTaken, pGalaxy);
            mAway.removeNamed(mTaken);
            return mTaken;
        }
    }
    return nullptr;
}

void ModGalaxyChunk::forEachOwned(const u8* pFile, u32 size, OwnedFn fn, void* pUser) {
    u32 sizeAt;
    u32 at;
    u32 length;
    u32 galaxiesAt = 0;
    u32 galaxiesSize = 0;
    if (!BinaryDataChunkHolder::findRecord(pFile, size, cRecordName, &sizeAt, &at, &length)) {
        return;
    }
    (void)BinaryDataChunkHolder::findRecord(pFile, size, "galaxies", &sizeAt, &galaxiesAt, &galaxiesSize);
    SaveReader reader(pFile + at, static_cast< s32 >(length));
    const u32 count = reader.readU32();
    for (u32 i = 0; i < count && !reader.isOver(); i++) {
        const char* const pGalaxy = reader.readName();
        const char* const pMod = reader.readName();
        if (pGalaxy == nullptr || pMod == nullptr) {
            return;
        }
        const size_t length = strlen(pMod);
        if (length == 0 || length > LumaSaveChunk::cIdMost) {
            continue;  // no mod has such an id
        }
        fn(pUser, pMod, static_cast< u32 >(length), galaxyBytes(pFile + galaxiesAt, galaxiesSize, pGalaxy));
    }
}
