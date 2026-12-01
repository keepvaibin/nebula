#pragma once

#include "Game/System/NebulaFrameClock.hpp"

// A stream's place on the step clock (P-226): from the step it starts, each step it plays (not paused) moves it by the
// stream's rate times its pitch, in samples x steps a second with 16 fraction bits (whole numbers, so every device sums
// the same and a second of samples is exactly a second of steps); a stream that does not loop ends on the step its place
// reaches its end. A stop ends it once its release's steps have passed. The audio follows on its own; nothing the device
// does decides a step.
class StreamClock {
public:
    static const u32 cFractionBits = 16;

    void start(u32 rate, bool loops, u32 endSample) {
        mRate = rate;
        mLoops = loops;
        mEnd = (static_cast< u64 >(endSample) << cFractionBits) * NebulaFrameClock::cStepsPerSecond;
        mPlace = 0;
        mStopSteps = 0;
        mStopping = false;
        mEnded = false;
    }

    // One step played at `pitch` (the pitch sent to the stream's channels).
    void step(f32 pitch) {
        if (mEnded || mStopping) {
            return;
        }
        mPlace += advance(mRate, pitch);
        if (!mLoops && mPlace >= mEnd) {
            mEnded = true;
        }
    }

    // A stop whose release takes `steps` steps (at least one): the stream ends on the step the last of them passes.
    void stop(u32 steps) {
        if (mEnded || mStopping) {
            return;
        }
        mStopping = true;
        mStopSteps = steps != 0 ? steps : 1;
    }

    // A step of the stop's release.
    void stopStep() {
        if (mStopping && !mEnded && --mStopSteps == 0) {
            mEnded = true;
        }
    }

    bool ended() const {
        return mEnded;
    }
    bool stopping() const {
        return mStopping;
    }
    // The samples played by the step clock (the stream's own loop not folded in).
    u64 samples() const {
        return (mPlace >> cFractionBits) / NebulaFrameClock::cStepsPerSecond;
    }
    // The stream's own time played, in whole steps: a step played at pitch 1 is one, exactly.
    u32 playedSteps() const {
        return mRate != 0 ? static_cast< u32 >(mPlace / (static_cast< u64 >(mRate) << cFractionBits)) : 0u;
    }

    // One step's move at `pitch`: rate x pitch with the fraction, a product only, so no compiler fuses it differently on
    // another device.
    static u64 advance(u32 rate, f32 pitch) {
        if (!(pitch > 0.0f)) {
            return 0;
        }
        return static_cast< u64 >(static_cast< f64 >(pitch) * static_cast< f64 >(rate) * static_cast< f64 >(1u << cFractionBits));
    }

    // `ticks` audio ticks (SoundEngine::cTicksPerSecond) as whole steps, rounded up.
    static u32 stepsOfTicks(u32 ticks, u32 ticksPerSecond) {
        return static_cast< u32 >((static_cast< u64 >(ticks) * NebulaFrameClock::cStepsPerSecond + ticksPerSecond - 1) / ticksPerSecond);
    }

private:
    u32 mRate = 0;
    bool mLoops = false;
    u64 mEnd = 0;
    u64 mPlace = 0;
    u32 mStopSteps = 0;
    bool mStopping = false;
    bool mEnded = false;
};
