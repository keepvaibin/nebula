#include "Game/System/GameDataGalaxyStorage.hpp"
#include "Game/System/SaveBinary.hpp"
#include "Game/System/GameRules.hpp"
#include "Game/System/BinaryDataContentAccessor.hpp"
#include "Game/System/GalaxyStatusAccessor.hpp"
#include "Game/System/GameDataFunction.hpp"
#include "Game/System/GameDataHolder.hpp"
#include "Game/System/ScenarioDataParser.hpp"
#include "Game/Util/HashUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/MemoryUtil.hpp"
#include "Game/Util/StringUtil.hpp"

// The record (Nebula.sav version 5): the galaxy count, then each galaxy's name (SaveWriter::writeName), its mission
// count (u32), and each mission's flags (a byte: 1 its star owned, 2 visited) and most coins (u32).
//
// The console's chunk, read only to convert an old file: the galaxy count, a header of attributes by 16-bit name hash
// and u16 offset (BinaryDataContentAccessor), then a record a galaxy keyed by its name's 16-bit hash.
namespace {
    enum MissionFlag {
        MissionFlag_PowerStar = 0x1,
        MissionFlag_Visited = 0x2,
    };

    // An attribute the file's header places inside the record, or one it does not list.
    inline bool isAttributeInRecord(const BinaryDataContentAccessor& rAccessor, const char* pName, u32 size, u8* pRecord, u32 recordSize) {
        const u8* ptr = static_cast< const u8* >(rAccessor.getPointer(pName, pRecord));
        return ptr == nullptr || static_cast< u32 >(ptr - pRecord) + size <= recordSize;
    }
};  // namespace

bool GameDataSomeScenarioAccessor::hasPowerStar() const {
    return mSomeGalaxyStorage->hasPowerStar(mScenarioNum - 1);
}

bool GameDataSomeScenarioAccessor::isAlreadyVisited() const {
    return mSomeGalaxyStorage->isAlreadyVisited(mScenarioNum - 1);
}

s32 GameDataSomeScenarioAccessor::getMaxCoinNum() const {
    return MR::clamp(mSomeGalaxyStorage->getMaxCoinNum(mScenarioNum - 1), 0, GameRules::maxCoins());
}

void GameDataSomeScenarioAccessor::setPowerStarFlag(bool isOwned) {
    setBitFlagAccordingToBool(mSomeGalaxyStorage->mPowerStarOwnedFlags, isOwned);
}

void GameDataSomeScenarioAccessor::setFlagAlreadyVisited(bool isVisited) {
    setBitFlagAccordingToBool(mSomeGalaxyStorage->mAlreadyVisitedFlags, isVisited);
}

void GameDataSomeScenarioAccessor::updateMaxCoinNum(int coinNum) {
    if (getMaxCoinNum() < coinNum) {
        s32 scenarioNo = mScenarioNum - 1;
        u16 maxCoins = MR::clamp(coinNum, 0, GameRules::maxCoins());
        mSomeGalaxyStorage->setMaxCoinNum(scenarioNo, maxCoins);
    }
}

void GameDataSomeScenarioAccessor::setBitFlagAccordingToBool(u8* pFlags, bool isOn) {
    const s32 scenarioNo = mScenarioNum - 1;
    if (!mSomeGalaxyStorage->hasSlot(scenarioNo)) {
        return;
    }
    if (isOn) {
        pFlags[scenarioNo >> 3] |= (1 << (scenarioNo & 7));
    } else {
        pFlags[scenarioNo >> 3] &= ~(1 << (scenarioNo & 7));
    }
}

GameDataSomeGalaxyStorage::GameDataSomeGalaxyStorage(const GalaxyStatusAccessor& rAccessor) {
    mGalaxyName = rAccessor.getName();
    mPowerStarNum = rAccessor.getPowerStarNum();
    mSlots = 8;
    if (rAccessor.getScenarioNum() > mSlots) {
        mSlots = rAccessor.getScenarioNum();
    }
    if (mPowerStarNum > mSlots) {
        mSlots = mPowerStarNum;
    }
    const s32 flagBytes = (mSlots + 7) / 8;
    mPowerStarOwnedFlags = new u8[flagBytes];
    mAlreadyVisitedFlags = new u8[flagBytes];
    mMaxCoinNum = new u16[mSlots];
    resetAllData();
}

GameDataSomeGalaxyStorage::GameDataSomeGalaxyStorage()
    : mGalaxyName(""), mPowerStarNum(0), mSlots(0), mPowerStarOwnedFlags(nullptr), mAlreadyVisitedFlags(nullptr), mMaxCoinNum(nullptr) {
}

