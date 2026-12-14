#include "Game/Util/BlueNoise.hpp"
#include <nebula_geometry.hpp>

namespace {
    // The kernel's falloff: exp(-d^2 / (2 sigma^2)) for sigma 1.5, per unit of squared distance.
    const f32 cFalloff = 0.8007374f;

    struct Field {
        u32 mSize;
        u32 mMask;
        u32 mCount;
        const f32* mKernel;  // by squared toroidal distance on each axis: mKernel[dy * size + dx]
        f32* mEnergy;
        u8* mOn;

        // The energy every texel takes from the texel `at` turned on (+1) or off (-1).
        void spread(u32 at, f32 sign) {
            const u32 ax = at & mMask;
            const u32 ay = at / mSize;
            for (u32 y = 0; y < mSize; y++) {
                const u32 dy = (y - ay) & mMask;
                const f32* pRow = mKernel + dy * mSize;
                f32* pEnergy = mEnergy + y * mSize;
                for (u32 x = 0; x < mSize; x++) {
                    pEnergy[x] += sign * pRow[(x - ax) & mMask];
                }
            }
        }

        void set(u32 at, bool on) {
            mOn[at] = on ? 1 : 0;
            spread(at, on ? 1.0f : -1.0f);
        }

        // The tightest cluster: the texel on with the most energy. The largest void: the texel off with the least.
        u32 tightest() const {
            u32 best = mCount;
            for (u32 i = 0; i < mCount; i++) {
                if (mOn[i] != 0 && (best == mCount || mEnergy[i] > mEnergy[best])) {
                    best = i;
                }
            }
            return best;
        }
        u32 largestVoid() const {
            u32 best = mCount;
            for (u32 i = 0; i < mCount; i++) {
                if (mOn[i] == 0 && (best == mCount || mEnergy[i] < mEnergy[best])) {
                    best = i;
                }
            }
            return best;
        }
    };
}  // namespace

namespace BlueNoise {
    u32 workFloats(u32 size) {
        // The kernel, two energies, and two patterns of bytes (as floats' room).
        const u32 count = size * size;
        return count * 3 + (count * 2 + 3) / 4;
    }

    void ranks(u16* pRanks, u32 size, u32 seed, f32* pWork) {
        const u32 count = size * size;
        f32* pKernel = pWork;
        f32* pEnergy = pWork + count;
        f32* pStart = pWork + count * 2;
        u8* pOn = reinterpret_cast< u8* >(pWork + count * 3);
        u8* pStartOn = pOn + count;

        // The kernel by toroidal offset, separable: the falloff to the power of each axis's squared distance, by
        // multiplying (the second half of the energy room holds the one axis's values until the kernel is made).
        const u32 half = size / 2;
        f32* pAxis = pEnergy;
        for (u32 d = 0; d <= half; d++) {
            f32 value = 1.0f;
            for (u32 k = 0; k < d * d; k++) {
                value *= cFalloff;
            }
            pAxis[d] = value;
        }
        for (u32 dy = 0; dy < size; dy++) {
            const u32 ny = dy <= half ? dy : size - dy;
            for (u32 dx = 0; dx < size; dx++) {
                const u32 nx = dx <= half ? dx : size - dx;
                pKernel[dy * size + dx] = pAxis[nx] * pAxis[ny];
            }
        }

        Field field = {size, size - 1, count, pKernel, pEnergy, pOn};
        for (u32 i = 0; i < count; i++) {
            pEnergy[i] = 0.0f;
            pOn[i] = 0;
        }

        // The first pattern: a tenth of the texels on at random, then the tightest cluster moved into the largest void
        // until the texel taken out is the one put back.
        FastRandom random(seed);
        const u32 first = count / 10 > 0 ? count / 10 : 1;
        for (u32 placed = 0; placed < first;) {
            const u32 at = random.getRand(count);
            if (pOn[at] == 0) {
                field.set(at, true);
                placed++;
            }
        }
        for (u32 moves = 0; moves < count * 4; moves++) {
            const u32 cluster = field.tightest();
            field.set(cluster, false);
            const u32 hole = field.largestVoid();
            field.set(hole, true);
            if (hole == cluster) {
                break;
            }
        }
        for (u32 i = 0; i < count; i++) {
            pStart[i] = pEnergy[i];
            pStartOn[i] = pOn[i];
        }

        // Down from the first pattern: each tightest cluster taken out takes the highest rank still free under it.
        for (u32 rank = first; rank-- > 0;) {
            const u32 cluster = field.tightest();
            field.set(cluster, false);
            pRanks[cluster] = static_cast< u16 >(rank);
        }
        // Up from it: each largest void filled takes the next rank.
        for (u32 i = 0; i < count; i++) {
            pEnergy[i] = pStart[i];
            pOn[i] = pStartOn[i];
        }
        for (u32 rank = first; rank < count; rank++) {
            const u32 hole = field.largestVoid();
            field.set(hole, true);
            pRanks[hole] = static_cast< u16 >(rank);
        }
    }
}  // namespace BlueNoise
