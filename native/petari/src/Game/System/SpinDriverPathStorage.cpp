#include "Game/System/SpinDriverPathStorage.hpp"
#include "Game/System/SaveBinary.hpp"
#include "Game/System/GalaxyStatusAccessor.hpp"
#include "Game/System/ScenarioDataParser.hpp"
#include "Game/Util/HashUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/System/SaveBytes.hpp"

// The record (Nebula.sav version 5): the count of galaxies with paths kept, then each galaxy's name (SaveWriter::
// writeName) and its count of scenarios with paths kept; each scenario's number and its count of paths; each path's
// zone id and spin driver id (s32 each) and how far it is drawn (f32, 0 to 1). A path not drawn at all is not kept.
//
// The console's chunk, read only to convert an old file: a scenario block is a u16 size, then per zone a zone byte
// followed by its entries, then an end byte; an entry a header byte (a 6-bit id and flags), then one draw range byte
// when Interrupted is set (0 means whole).
namespace {
    enum EntryFlag {
        EntryFlag_Interrupted = 0x80,
        EntryFlag_Complete = 0x40,
        EntryFlag_IdMask = 0x3F,
    };

    enum ScenarioByte {
        ScenarioByte_ZoneStart = 0xC0,
        ScenarioByte_ZoneIdMask = 0x3F,
        ScenarioByte_End = 0xFF,
    };

    const u32 cScenarioHeaderSize = 2;
    const u32 cGalaxyHeaderSize = 6;

    // A path the record keeps: drawn some way.
    bool isKept(f32 drawRange) {
        return drawRange > 0.0f && !MR::isNearZero(drawRange);
    }
}  // namespace

SpinDriverPathStorageOne::SpinDriverPathStorageOne() {
    reset();
}

void SpinDriverPathStorageOne::reset() {
    mZoneId = -1;
    mSpinDriverId = -1;
    mDrawRange = -1.0f;
}

f32 SpinDriverPathStorageOne::registerToUse(int zoneId, int spinDriverId) {
    mZoneId = zoneId;
    mSpinDriverId = spinDriverId;
    mDrawRange = 0.0f;
    return mDrawRange;
}

void SpinDriverPathStorageOne::updateValue(f32 drawRange) {
    mDrawRange = drawRange;
}

s32 SpinDriverPathStorageOne::deserialize(const u8* pData, int zoneId) {
    const u8 header = pData[0];
    s32 size = 1;

    if ((header & EntryFlag_Interrupted) == 0) {
        mDrawRange = (header & EntryFlag_Complete) != 0 ? 1.0f : 0.0f;
    } else {
        const u8 drawRange = pData[1];
        mDrawRange = drawRange == 0 ? 1.0f : drawRange * getDrawRangeScale();
        size = 2;
    }

    mZoneId = zoneId;
    mSpinDriverId = header & EntryFlag_IdMask;
    return size;
}

SpinDriverPathStorageScenario::SpinDriverPathStorageScenario() {
    mOneStorage.init(16);
}

void SpinDriverPathStorageScenario::resetAllData() {
    mOneStorage.clear();
}

s32 SpinDriverPathStorageScenario::setup(int zoneId, int spinDriverId, f32* pDrawRange) {
    // Ids -1 and 0 are never stored.
    if (spinDriverId == -1 || spinDriverId == 0) {
        return -1;
    }

    for (s32 idx = 0; idx < mOneStorage.size(); idx++) {
        const SpinDriverPathStorageOne& rOne = mOneStorage[idx];
        if (0.0f <= rOne.mDrawRange && zoneId == rOne.mZoneId && spinDriverId == rOne.mSpinDriverId) {
            *pDrawRange = rOne.mDrawRange;
            return idx;
        }
    }

    SpinDriverPathStorageOne storage;
    storage.registerToUse(zoneId, spinDriverId);
    mOneStorage.push_back(storage);
    *pDrawRange = 0.0f;
    return mOneStorage.size() - 1;
}

void SpinDriverPathStorageScenario::updateValue(int spinDriverIndex, f32 drawRange) {
    mOneStorage[spinDriverIndex].updateValue(drawRange);
}

