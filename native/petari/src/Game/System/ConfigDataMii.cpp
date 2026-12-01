#include "Game/System/ConfigDataMii.hpp"
#include "Game/System/SaveBytes.hpp"
#include "Game/Util/MemoryUtil.hpp"

ConfigDataMii::ConfigDataMii() {
    initializeData();
}

void ConfigDataMii::setMiiOrIconId(const void* pMiiId, const u32* pIconId) {
    if (pMiiId != nullptr) {
        MR::copyMemory(&mMiiId, pMiiId, sizeof(mMiiId));

        mFlag |= Flag_MiiChosen;
        mIconId = IconId_Mii;
    } else {
        MR::fillMemory(&mMiiId, 0, sizeof(mMiiId));

        mIconId = *pIconId;
    }
}

bool ConfigDataMii::getIconId(u32* pIconId) const {
    *pIconId = mIconId;

    return mIconId != IconId_Mii;
}

bool ConfigDataMii::getMiiId(void* pMiiId) const {
    MR::copyMemory(pMiiId, &mMiiId, sizeof(mMiiId));

    return mIconId == IconId_Mii;
}

u32 ConfigDataMii::makeHeaderHashCode() const {
    return 0x2836E9;
}

u32 ConfigDataMii::getSignature() const {
    return 'MII ';
}

const char* ConfigDataMii::getRecordName() const {
    return "mii";
}

// The record: the flag byte, the Mii's id and the icon byte.
void ConfigDataMii::writeRecord(SaveWriter& rWriter) const {
    rWriter.writeU8(mFlag);
    rWriter.write(&mMiiId, sizeof(mMiiId));
    rWriter.writeU8(mIconId);
}

ChunkRead ConfigDataMii::readRecord(SaveReader& rReader) {
    mFlag = rReader.readU8();
    rReader.read(&mMiiId, sizeof(mMiiId));
    mIconId = rReader.readU8();
    return ChunkRead::Ok;
}

ChunkRead ConfigDataMii::deserialize(const u8* pBuffer, u32 size) {
    initializeData();

    SaveReader reader(pBuffer, size);

    reader.read(&mFlag, sizeof(mFlag));
    reader.read(&mMiiId, sizeof(mMiiId));

    if (reader.getAvailable() == 0) {
        if ((mFlag & Flag_UseMii) != 0) {
            mIconId = IconId_Mii;
        }
    } else {
        reader.read(&mIconId, sizeof(mIconId));
    }

    return ChunkRead::Ok;
}

void ConfigDataMii::initializeData() {
    mFlag = 0;
    mIconId = IconId_Mario;

    MR::zeroMemory(&mMiiId, sizeof(mMiiId));
}
