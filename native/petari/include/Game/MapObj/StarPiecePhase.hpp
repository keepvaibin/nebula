#pragma once

#include <nebula_types.h>

// F4: each Star Bit's own phase. Pieces made together (a group, a burst) used to start their spin at the same angle and
// their gettable sparkle at the same step, so a field of them strobed in lockstep. The phase is a hash of where the piece
// comes from (the scene, its placement, its index there), with no clock in it: the same piece has the same phase on
// every run and in a replay. It seeds the spin's starting angle and speed, the sparkle counter's start (0..149)
// and the sparkle's period (150 steps, give or take 14%).
namespace StarPiecePhase {
    // The sparkle's period in steps and its spread either way: each piece twinkles every 2.2 to 2.9 seconds. It was every 90
    // steps, give or take 9: a field of pieces never rested.
    constexpr s32 cSparklePeriod = 150;
    constexpr s32 cSparkleSpread = 21;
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

    // 129..171 steps.
    constexpr s32 sparklePeriod(u32 phase) {
        return cSparklePeriod + static_cast< s32 >((phase >> 16) % static_cast< u32 >(2 * cSparkleSpread + 1)) - cSparkleSpread;
    }

    // 0..149: the sparkle counter's value at its first step (taken inside the period).
    constexpr s32 sparkleStart(u32 phase) {
        return static_cast< s32 >(phase % static_cast< u32 >(cSparklePeriod));
    }

    // The spin's starting angle, in 1/65536 turns (0..65535).
    constexpr u32 spinTurn(u32 phase) {
        return mix(phase ^ 0xa511e9b3u) >> 16;
    }

    // E2E P1-10: the console spun every piece 15 degrees a step, 2.5 turns a second at the 60 Hz tick, which the owner
    // found too fast. Each piece now spins at 50% to 70% of that, its own share from its phase: 1.25 to 1.75 turns a
    // second, never two neighbours in step. The share in 1/4096 (2048..2867): exact integers, the same on every build.
    constexpr u32 cSpinShareLeast = 2048;
    constexpr u32 cSpinShareMost = 2867;
    constexpr u32 spinShare(u32 phase) {
        return cSpinShareLeast + mix(phase ^ 0x7e3a52c1u) % (cSpinShareMost - cSpinShareLeast + 1);
    }

    // Degrees a step for a piece whose console speed was `console`.
    constexpr f32 spinSpeed(u32 phase, f32 console) {
        return console * static_cast< f32 >(spinShare(phase)) / 4096.0f;
    }
}  // namespace StarPiecePhase
