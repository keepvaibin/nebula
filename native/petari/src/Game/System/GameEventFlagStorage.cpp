#include "Game/System/GameEventFlagStorage.hpp"
#include "Game/System/GameEventFlag.hpp"
#include "Game/System/GameEventFlagTable.hpp"
#include "Game/Util/BitArray.hpp"
#include "Game/Util/HashUtil.hpp"
#include "Game/System/SaveBytes.hpp"

GameEventFlagStorage::GameEventFlagStorage() : mFlagBitArray(nullptr) {
    mFlagBitArray = new MR::BitArray(GameEventFlagTable::getTableSize());
}

void GameEventFlagStorage::set(const GameEventFlag* pFlag, bool isOn) {
    mFlagBitArray->set(GameEventFlagTable::getIndex(pFlag), isOn);
}

bool GameEventFlagStorage::isOn(const GameEventFlag* pFlag) const {
    return mFlagBitArray->isOn(GameEventFlagTable::getIndex(pFlag));
}

u32 GameEventFlagStorage::getSignature() const {
    return 'FLG1';
}

const char* GameEventFlagStorage::getRecordName() const {
    return "eventFlags";
}

// The count, then each saved flag (mSaveFlag bit 0 clear) by name (SaveWriter::writeName) and its state, a byte 0 or 1.
void GameEventFlagStorage::writeRecord(SaveWriter& rWriter) const {
    u32 count = 0;
    for (GameEventFlagIter iter = GameEventFlagTable::getBeginIter(); !iter.isEnd(); iter.goNext()) {
        if ((iter.getFlag()->mSaveFlag & 0x1) == 0) {
            count++;
        }
    }
    rWriter.writeU32(count + mKept.getCount());

    for (GameEventFlagIter iter = GameEventFlagTable::getBeginIter(); !iter.isEnd(); iter.goNext()) {
        if ((iter.getFlag()->mSaveFlag & 0x1) != 0) {
            continue;
        }
        rWriter.writeName(iter.getFlag()->mName);
        rWriter.writeU8(isOn(iter.getFlag()) ? 1 : 0);
    }
    mKept.write(rWriter);
}

// A name this game has no saved flag of (a removed mod's galaxy) is kept as it is.
ChunkRead GameEventFlagStorage::readRecord(SaveReader& rReader) {
    bool isUnknown = false;
    const u32 count = rReader.readU32();
    for (u32 i = 0; i < count && !rReader.isOver(); i++) {
        const u8* const pEntry = rReader.getCursor();
        const char* const pName = rReader.readName();
        const u8 state = rReader.readU8();
        if (pName == nullptr || state > 1) {
            return ChunkRead::Damaged;
        }
        const GameEventFlag* const pFlag = GameEventFlagTable::findFlag(pName);
        if (pFlag != nullptr && (pFlag->mSaveFlag & 0x1) == 0) {
            set(pFlag, state != 0);
        } else {
            isUnknown = true;
            if (!mKept.add(pEntry, static_cast< u32 >(rReader.getCursor() - pEntry))) {
                return ChunkRead::Damaged;
            }
        }
    }
    return isUnknown ? ChunkRead::Unknown : ChunkRead::Ok;
}

ChunkRead GameEventFlagStorage::deserialize(const u8* pData, u32 size) {
    if (size % sizeof(u16) != 0) {
        return ChunkRead::Damaged;
    }

    bool isUnknown = false;
    SaveReader stream(pData, size);
    const s32 num = static_cast< s32 >(size) / static_cast< s32 >(sizeof(u16));

    // The old chunk: each u16 the flag's save hash in the low 15 bits, on in the top bit.
    for (s32 i = 0; i < num; i++) {
        u16 data;
        stream.read(&data, sizeof(data));

        const s32 index = GameEventFlagTable::getIndexFromHashCode(data & 0x7FFF);
        if (index >= 0) {
            mFlagBitArray->set(index, (data & 0x8000) != 0);
        } else {
            isUnknown = true;
        }
    }

    return isUnknown ? ChunkRead::Unknown : ChunkRead::Ok;
}

void GameEventFlagStorage::initializeData() {
    for (s32 i = 0; i < mFlagBitArray->size(); i++) {
        mFlagBitArray->set(i, false);
    }
    mKept.clear();
}

u32 GameEventFlagStorage::makeHeaderHashCode() const {
    return MR::getHashCode("2bytes/flag");
}
