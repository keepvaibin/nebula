#pragma once

#include "Game/System/SaveBytes.hpp"

// The entries of a record that name content this game does not have now (a removed mod's galaxy, say), as the bytes they were read as. The
// record's writer puts them back after its own, so they are there again when the content is (services/mods.md: turning a mod off removes
// nothing). An entry ends only with its file's reset, the mod's FORGET, or its content's return.
class SaveKept {
public:
    SaveKept() : mData(nullptr), mSize(0), mRoom(0), mCount(0) {
    }
    ~SaveKept() {
        delete[] mData;
    }
    SaveKept(const SaveKept&) = delete;
    SaveKept& operator=(const SaveKept&) = delete;

    void clear() {
        mSize = 0;
        mCount = 0;
    }
    u32 getCount() const {
        return mCount;
    }

    // One entry. False: no memory for it, so the file it is read from must not be written over.
    bool add(const u8* pEntry, u32 size) {
        const u32 needed = mSize + sizeof(u32) + size;
        if (needed > mRoom) {
            const u32 room = needed > mRoom * 2 ? needed : mRoom * 2;
            u8* const pData = new u8[room];
            if (pData == nullptr) {
                return false;
            }
            if (mSize != 0) {
                __builtin_memcpy(pData, mData, mSize);
            }
            delete[] mData;
            mData = pData;
            mRoom = room;
        }
        __builtin_memcpy(mData + mSize, &size, sizeof(u32));
        __builtin_memcpy(mData + mSize + sizeof(u32), pEntry, size);
        mSize = needed;
        mCount++;
        return true;
    }

    // The entry at *pAt (0: the first), *pAt then the next one's; null past the last.
    const u8* next(u32* pAt, u32* pSize) const {
        if (*pAt >= mSize) {
            return nullptr;
        }
        __builtin_memcpy(pSize, mData + *pAt, sizeof(u32));
        const u8* const pEntry = mData + *pAt + sizeof(u32);
        *pAt += sizeof(u32) + *pSize;
        return pEntry;
    }

    void write(SaveWriter& rWriter) const {
        u32 size;
        for (u32 at = 0; const u8* const pEntry = next(&at, &size);) {
            rWriter.write(pEntry, static_cast< s32 >(size));
        }
    }

    // The entries that begin with the name pName (SaveWriter::writeName) go. Whether there was one.
    bool removeNamed(const char* pName) {
        u32 kept = 0;
        bool found = false;
        u32 size;
        for (u32 at = 0; const u8* const pEntry = next(&at, &size);) {
            SaveReader reader(pEntry, static_cast< s32 >(size));
            const char* const pHas = reader.readName();
            if (pHas != nullptr && __builtin_strcmp(pHas, pName) == 0) {
                found = true;
                mCount--;
                continue;
            }
            const u32 whole = sizeof(u32) + size;
            __builtin_memmove(mData + kept, pEntry - sizeof(u32), whole);
            kept += whole;
        }
        mSize = kept;
        return found;
    }

private:
    u8* mData;
    u32 mSize;
    u32 mRoom;
    u32 mCount;
};