s32 SpinDriverPathStorageScenario::countSaved() const {
    s32 count = 0;
    for (s32 idx = 0; idx < mOneStorage.size(); idx++) {
        if (isKept(mOneStorage[idx].mDrawRange)) {
            count++;
        }
    }
    return count;
}

// Each pass reads at least one byte, and every read is checked against the block.
s32 SpinDriverPathStorageScenario::deserialize(const u8* pData, u32 dataSize) {
    resetAllData();

    s32 readOffset = 0;
    s32 zoneId = -1;

    for (;;) {
        // The size, what is read so far and the next byte lie in the block.
        if (static_cast< u32 >(readOffset) + cScenarioHeaderSize + 1 > dataSize) {
            return 0;
        }

        const u8 lead = pData[readOffset + cScenarioHeaderSize];
        if (lead == ScenarioByte_End) {
            return readOffset + cScenarioHeaderSize + 1;
        }

        if ((lead & ScenarioByte_ZoneStart) == ScenarioByte_ZoneStart) {
            zoneId = lead & ScenarioByte_ZoneIdMask;
            readOffset++;
            continue;
        }

        if (zoneId < 0) {
            return 0;
        }

        if ((lead & EntryFlag_Interrupted) != 0 && static_cast< u32 >(readOffset) + cScenarioHeaderSize + 2 > dataSize) {
            return 0;
        }

        SpinDriverPathStorageOne storage;
        readOffset += storage.deserialize(pData + readOffset + cScenarioHeaderSize, zoneId);
        mOneStorage.push_back(storage);
    }
}

s32 SpinDriverPathStorageScenario::calcMaxZoneId() const {
    s32 maxId = 0;
    for (s32 idx = 0; idx < mOneStorage.size(); idx++) {
        if (maxId < mOneStorage[idx].mZoneId) {
            maxId = mOneStorage[idx].mZoneId;
        }
    }
    return maxId;
}

SpinDriverPathStorageGalaxy::SpinDriverPathStorageGalaxy(const GalaxyStatusAccessor& rAccessor)
    : mScenarioStorage(nullptr), mNumScenarios(rAccessor.getScenarioNoMax()), mGalaxyName(rAccessor.getName()) {
    mScenarioStorage = new SpinDriverPathStorageScenario[mNumScenarios > 0 ? mNumScenarios : 1];
}

void SpinDriverPathStorageGalaxy::resetAllData() {
    for (s32 idx = 0; idx < mNumScenarios; idx++) {
        mScenarioStorage[idx].resetAllData();
    }
    mKept.clear();
}

void SpinDriverPathStorageGalaxy::updateValue(int scenarioNo, int spinDriverIndex, f32 drawRange) {
    SpinDriverPathStorageScenario* pScenario = getScenarioStorage(scenarioNo);
    if (pScenario != nullptr && spinDriverIndex >= 0 && spinDriverIndex < pScenario->mOneStorage.size()) {
        pScenario->updateValue(spinDriverIndex, drawRange);
    }
}

s32 SpinDriverPathStorageGalaxy::countSavedScenarios() const {
    s32 count = 0;
    for (s32 idx = 0; idx < mNumScenarios; idx++) {
        if (mScenarioStorage[idx].countSaved() != 0) {
            count++;
        }
    }
    return count + static_cast< s32 >(mKept.getCount());
}

// The old chunk's block: u16 name hash, u16 block size, u8 scenario count, u8 pad, then each scenario's block.
bool SpinDriverPathStorageGalaxy::deserialize(const u8* pData, u32 maxBufferSize) {
    if (MR::loadSaveU16(pData + 0) != static_cast< u16 >(MR::getHashCode(mGalaxyName))) {
        return true;
    }

    resetAllData();
    const s32 savedScenarios = pData[4] < mNumScenarios ? pData[4] : mNumScenarios;

    s32 size = 0;
    for (s32 idx = 0; idx < savedScenarios; idx++) {
        const s32 scenarioSize =
            mScenarioStorage[idx].deserialize(pData + size + cGalaxyHeaderSize, maxBufferSize - size - cGalaxyHeaderSize);
        if (scenarioSize == 0) {
            return false;
        }
        size += scenarioSize;
    }
    return true;
}