void GameDataSomeGalaxyStorage::resetAllData() {
    const s32 flagBytes = (mSlots + 7) / 8;
    for (s32 idx = 0; idx < flagBytes; idx++) {
        mPowerStarOwnedFlags[idx] = 0;
        mAlreadyVisitedFlags[idx] = 0;
    }

    for (s32 idx = 0; idx < mSlots; idx++) {
        mMaxCoinNum[idx] = 0;
    }
}

s32 GameDataSomeGalaxyStorage::getPowerStarNumOwned() const {
    s32 numOwned = 0;
    for (s32 scenarioNo = 1; scenarioNo <= mPowerStarNum; scenarioNo++) {
        if (hasPowerStar(scenarioNo - 1)) {
            numOwned++;
        }
    }
    return numOwned;
}

ChunkRead GameDataSomeGalaxyStorage::deserialize(const BinaryDataContentAccessor& rAccessor, const u8* pData) {
    u8* powerStarFlags = (u8*)rAccessor.getPointer("mPowerStarFlag", (u8*)pData);
    mPowerStarOwnedFlags[0] = powerStarFlags != nullptr ? *powerStarFlags : 0;

    u8* firstPlayFlags = (u8*)rAccessor.getPointer("mFirstPlayFlag", (u8*)pData);
    mAlreadyVisitedFlags[0] = firstPlayFlags != nullptr ? *firstPlayFlags : 0;

    const u8* maxCoinNums = (const u8*)rAccessor.getPointer("mMaxCoinNum", (u8*)pData);
    for (s32 idx = 0; idx < 8; idx++) {
        if (maxCoinNums != nullptr) {
            mMaxCoinNum[idx] = MR::loadSaveU16(maxCoinNums + idx * sizeof(u16));
        } else {
            mMaxCoinNum[idx] = 0;
        }
    }

    if (powerStarFlags == nullptr || firstPlayFlags == nullptr || maxCoinNums == nullptr) {
        return ChunkRead::Damaged;
    }

    // Past eight, if the save has them: a count, then that many missions' flags and coins. A save can have fewer or more than this mod now does.
    const u8* more = (const u8*)rAccessor.getPointer("mStarEx", (u8*)pData);
    if (more != nullptr) {
        // The tables lie in the record or the save is damaged: the count is the file's, the room is the header's.
        const u32 recordSize = rAccessor.getDataSize();
        const u32 at = static_cast< u32 >(more - pData);
        const u32 available = at <= recordSize ? recordSize - at : 0;
        if (available < 2) {
            return ChunkRead::Damaged;
        }
        const s32 extra = MR::loadSaveU16(more);
        const s32 bytes = (extra + 7) / 8;
        if (2u + 2u * static_cast< u32 >(bytes) + 2u * static_cast< u32 >(extra) > available) {
            return ChunkRead::Damaged;
        }
        for (s32 idx = 0; idx < extra; idx++) {
            const s32 scenarioNo = idx + 8;
            if (scenarioNo >= mSlots) {
                break;
            }
            if ((more[2 + (idx >> 3)] & (1 << (idx & 7))) != 0) {
                mPowerStarOwnedFlags[scenarioNo >> 3] |= (1 << (scenarioNo & 7));
            }
            if ((more[2 + bytes + (idx >> 3)] & (1 << (idx & 7))) != 0) {
                mAlreadyVisitedFlags[scenarioNo >> 3] |= (1 << (scenarioNo & 7));
            }
            mMaxCoinNum[scenarioNo] = MR::loadSaveU16(more + 2 + 2 * bytes + idx * sizeof(u16));
        }
    }

    return ChunkRead::Ok;
}

GameDataAllGalaxyStorage::GameDataAllGalaxyStorage() : mNoGalaxy(new GameDataSomeGalaxyStorage()) {
    mSomeGalaxyStorages.init(64);

    ScenarioDataIter iter = MR::makeBeginScenarioDataIter();
    while (!iter.isEnd()) {
        GalaxyStatusAccessor accessor = iter.makeAccessor();
        if (accessor.getPowerStarNum() != 0) {
            mSomeGalaxyStorages.push_back(new GameDataSomeGalaxyStorage(accessor));
        }
        iter.goNext();
    }

    // First galaxy of a name, and of a save hash, in list order (as the scans found them).
    mNames.reset(static_cast< u32 >(getGalaxyNum()));
    mSaveHashes.reset(static_cast< u32 >(getGalaxyNum()));
    for (s32 idx = 0; idx < getGalaxyNum(); idx++) {
        const char* pName = mSomeGalaxyStorages[idx]->mGalaxyName;
        mNames.add(pName, static_cast< u32 >(idx));
        mSaveHashes.add(pName, static_cast< u16 >(MR::getHashCode(pName)), static_cast< u32 >(idx));
    }
}

