#pragma once

#include "Game/Util/MemoryUtil.hpp"
#include "Game/System/SaveBytes.hpp"

// The console's galaxy chunk's header (u16 attribute count, u16 record size, then each attribute's u16 name hash and
// u16 offset in the record): read only to convert an old file (GameDataAllGalaxyStorage::deserialize).
class BinaryDataContentAccessor {
public:
    BinaryDataContentAccessor(u8* pData);

    s32 getHeaderSize() const;
    s32 getDataSize() const;
    s32 getAttributeNum() const;
    void* getPointer(const char* pAttributeName, u8* pData) const;

    u8* mData;
};
