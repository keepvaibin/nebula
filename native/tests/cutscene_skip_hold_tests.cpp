// SPDX-License-Identifier: GPL-3.0-only
// Hold-A cutscene and dialogue skip state machine (Game/System/NebulaCutsceneSkipHold.hpp).
#include "Game/System/NebulaCutsceneSkipHold.hpp"

#include <stdio.h>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }
}  // namespace

int main() {
    const s64 kSec = NebulaCutsceneSkipHold::cDefaultHoldNs;

    // 1. Hold from before cutscene does not count until released and pressed again.
    {
        NebulaCutsceneSkipHold hold;
        s64 t = 1000000000ll;
        expect(hold.update(NebulaCutsceneSkipHold::Kind_None, true, false, t) == NebulaCutsceneSkipHold::Action_None,
               "none while A held before cutscene");
        t += kSec / 2;
        expect(hold.update(NebulaCutsceneSkipHold::Kind_Demo, true, false, t) == NebulaCutsceneSkipHold::Action_None,
               "entering demo with A already held requires release");
        t += kSec * 2;
        expect(hold.update(NebulaCutsceneSkipHold::Kind_Demo, true, false, t) == NebulaCutsceneSkipHold::Action_None,
               "still blocked while A stays held");
        expect(hold.rawProgress() == 0.0f, "progress stays 0 before release");

        // Release and press anew.
        t += 16000000ll;
        hold.update(NebulaCutsceneSkipHold::Kind_Demo, false, false, t);
        t += 16000000ll;
        expect(hold.update(NebulaCutsceneSkipHold::Kind_Demo, true, false, t) == NebulaCutsceneSkipHold::Action_None,
               "new hold starts");
        expect(hold.visibleProgress() == 0.0f, "ring hidden during initial tap grace period");
        t += kSec / 2;
        expect(hold.update(NebulaCutsceneSkipHold::Kind_Demo, true, false, t) == NebulaCutsceneSkipHold::Action_None,
               "halfway through hold");
        expect(hold.visibleProgress() > 0.0f && hold.visibleProgress() < 1.0f, "ring visible halfway");
        t += kSec / 2;
        expect(hold.update(NebulaCutsceneSkipHold::Kind_Demo, true, false, t) == NebulaCutsceneSkipHold::Action_StartForward,
               "full hold starts fast-forward for demo");
        expect(hold.isMaskingA(), "A is masked after skip triggers");
    }

    // 2. Releasing early cancels without skipping.
    {
        NebulaCutsceneSkipHold hold;
        s64 t = 1000000000ll;
        hold.update(NebulaCutsceneSkipHold::Kind_Talk, true, false, t);
        hold.update(NebulaCutsceneSkipHold::Kind_Talk, false, false, t + 10000000ll);
        hold.update(NebulaCutsceneSkipHold::Kind_Talk, true, false, t + 20000000ll);
        hold.update(NebulaCutsceneSkipHold::Kind_Talk, true, false, t + 20000000ll + kSec * 3 / 4);
        expect(hold.rawProgress() > 0.7f, "progress built during hold");
        hold.update(NebulaCutsceneSkipHold::Kind_Talk, false, false, t + 20000000ll + kSec * 4 / 5);
        expect(hold.rawProgress() == 0.0f, "early release resets progress");
        expect(!hold.isMaskingA(), "early release does not mask A");
    }

    // 3. Fast-forward injects A in a held, held, released cycle; afterwards masks A until released.
    {
        NebulaCutsceneSkipHold hold;
        s64 t = 1000000000ll;
        hold.update(NebulaCutsceneSkipHold::Kind_Talk, false, false, t);
        hold.update(NebulaCutsceneSkipHold::Kind_Talk, true, false, t + 10000000ll);
        expect(hold.update(NebulaCutsceneSkipHold::Kind_Talk, true, false, t + 10000000ll + kSec) ==
                   NebulaCutsceneSkipHold::Action_StartForward,
               "talk fast-forward starts");

        expect(hold.filterButtonA(true, true) == true, "fast-forward phase 0: A held");
        expect(hold.filterButtonA(true, true) == true, "fast-forward phase 1: A held");
        expect(hold.filterButtonA(true, true) == false, "fast-forward phase 2: A released");
        expect(hold.filterButtonA(true, true) == true, "fast-forward phase 0 repeats");

        // Skip ends; player is still holding A -> masked so Mario does not jump.
        hold.onFastForwardEnded(t + 2 * kSec, true);
        expect(hold.filterButtonA(true, false) == false, "A masked while still held after skip");
        expect(hold.filterButtonA(false, false) == false, "releasing A clears mask");
        expect(!hold.isMaskingA(), "mask cleared once released");
        expect(hold.filterButtonA(true, false) == true, "fresh press passes through");
    }

    // 4. Chained cutscene within 1 s while A stays continuously held resumes skipping immediately; fresh press does not.
    {
        NebulaCutsceneSkipHold hold;
        s64 t = 1000000000ll;
        hold.update(NebulaCutsceneSkipHold::Kind_Demo, false, false, t);
        hold.update(NebulaCutsceneSkipHold::Kind_Demo, true, false, t + 10000000ll);
        expect(hold.update(NebulaCutsceneSkipHold::Kind_Demo, true, false, t + 10000000ll + kSec) ==
                   NebulaCutsceneSkipHold::Action_StartForward,
               "first demo starts");
        hold.onFastForwardEnded(t + 2 * kSec, true);
        expect(hold.update(NebulaCutsceneSkipHold::Kind_Talk, true, false, t + 2 * kSec + 500000000ll) ==
                   NebulaCutsceneSkipHold::Action_StartForward,
               "chained talk within 1 s while A still masked skips immediately");

        // If A was released (mask cleared), a fresh press must NOT auto-skip.
        hold.onFastForwardEnded(t + 3 * kSec, true);
        hold.filterButtonA(false, false);
        expect(hold.update(NebulaCutsceneSkipHold::Kind_Demo, true, false, t + 3 * kSec + 200000000ll) ==
                   NebulaCutsceneSkipHold::Action_None,
               "fresh press after release does not auto-skip chained demo");
    }

    // 5. One-shot skips (movie, opening camera, starter fly-in) arm pending and consume once.
    {
        const NebulaCutsceneSkipHold::Kind kinds[] = {
            NebulaCutsceneSkipHold::Kind_Movie,
            NebulaCutsceneSkipHold::Kind_Opening,
            NebulaCutsceneSkipHold::Kind_Starter,
        };
        for (const auto kind : kinds) {
            NebulaCutsceneSkipHold hold;
            s64 t = 1000000000ll;
            hold.update(kind, false, false, t);
            hold.update(kind, true, false, t + 10000000ll);
            expect(hold.update(kind, true, false, t + 10000000ll + kSec) == NebulaCutsceneSkipHold::Action_PendingReady,
                   "one-shot kind arms pending");
            expect(hold.takePending(kind), "takePending returns true once");
            expect(!hold.takePending(kind), "takePending returns false on second call");
        }
    }

    // 6. Yes/No choice blocks Hold-A while active.
    {
        NebulaCutsceneSkipHold hold;
        s64 t = 1000000000ll;
        hold.update(NebulaCutsceneSkipHold::Kind_Talk, false, false, t);
        hold.blockForChoice(t + 10000000ll);
        expect(hold.update(NebulaCutsceneSkipHold::Kind_Talk, true, false, t + 20000000ll) ==
                   NebulaCutsceneSkipHold::Action_None,
               "choice blocks Hold-A");
        expect(hold.rawProgress() == 0.0f, "progress remains 0 while choice is active");
    }

    if (sFailures == 0) {
        printf("cutscene skip hold: pass\n");
    }
    return sFailures == 0 ? 0 : 1;
}
