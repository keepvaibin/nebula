#include "Game/System/StarPieceAlmsStorage.hpp"
#include "Game/System/NebulaMods.hpp"
#include "Game/System/SaveBinary.hpp"
#include "Game/Util/HashUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/MemoryUtil.hpp"

namespace {
    const u32 sMaxValueArray[] = {32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 400, 400, 600, 1200, 1600, 1000, 800, 32767};

    // The game's sixteen, and past them the slots mods add.
    s32 valueCount() {
        const s32 count = 8 + NebulaMods::hungryLumaSlots();
        return count > 16 ? count : 16;
    }
};  // namespace

StarPieceAlmsStorage::StarPieceAlmsStorage() : mValueArray(nullptr), mValueNum(valueCount()) {
    mValueArray = new u16[mValueNum]();
}

s32 StarPieceAlmsStorage::getValue(int idx) const {
    if (idx < 0 || idx >= mValueNum) {
        return 0;
    }

    return mValueArray[idx];
}

s32 StarPieceAlmsStorage::getMaxValue(int idx) const {
    const s32 price = idx >= 8 ? NebulaMods::hungryLumaPrice(idx - 8) : -1;
    return price >= 0 ? price : idx < 16 ? static_cast< s32 >(::sMaxValueArray[idx]) : 32767;
}

void StarPieceAlmsStorage::addValue(int idx, int add) {
    if (idx < 0 || idx >= mValueNum) {
        return;
    }

    s32 value = mValueArray[idx];
    s32 maxValue = getMaxValue(idx);

    mValueArray[idx] = MR::clamp(value + add, 0, maxValue);
}

u32 StarPieceAlmsStorage::makeHeaderHashCode() const {
    return MR::getHashCode("StarPieceAlmsStorage") << 5;
}

u32 StarPieceAlmsStorage::getSignature() const {
    return 'PCE1';
}

const char* StarPieceAlmsStorage::getRecordName() const {
    return "starPieceAlms";
}

// The record: the slot count, then each slot's star bits given (u32 each): the game's sixteen and the ones mods add.
void StarPieceAlmsStorage::writeRecord(SaveWriter& rWriter) const {
    rWriter.writeU32(static_cast< u32 >(mValueNum) + mKept.getCount());
    for (s32 idx = 0; idx < mValueNum; idx++) {
        rWriter.writeU32(mValueArray[idx]);
    }
    mKept.write(rWriter);
}

// A slot past this game's (a removed mod's) is kept as it is.
ChunkRead StarPieceAlmsStorage::readRecord(SaveReader& rReader) {
    const u32 count = rReader.readU32();
    if (count > static_cast< u32 >(rReader.getAvailable()) / sizeof(u32)) {
        return ChunkRead::Damaged;
    }
    for (u32 idx = 0; idx < count; idx++) {
        const u32 value = rReader.readU32();
        if (value > 0xFFFF) {
            return ChunkRead::Damaged;
        }
        if (idx < static_cast< u32 >(mValueNum)) {
            mValueArray[idx] = static_cast< u16 >(value);
        } else if (!mKept.add(rReader.getCursor() - sizeof(u32), sizeof(u32))) {
            return ChunkRead::Damaged;
        }
    }
    return count > static_cast< u32 >(mValueNum) ? ChunkRead::Unknown : ChunkRead::Ok;
}

ChunkRead StarPieceAlmsStorage::deserialize(const u8* pData, u32 dataSize) {
    if (dataSize < 16 * sizeof(u16)) {
        return ChunkRead::Damaged;
    }

    for (s32 idx = 0; idx < mValueNum && (idx + 1) * sizeof(u16) <= dataSize; idx++) {
        mValueArray[idx] = MR::loadSaveU16(pData + idx * sizeof(u16));
    }
    return ChunkRead::Ok;
}

void StarPieceAlmsStorage::initializeData() {
    for (s32 idx = 0; idx < mValueNum; idx++) {
        mValueArray[idx] = 0;
    }
    mKept.clear();
}