SpinDriverPathStorage::SpinDriverPathStorage() {
    mGalaxyStorage.init(50);

    for (ScenarioDataIter iter = MR::makeBeginScenarioDataIter(); !iter.isEnd(); iter.goNext()) {
        GalaxyStatusAccessor accessor = iter.makeAccessor();
        mGalaxyStorage.push_back(new SpinDriverPathStorageGalaxy(accessor));
    }
}

void SpinDriverPathStorage::initializeData() {
    for (s32 idx = 0; idx < mGalaxyStorage.size(); idx++) {
        mGalaxyStorage[idx]->resetAllData();
    }
    mKept.clear();
}

// A galaxy or scenario the tables don't have keeps no path (-1: the launch star draws it from the start each time).
s32 SpinDriverPathStorage::setup(const char* pGalaxyName, int scenarioNo, int zoneId, int spinDriverId, f32* pDrawRange) {
    SpinDriverPathStorageGalaxy* pGalaxy = findFromGalaxy(pGalaxyName);
    SpinDriverPathStorageScenario* pScenario = pGalaxy != nullptr ? pGalaxy->getScenarioStorage(scenarioNo) : nullptr;
    if (pScenario == nullptr) {
        *pDrawRange = 0.0f;
        return -1;
    }
    return pScenario->setup(zoneId, spinDriverId, pDrawRange);
}

void SpinDriverPathStorage::updateValue(const char* pGalaxyName, int scenarioNo, int spinDriverIndex, f32 drawRange) {
    SpinDriverPathStorageGalaxy* pGalaxy = findFromGalaxy(pGalaxyName);
    if (pGalaxy != nullptr) {
        pGalaxy->updateValue(scenarioNo, spinDriverIndex, drawRange);
    }
}

u32 SpinDriverPathStorage::makeHeaderHashCode() const {
    return 0x12345679;
}

u32 SpinDriverPathStorage::getSignature() const {
    return 'SPN1';
}

const char* SpinDriverPathStorage::getRecordName() const {
    return "spinDriverPaths";
}

void SpinDriverPathStorage::writeRecord(SaveWriter& rWriter) const {
    u32 galaxies = 0;
    for (s32 idx = 0; idx < mGalaxyStorage.size(); idx++) {
        if (mGalaxyStorage[idx]->countSavedScenarios() != 0) {
            galaxies++;
        }
    }
    rWriter.writeU32(galaxies + mKept.getCount());

    for (s32 idx = 0; idx < mGalaxyStorage.size(); idx++) {
        const SpinDriverPathStorageGalaxy* const pGalaxy = mGalaxyStorage[idx];
        const s32 scenarios = pGalaxy->countSavedScenarios();
        if (scenarios == 0) {
            continue;
        }
        rWriter.writeName(pGalaxy->mGalaxyName);
        rWriter.writeU32(static_cast< u32 >(scenarios));
        for (s32 scenario = 0; scenario < pGalaxy->mNumScenarios; scenario++) {
            const SpinDriverPathStorageScenario& rScenario = pGalaxy->mScenarioStorage[scenario];
            const s32 paths = rScenario.countSaved();
            if (paths == 0) {
                continue;
            }
            rWriter.writeU32(static_cast< u32 >(scenario + 1));
            rWriter.writeU32(static_cast< u32 >(paths));
            for (s32 one = 0; one < rScenario.mOneStorage.size(); one++) {
                const SpinDriverPathStorageOne& rOne = rScenario.mOneStorage[one];
                if (!isKept(rOne.mDrawRange)) {
                    continue;
                }
                rWriter.writeS32(rOne.mZoneId);
                rWriter.writeS32(rOne.mSpinDriverId);
                // Drawn past its end is drawn whole.
                rWriter.writeF32(rOne.mDrawRange < 1.0f ? rOne.mDrawRange : 1.0f);
            }
        }
        pGalaxy->mKept.write(rWriter);
    }
    mKept.write(rWriter);
}

