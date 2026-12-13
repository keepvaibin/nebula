#pragma once

#include <nebula_types.h>

// F4: each Star Bit's own phase. Pieces made together (a group, a burst) used to start their spin at the same angle and
// their gettable sparkle at the same step, so a field of them strobed in lockstep. The phase is a hash of where the piece
// comes from (the scene, its placement, its index there), with no clock in it: the same piece has the same phase on
// every run and in a replay. It seeds the spin's starting angle, the sparkle counter's start (0..89) and the sparkle's
// period (90 steps, give or take 10%).
namespace StarPiecePhase {
    // The sparkle's period in steps and its spread either way (10% of 90).
    constexpr s32 cSparklePeriod = 90;
    constexpr s32 cSparkleSpread = 9;
    // The placement of a piece that has none (the director's pool, a bubble's pieces): its index is its turn in the scene.
    constexpr u32 cNoPlacement = 0x504f4f4cu;

    // MurmurHash3's finaliser: every input bit reaches every output bit.
    constexpr u32 mix(u32 h) {
        h ^= h >> 16;
        h *= 0x85ebca6bu;
        h ^= h >> 13;
        h *= 0xc2b2ae35u;
        h ^= h >> 16;
        return h;
    }

    constexpr u32 combine(u32 seed, u32 value) {
        return mix(seed ^ (value + 0x9e3779b9u + (seed << 6) + (seed >> 2)));
    }

    // A name (the stage's) as a number: FNV-1a over its bytes; none is 0.
    constexpr u32 ofText(const char* pText) {
        u32 h = 0x811c9dc5u;
        if (pText == nullptr) {
            return 0;
        }
        for (; *pText != '\0'; pText++) {
            h = (h ^ static_cast< u8 >(*pText)) * 0x01000193u;
        }
        return h;
    }

    constexpr u32 of(u32 scene, u32 placement, u32 index) {
        return combine(combine(mix(scene ^ 0x53504843u), placement), index);
    }

    // 81..99 steps.
    constexpr s32 sparklePeriod(u32 phase) {
        return cSparklePeriod + static_cast< s32 >((phase >> 16) % static_cast< u32 >(2 * cSparkleSpread + 1)) - cSparkleSpread;
    }

    // 0..89: the sparkle counter's value at its first step (taken inside the period).
    constexpr s32 sparkleStart(u32 phase) {
        return static_cast< s32 >(phase % static_cast< u32 >(cSparklePeriod));
    }

    // The spin's starting angle, in 1/65536 turns (0..65535).
    constexpr u32 spinTurn(u32 phase) {
        return mix(phase ^ 0xa511e9b3u) >> 16;
    }
}  // namespace StarPiecePhase
