#pragma once

#include "Game/System/NebulaFrameClock.hpp"

// A movie's cues (subtitle lines, rumbles) by the frames its place passed (P-203). Each step takes the frame at the
// movie's place (MovieStream::pickFrameAtPosition, in the step) and the cues that start in (from, to] fire, so a frame
// passed over by a late step still fires its cue, and once. A frame before the last is the movie started over.
class MovieCueFrames {
public:
    MovieCueFrames() : mLast(-1) {}

    void reset() {
        mLast = -1;
    }

    // The frames passed up to `frame` (below 0: no frame yet): from *pFrom (exclusive) to *pTo. False when none passed.
    bool advance(s32 frame, s32* pFrom, s32* pTo) {
        if (frame < 0) {
            return false;
        }
        if (frame < mLast) {
            mLast = -1;
        }
        if (frame == mLast) {
            return false;
        }
        *pFrom = mLast;
        *pTo = frame;
        mLast = frame;
        return true;
    }

    // Whether a cue starting at `start` fires for the frames from `from` (exclusive) to `to`.
    static bool passes(s32 from, s32 to, s32 start) {
        return from < start && start <= to;
    }

private:
    s32 mLast;
};