// A galaxy or a scenario this game does not have (a removed mod's) is kept as it is.
ChunkRead SpinDriverPathStorage::readRecord(SaveReader& rReader) {
    bool isUnknown = false;
    const u32 galaxies = rReader.readU32();
    for (u32 galaxy = 0; galaxy < galaxies && !rReader.isOver(); galaxy++) {
        const u8* const pEntry = rReader.getCursor();
        const char* const pName = rReader.readName();
        const u32 scenarios = rReader.readU32();
        if (pName == nullptr) {
            return ChunkRead::Damaged;
        }
        SpinDriverPathStorageGalaxy* const pGalaxy = findFromGalaxy(pName);
        for (u32 scenario = 0; scenario < scenarios && !rReader.isOver(); scenario++) {
            const u8* const pScenarioEntry = rReader.getCursor();
            const u32 scenarioNo = rReader.readU32();
            const u32 paths = rReader.readU32();
            SpinDriverPathStorageScenario* const pScenario =
                pGalaxy != nullptr && scenarioNo <= 0x7FFFFFFFu ? pGalaxy->getScenarioStorage(static_cast< s32 >(scenarioNo)) : nullptr;
            if (pScenario == nullptr) {
                isUnknown = true;
            }
            for (u32 path = 0; path < paths && !rReader.isOver(); path++) {
                SpinDriverPathStorageOne one;
                one.mZoneId = rReader.readS32();
                one.mSpinDriverId = rReader.readS32();
                one.mDrawRange = rReader.readF32();
                // A range this game writes: drawn some way, at most whole (NaN fails both).
                if (!(one.mDrawRange > 0.0f && one.mDrawRange <= 1.0f)) {
                    return ChunkRead::Damaged;
                }
                if (pScenario != nullptr) {
                    pScenario->mOneStorage.push_back(one);
                }
            }
            if (pGalaxy != nullptr && pScenario == nullptr &&
                !pGalaxy->mKept.add(pScenarioEntry, static_cast< u32 >(rReader.getCursor() - pScenarioEntry))) {
                return ChunkRead::Damaged;
            }
        }
        if (pGalaxy == nullptr) {
            isUnknown = true;
            if (!mKept.add(pEntry, static_cast< u32 >(rReader.getCursor() - pEntry))) {
                return ChunkRead::Damaged;
            }
        }
    }
    return isUnknown ? ChunkRead::Unknown : ChunkRead::Ok;
}

ChunkRead SpinDriverPathStorage::deserialize(const u8* pData, u32 maxBufferSize) {
    bool isMissingGalaxy = false;

    if (maxBufferSize == 0) {
        return ChunkRead::Damaged;
    }

    SaveReader stream(pData, maxBufferSize);
    const u8 numEntries = stream.readU8();

    for (s32 idx = 0; idx < numEntries; idx++) {
        // A block's header and its whole size in what is left of the chunk.
        const u32 remaining = maxBufferSize - stream.getPosition();
        if (remaining < cGalaxyHeaderSize) {
            return ChunkRead::Damaged;
        }

        const u8* pBlock = stream.getCursor();
        const u32 blockSize = MR::loadSaveU16(pBlock + 2);
        if (blockSize < cGalaxyHeaderSize || blockSize > remaining) {
            return ChunkRead::Damaged;
        }

        SpinDriverPathStorageGalaxy* pStorage = findFromHashCode(MR::loadSaveU16(pBlock));
        if (pStorage == nullptr) {
            isMissingGalaxy = true;
        } else if (!pStorage->deserialize(pBlock, blockSize)) {
            return ChunkRead::Damaged;
        }
        stream.skip(blockSize);
    }

    return isMissingGalaxy ? ChunkRead::Unknown : ChunkRead::Ok;
}

SpinDriverPathStorageGalaxy* SpinDriverPathStorage::findFromGalaxy(const char* pGalaxyName) {
    for (s32 idx = 0; idx < mGalaxyStorage.size(); idx++) {
        if (MR::isEqualString(mGalaxyStorage[idx]->mGalaxyName, pGalaxyName)) {
            return mGalaxyStorage[idx];
        }
    }
    return nullptr;
}

SpinDriverPathStorageGalaxy* SpinDriverPathStorage::findFromHashCode(u16 galaxyNameHash) {
    for (s32 idx = 0; idx < mGalaxyStorage.size(); idx++) {
        if (static_cast< u16 >(MR::getHashCode(mGalaxyStorage[idx]->mGalaxyName)) == galaxyNameHash) {
            return mGalaxyStorage[idx];
        }
    }
    return nullptr;
}
