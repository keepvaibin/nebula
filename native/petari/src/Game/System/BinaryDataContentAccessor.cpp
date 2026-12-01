#include "Game/System/BinaryDataContentAccessor.hpp"
#include "Game/System/SaveBinary.hpp"
#include "Game/Util/HashUtil.hpp"

BinaryDataContentAccessor::BinaryDataContentAccessor(u8* pData) : mData(pData) {
}

s32 BinaryDataContentAccessor::getHeaderSize() const {
    return MR::loadSaveU16(mData + 0) * 4 + 4;
}

s32 BinaryDataContentAccessor::getDataSize() const {
    return MR::loadSaveU16(mData + 2);
}

s32 BinaryDataContentAccessor::getAttributeNum() const {
    return MR::loadSaveU16(mData + 0);
}

void* BinaryDataContentAccessor::getPointer(const char* pAttributeName, u8* pData) const {
    SaveReader inStream(mData, getHeaderSize());
    inStream.skip(4);

    for (s32 idx = 0; idx < getAttributeNum(); idx++) {
        u16 hash = inStream.readU16();
        u16 position = inStream.readU16();
        if (hash == static_cast< u16 >(MR::getHashCode(pAttributeName))) {
            return pData + position;
        }
    }

    return nullptr;
}