bool GameDataAllGalaxyStorage::isExistAccessor(const char* pGalaxyName, int scenarioNum) const {
    if (findIndex(pGalaxyName) < 0) {
        return false;
    }

    GalaxyStatusAccessor accessor = MR::makeGalaxyStatusAccessor(pGalaxyName);
    if (scenarioNum >= 1 && scenarioNum <= accessor.getScenarioNum()) {
        return true;
    }

    return false;
}

// A galaxy the save keeps no storage for (no stars, or not a galaxy) reads and keeps nothing.
GameDataSomeScenarioAccessor GameDataAllGalaxyStorage::makeAccessor(const char* pGalaxyName, int scenarioNum) const {
    const s32 index = findIndex(pGalaxyName);
    return GameDataSomeScenarioAccessor(index >= 0 ? mSomeGalaxyStorages[index] : mNoGalaxy, scenarioNum);
}

s32 GameDataAllGalaxyStorage::calcCurrentPowerStarNum() const {
    s32 powerStarNum = 0;
    for (s32 idx = 0; idx < getGalaxyNum(); idx++) {
        powerStarNum += mSomeGalaxyStorages[idx]->getPowerStarNumOwned();
    }
    return powerStarNum;
}

s32 GameDataAllGalaxyStorage::getPowerStarNumOwned(const char* pGalaxyName) const {
    const s32 index = findIndex(pGalaxyName);
    return index >= 0 ? mSomeGalaxyStorages[index]->getPowerStarNumOwned() : 0;
}

s32 GameDataAllGalaxyStorage::getGalaxyNum() const {
    return mSomeGalaxyStorages.size();
}

GameDataSomeGalaxyStorage* GameDataAllGalaxyStorage::getGalaxyStorage(int index) {
    return mSomeGalaxyStorages[index];
}

u32 GameDataAllGalaxyStorage::makeHeaderHashCode() const {
    return 0xBF0640EE;
}

u32 GameDataAllGalaxyStorage::getSignature() const {
    return 'GALA';
}

ChunkRead GameDataAllGalaxyStorage::deserialize(const u8* pData, u32 dataSize) {
    // The galaxy count, then the header's two counts.
    if (dataSize < 6) {
        return ChunkRead::Damaged;
    }

    s32 attributeNum = MR::loadSaveU16(pData + 0);
    const char* name;
    BinaryDataContentAccessor accessor((u8*)(pData + 2));
    u32 readOffset = accessor.getHeaderSize() + 2;
    const u32 recordSize = accessor.getDataSize();

    if (readOffset > dataSize) {
        return ChunkRead::Damaged;
    }

    u8* first = (u8*)(pData + readOffset);
    name = "mGalaxyName";
    if (accessor.getPointer(name, first) == nullptr || !isAttributeInRecord(accessor, name, sizeof(u16), first, recordSize) ||
        !isAttributeInRecord(accessor, "mPowerStarFlag", sizeof(u8), first, recordSize) ||
        !isAttributeInRecord(accessor, "mFirstPlayFlag", sizeof(u8), first, recordSize) ||
        !isAttributeInRecord(accessor, "mMaxCoinNum", sizeof(u16) * 8, first, recordSize)) {
        return ChunkRead::Damaged;
    }

    // A galaxy this game does not have (a removed mod's) is skipped; a damaged record fails the chunk.
    bool isUnknown = false;

    for (s32 idx = 0; idx < attributeNum; idx++) {
        if (recordSize > dataSize - readOffset) {
            return ChunkRead::Damaged;
        }

        u8* ptr = (u8*)(pData + readOffset);
        s32 galaxyIndex = findIndex(MR::loadSaveU16(accessor.getPointer(name, ptr)));
        if (galaxyIndex < 0) {
            isUnknown = true;
        } else if (mSomeGalaxyStorages[galaxyIndex]->deserialize(accessor, ptr) == ChunkRead::Damaged) {
            return ChunkRead::Damaged;
        }
        readOffset += accessor.getDataSize();
    }

    return isUnknown ? ChunkRead::Unknown : ChunkRead::Ok;
}

void GameDataAllGalaxyStorage::initializeData() {
    for (s32 idx = 0; idx < getGalaxyNum(); idx++) {
        getGalaxyStorage(idx)->resetAllData();
    }
    mKept.clear();
}

