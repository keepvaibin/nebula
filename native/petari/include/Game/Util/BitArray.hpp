#pragma once

#include <NebulaGpu.h>
#include <nebula_math.h>

namespace MR {
    class BitArray {
    public:
        BitArray(int bitNum);

        // A bit past the array reads off.
        bool isOn(int bitIdx) const;
        // A bit past the array set on grows it (P-192: it was dropped in silence); a negative index is refused.
        void set(int bitIdx, bool isOn);

        // In bits.
        int size() const {
            return mArraySize;
        }

    private:
        // Room for `bitNum` bits at least, the bits held kept, the rest off.
        void grow(int bitNum);

        u8* mArray;
        s32 mArraySize;
    };
};  // namespace MR
