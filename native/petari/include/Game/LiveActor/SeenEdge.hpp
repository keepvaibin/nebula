#pragma once

#include "Game/LiveActor/ClippingJudge.hpp"
#include "Game/Util/LiveActorUtil.hpp"

/// @brief Leaving and coming into sight, for a rule whose only trigger was startClipped or endClipped (G5.2): with G5's
/// switch on the holder clips nothing, so the actor's own step asks MR::isSeen and acts on its change. With the switch off
/// it never fires, and startClipped and endClipped stay the triggers. An actor that did not run the step before (dead, or
/// held) starts again as seen, as an actor that appears is not clipped.
struct SeenEdge {
    SeenEdge() : mStep(0), mSeen(true) {
    }

    // -1: it left sight this step; 1: it came into sight; 0: neither, a second ask in a step, or the switch off.
    s32 update(const LiveActor* pActor) {
        const ClippingJudge* const pJudge = MR::getClippingJudge();
        if (!pJudge->isRunAll()) {
            return 0;
        }

        const u32 step = pJudge->getStep();
        if (step == mStep) {
            return 0;
        }
        if (step != mStep + 1) {
            mSeen = true;
        }
        mStep = step;

        const bool seen = MR::isSeen(pActor);
        const s32 edge = seen == mSeen ? 0 : (seen ? 1 : -1);
        mSeen = seen;
        return edge;
    }

    u32 mStep;  // the judge's step it was last asked in
    bool mSeen;
};