s32 GameDataAllGalaxyStorage::findIndex(const char* pGalaxyName) const {
    const u32 index = mNames.find(pGalaxyName);
    return index == MR::NameIndex::cNoValue ? -1 : static_cast< s32 >(index);
}

s32 GameDataAllGalaxyStorage::findIndex(u16 galaxyNameHash) const {
    const u32 index = mSaveHashes.findHash(galaxyNameHash);
    return index == MR::NameIndex::cNoValue ? -1 : static_cast< s32 >(index);
}

void GameDataSomeGalaxyStorage::writeRecord(SaveWriter& rWriter) const {
    rWriter.writeU32(static_cast< u32 >(mSlots) + mKept.getCount());
    for (s32 scenarioNo = 0; scenarioNo < mSlots; scenarioNo++) {
        rWriter.writeU8((hasPowerStar(scenarioNo) ? MissionFlag_PowerStar : 0) | (isAlreadyVisited(scenarioNo) ? MissionFlag_Visited : 0));
        rWriter.writeU32(mMaxCoinNum[scenarioNo]);
    }
    mKept.write(rWriter);
}

ChunkRead GameDataSomeGalaxyStorage::readRecord(SaveReader& rReader) {
    const u32 missions = rReader.readU32();
    if (missions > static_cast< u32 >(rReader.getAvailable()) / 5) {
        return ChunkRead::Damaged;
    }
    for (u32 idx = 0; idx < missions; idx++) {
        const u8* const pMission = rReader.getCursor();
        const u8 flags = rReader.readU8();
        const u32 coins = rReader.readU32();
        if ((flags & ~(MissionFlag_PowerStar | MissionFlag_Visited)) != 0 || coins > 0xFFFF) {
            return ChunkRead::Damaged;
        }
        const s32 scenarioNo = static_cast< s32 >(idx);
        if (!hasSlot(scenarioNo)) {
            if (!mKept.add(pMission, static_cast< u32 >(rReader.getCursor() - pMission))) {
                return ChunkRead::Damaged;
            }
            continue;
        }
        if ((flags & MissionFlag_PowerStar) != 0) {
            mPowerStarOwnedFlags[scenarioNo >> 3] |= (1 << (scenarioNo & 7));
        }
        if ((flags & MissionFlag_Visited) != 0) {
            mAlreadyVisitedFlags[scenarioNo >> 3] |= (1 << (scenarioNo & 7));
        }
        mMaxCoinNum[scenarioNo] = static_cast< u16 >(coins);
    }
    return ChunkRead::Ok;
}

const char* GameDataAllGalaxyStorage::getRecordName() const {
    return "galaxies";
}

void GameDataAllGalaxyStorage::writeRecord(SaveWriter& rWriter) const {
    rWriter.writeU32(static_cast< u32 >(getGalaxyNum()) + mKept.getCount());
    for (s32 idx = 0; idx < getGalaxyNum(); idx++) {
        const GameDataSomeGalaxyStorage* const pStorage = mSomeGalaxyStorages[idx];
        rWriter.writeName(pStorage->mGalaxyName);
        pStorage->writeRecord(rWriter);
    }
    mKept.write(rWriter);
}

// A galaxy this game does not have (a removed mod's) is kept as it is.
ChunkRead GameDataAllGalaxyStorage::readRecord(SaveReader& rReader) {
    bool isUnknown = false;
    const u32 count = rReader.readU32();
    for (u32 idx = 0; idx < count && !rReader.isOver(); idx++) {
        const u8* const pEntry = rReader.getCursor();
        const char* const pName = rReader.readName();
        if (pName == nullptr) {
            return ChunkRead::Damaged;
        }
        const s32 galaxyIndex = findIndex(pName);
        // An unknown galaxy's missions are read past by the storage that keeps none.
        GameDataSomeGalaxyStorage* const pStorage = galaxyIndex >= 0 ? mSomeGalaxyStorages[galaxyIndex] : mNoGalaxy;
        if (pStorage->readRecord(rReader) == ChunkRead::Damaged) {
            return ChunkRead::Damaged;
        }
        if (galaxyIndex < 0) {
            isUnknown = true;
            mNoGalaxy->mKept.clear();
            if (!mKept.add(pEntry, static_cast< u32 >(rReader.getCursor() - pEntry))) {
                return ChunkRead::Damaged;
            }
        }
    }
    return isUnknown ? ChunkRead::Unknown : ChunkRead::Ok;
}
