// SPDX-License-Identifier: GPL-3.0-only
// A stream's end by the step clock (P-226): the step on which a stream that does not loop ends follows from its rate, its
// pitch and its pauses only, so it is the same step on every device whatever its audio buffer and latency; a loop never
// ends; a stop ends after its release's steps (the release the audio thread gives the channels, counted as its envelope
// counts it).
#include "Game/Sound/SoundVoices.hpp"
#include "Game/Sound/StreamClock.hpp"

#include <stdio.h>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    // Steps until `rClock` ends, at `pitch`, pausing `pauseSteps` steps after `pauseAt` (no step while paused); 0 when it
    // has not ended in `limit` steps.
    u32 endStep(StreamClock& rClock, f32 pitch, u32 limit, u32 pauseAt = 0, u32 pauseSteps = 0) {
        for (u32 step = 1; step <= limit; step++) {
            const bool paused = pauseSteps != 0 && step > pauseAt && step <= pauseAt + pauseSteps;
            if (!paused) {
                rClock.step(pitch);
            }
            if (rClock.ended()) {
                return step;
            }
        }
        return 0;
    }

    void endsBySteps() {
        const u32 second = NebulaFrameClock::cStepsPerSecond;
        StreamClock clock;
        // Three seconds of 32 kHz samples: the step that plays the last of them, exactly.
        clock.start(32000, false, 3 * 32000);
        expect(endStep(clock, 1.0f, 10 * second) == 3 * second, "three seconds of samples end on the step three seconds in");
        expect(clock.samples() == 3 * 32000, "the place is the samples played");

        // At 48 kHz and at 22050 Hz (not a whole number of samples a step): the first step at or past the end.
        clock.start(48000, false, 48000 * 2 + 1);
        expect(endStep(clock, 1.0f, 10 * second) == 2 * second + 1, "one sample past two seconds ends a step later");
        clock.start(22050, false, 22050);
        expect(endStep(clock, 1.0f, 10 * second) == second, "a second at 22050 Hz ends on the second's step");

        // Pitch: twice as fast ends in half the steps; a pitch of 0 never moves it.
        clock.start(32000, false, 4 * 32000);
        expect(endStep(clock, 2.0f, 10 * second) == 2 * second, "pitch 2 ends in half the steps");
        clock.start(32000, false, 32000);
        expect(endStep(clock, 0.0f, 10 * second) == 0, "pitch 0 holds the place");

        // A pause holds it: the end comes as many steps later as it was paused.
        clock.start(32000, false, 2 * 32000);
        expect(endStep(clock, 1.0f, 10 * second, 30, 45) == 2 * second + 45, "a pause of 45 steps ends it 45 steps later");

        // A loop never ends by itself.
        clock.start(32000, true, 32000);
        expect(endStep(clock, 1.0f, 10 * second) == 0, "a loop does not end");
        expect(clock.samples() == 10 * 32000, "a loop's place goes on past its end");
    }

    // The stream's own time in steps (P-206): a step at pitch 1 is one; at pitch 2 two; a pause holds it.
    void playedSteps() {
        StreamClock clock;
        clock.start(32000, true, 32000);
        for (u32 i = 0; i < 90; i++) {
            clock.step(1.0f);
        }
        expect(clock.playedSteps() == 90, "90 steps at pitch 1 are 90 of the music's");
        clock.start(22050, true, 22050);
        for (u32 i = 0; i < 1000; i++) {
            clock.step(1.0f);
        }
        expect(clock.playedSteps() == 1000, "at 22050 Hz too, exactly");
        clock.start(48000, true, 48000);
        for (u32 i = 0; i < 30; i++) {
            clock.step(2.0f);
        }
        expect(clock.playedSteps() == 60, "pitch 2: two of the music's steps a step");
        clock.start(32000, true, 32000);
        for (u32 i = 0; i < 10; i++) {
            clock.step(1.0f);
        }
        clock.stop(3);
        clock.step(1.0f);
        expect(clock.playedSteps() == 10, "a stopping stream's time stays");
        StreamClock none;
        none.start(0, true, 0);
        none.step(1.0f);
        expect(none.playedSteps() == 0, "no rate: no time");
    }

    void stops() {
        // The stop the audio thread gives a stream (directRelease 10 on an envelope of rate 1): the envelope moves 1.5 a
        // tick, so 7 ticks (10 / 1.5 rounded up), which at 400 ticks and 60 steps a second is 2 steps.
        expect(Oscillator::directReleaseTicks(10, 1.0f) == 7, "a release of 10 takes 7 ticks");
        expect(Oscillator::directReleaseTicks(9, 1.0f) == 6, "a release of 9 takes 6 ticks");
        expect(Oscillator::directReleaseTicks(10, 2.0f) == 4, "at twice the rate, 4");
        expect(StreamClock::stepsOfTicks(7, 400) == 2, "7 ticks of 400 a second are 2 steps of 60");
        expect(StreamClock::stepsOfTicks(400, 400) == NebulaFrameClock::cStepsPerSecond, "a second of ticks is a second of steps");

        StreamClock clock;
        clock.start(32000, true, 32000);
        clock.step(1.0f);
        clock.stop(2);
        clock.step(1.0f);
        expect(clock.stopping() && !clock.ended(), "a stopping stream does not end at once");
        expect(clock.samples() == 32000 / NebulaFrameClock::cStepsPerSecond, "a stopping stream's place stays");
        clock.stopStep();
        expect(!clock.ended(), "one step of two");
        clock.stopStep();
        expect(clock.ended(), "it ends on the stop's last step");
        clock.stop(5);
        expect(clock.ended(), "an ended stream is not stopped again");

        clock.start(32000, false, 32000);
        clock.stop(0);
        clock.stopStep();
        expect(clock.ended(), "a stop of no steps still takes the next step");
    }
}  // namespace

int main() {
    endsBySteps();
    playedSteps();
    stops();
    if (sFailures != 0) {
        printf("%d failed\n", sFailures);
        return 1;
    }
    printf("stream clock: pass\n");
    return 0;
}
