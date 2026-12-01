#pragma once

#include "Game/System/NebulaFrameClock.hpp"

// The bound on one cutscene skip: a skip ends when its cutscene does; this ends one that never does without the
// player. Begun when the skip starts, told of each step of play the skip runs, the wall clock then, and whether the
// cutscene's own clock (its time sheet) moved in that step; true once the skip must end.
class NebulaCutsceneSkipBound {
public:
    // Three minutes of play with no time sheet moving: a scene the stall check cannot see (a boss's own starter, an
    // opening camera) runs that long only when it waits on the player. A sheet that moves is the scene going on, and a
    // sheet that stops is the stall check's, so steps with a moving sheet do not count: the ending runs to its end.
    static constexpr s32 cMaxSteps = NebulaFrameClock::stepsOfSeconds(180);

    void begin(s64 nowNs) {
        mStartNs = nowNs;
        mLastNs = nowNs;
        mSteps = 0;
        mUnpacedSteps = 0;
    }

    // Counted in steps of play, not wall time (P-158): a device that fits fewer extra steps in a frame takes longer to
    // skip the same scene and still reaches its end.
    bool step(s64 nowNs, bool sheetMoved) {
        mLastNs = nowNs;
        mSteps++;
        if (!sheetMoved) {
            mUnpacedSteps++;
        }
        return mUnpacedSteps >= cMaxSteps;
    }

    s32 steps() const { return mSteps; }

    // The game's step, in nanoseconds of wall time.
    static constexpr s64 cStepNs = 1000000000ll / NEBULA_STEPS_PER_SECOND;
    // The skip's unseen steps take this share of a frame's wall time, the rest left to the frame's own work.
    static constexpr s64 cShareNumerator = 1;
    static constexpr s64 cShareDenominator = 2;

    // The wall time the extra steps of one frame may take (P-235): a share of the picture interval (the host's,
    // `pictureNs`), or of the game's step where the host gives none (0: no slot clock, an unlimited rate) or a longer
    // one (a display slower than the step: a frame of the step is still the most a step may take).
    static s64 frameBudgetNs(s64 pictureNs) {
        const s64 frame = pictureNs > 0 && pictureNs < cStepNs ? pictureNs : cStepNs;
        return frame * cShareNumerator / cShareDenominator;
    }

    // Wall time from the start to the last step, for the log.
    f32 wallSeconds() const { return static_cast< f32 >(mLastNs - mStartNs) / 1e9f; }

private:
    s64 mStartNs = 0;
    s64 mLastNs = 0;
    s32 mSteps = 0;
    s32 mUnpacedSteps = 0;
};
