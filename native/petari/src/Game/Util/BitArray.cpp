#include "Game/Util/BitArray.hpp"
#include "Game/System/NebulaArena.hpp"
#include <cstring>

namespace MR {
    BitArray::BitArray(int bitNum) : mArray(new u8[(bitNum + 7) / 8]()), mArraySize(bitNum) {
    }

    // A bit past the array (a flag a mod added after the array was made) reads off.
    bool BitArray::isOn(int bitIdx) const {
        if (static_cast< u32 >(bitIdx) >= static_cast< u32 >(mArraySize)) {
            return false;
        }

        return (mArray[bitIdx / 8] & (1 << (bitIdx & 7))) != 0;
    }

    void BitArray::set(int bitIdx, bool isOn) {
        if (bitIdx < 0) {
            NEBULA_PANIC("BitArray: bit %d set", bitIdx);
        }
        if (bitIdx >= mArraySize) {
            // Off already.
            if (!isOn) {
                return;
            }
            grow(bitIdx + 1);
        }

        const u8 mask = static_cast< u8 >(1 << (bitIdx & 7));

        if (isOn) {
            mArray[bitIdx / 8] |= mask;
        } else {
            mArray[bitIdx / 8] &= static_cast< u8 >(~mask);
        }
    }
    void BitArray::grow(int bitNum) {
        const int oldBytes = (mArraySize + 7) / 8;
        const int bits = bitNum > 2 * mArraySize ? bitNum : 2 * mArraySize;
        const int bytes = (bits + 7) / 8;
        // In the array's own arena (the current one for an array outside them all), as it was made.
        u8* pArray = new (NebulaArena::findFromRoot(this), 1) u8[bytes];
        memcpy(pArray, mArray, static_cast< size_t >(oldBytes));
        memset(pArray + oldBytes, 0, static_cast< size_t >(bytes - oldBytes));
        delete[] mArray;
        mArray = pArray;
        mArraySize = bits;
    }
};  // namespace MR
