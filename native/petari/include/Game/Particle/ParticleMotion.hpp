#pragma once

#include <nebula_geometry.hpp>

// What a particle shows between two game frames: what it drew this game frame and the one before, and what stands for the
// one before where there is none (its first). Nothing of the drawing here (native/tests/particle_motion_tests.cpp).

// A shape's values as its kind reads them (NebulaParticleShape a, b, c).
struct ParticleShapeValues {
    f32 mA[3];
    f32 mB[3];
    f32 mC[3];
};

// What a particle drew in a game frame: up to four places (its own, or a stripe's corners), its shape's values, colours,
// the coordinates' animation frame and the image (a place in the resource's texture list; -1 the material's).
struct ParticleDrawn {
    f32 mPlaces[12];
    ParticleShapeValues mValues;
    u32 mPrm;
    u32 mEnv;
    f32 mFrame;
    s32 mImage;
};

namespace ParticleMotion {
    // A move beyond this in one game frame is a jump, not motion: nothing draws the way between.
    const f32 cJumpSquared = 2000.0f * 2000.0f;

    inline bool jumped(const f32* pFrom, const f32* pTo) {
        const f32 dx = pTo[0] - pFrom[0];
        const f32 dy = pTo[1] - pFrom[1];
        const f32 dz = pTo[2] - pFrom[2];
        return !(dx * dx + dy * dy + dz * dz <= cJumpSquared);
    }

    // Where a particle with no game frame before was one: back along the move its first step made (its velocity in its
    // emitter's scale), so it leaves its birthplace at once instead of standing a whole game frame at its second place.
    inline void placeBefore(f32* pBefore, const f32* pNow, const f32* pVelocity, const f32* pScale) {
        for (u32 c = 0; c < 3; c++) {
            pBefore[c] = pNow[c] - pVelocity[c] * pScale[c];
        }
        if (jumped(pBefore, pNow)) {
            for (u32 c = 0; c < 3; c++) {
                pBefore[c] = pNow[c];
            }
        }
    }

    // The coordinates' animation frame before a first one: no animation runs before its start.
    inline f32 frameBefore(f32 frame) {
        return frame >= 1.0f ? frame - 1.0f : 0.0f;
    }

    // The order of `count` draws by their depths, farthest first; equal depths keep the order they came in. `pOrder`
    // gets each place's number; `pSpare` is as long.
    inline void farthestFirst(const f32* pDepths, u32 count, u32* pOrder, u32* pSpare) {
        for (u32 i = 0; i < count; i++) {
            pOrder[i] = i;
        }
        u32* pFrom = pOrder;
        u32* pTo = pSpare;
        for (u32 run = 1; run < count; run *= 2) {
            for (u32 first = 0; first < count; first += run * 2) {
                const u32 middle = first + run < count ? first + run : count;
                const u32 end = middle + run < count ? middle + run : count;
                u32 a = first;
                u32 b = middle;
                for (u32 at = first; at < end; at++) {
                    const bool takeB = a >= middle || (b < end && pDepths[pFrom[b]] > pDepths[pFrom[a]]);
                    pTo[at] = takeB ? pFrom[b++] : pFrom[a++];
                }
            }
            u32* const pSwap = pFrom;
            pFrom = pTo;
            pTo = pSwap;
        }
        if (pFrom != pOrder) {
            for (u32 i = 0; i < count; i++) {
                pOrder[i] = pFrom[i];
            }
        }
    }
}  // namespace ParticleMotion
