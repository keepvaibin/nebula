#pragma once

#include "Game/Effect/MultiEmitter.hpp"
#include "Game/Util/EffectUtil.hpp"
#include <nebula_types.h>

class LiveActor;

// The twinkle of a Star Bit that can be collected (the effect GetAble): a small glint that comes in softly, holds for a
// moment and goes. The effect's one particle was at its full size and alpha on its first step and gone after six, five
// times as wide as the Star Bit, which showed as a flash.
namespace StarPieceTwinkle {
    // The most of the effect's own size: what a near piece asks for is smaller (one size on the screen at any distance),
    // and a far piece's twinkle shrinks with the piece.
    constexpr f32 cScaleMost = 0.9f;
    // Its steps, from the first to the last.
    constexpr s16 cLife = 17;
    // The share of them it comes in over.
    constexpr f32 cEaseIn = 0.28f;

    // The scale given for the one asked: a piece too far to have a size on the screen asks for no end of it.
    constexpr f32 scale(f32 asked) {
        return asked < cScaleMost ? asked : cScaleMost;
    }

    // One twinkle of the piece at `asked` of the effect's own size.
    inline MultiEmitter* emit(LiveActor* pPiece, f32 asked) {
        MultiEmitter* const pTwinkle = MR::emitEffectWithScale(pPiece, "GetAble", scale(asked), -1);
        pTwinkle->setLifeTime(cLife, -1);
        pTwinkle->setEaseIn(cEaseIn, -1);
        return pTwinkle;
    }
}  // namespace StarPieceTwinkle
