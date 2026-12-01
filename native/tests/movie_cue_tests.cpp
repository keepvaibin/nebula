// SPDX-License-Identifier: GPL-3.0-only
// A movie's cues by the frames its place passed (Game/Screen/MovieCue.hpp, P-203): a cue whose frame a late step passed
// over still fires, once; a frame shown again fires nothing; a movie started over fires its cues again.
#include "Game/Screen/MovieCue.hpp"

#include <stdio.h>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    // How many times a cue at `start` fires over the frames shown, one a step (-1: no frame yet).
    int fires(const s32* pFrames, int count, s32 start) {
        MovieCueFrames cues;
        int fired = 0;
        for (int i = 0; i < count; i++) {
            s32 from;
            s32 to;
            if (cues.advance(pFrames[i], &from, &to) && MovieCueFrames::passes(from, to, start)) {
                fired++;
            }
        }
        return fired;
    }
}  // namespace

int main() {
    const s32 steady[] = {-1, 0, 1, 2, 3, 4, 5, 6};
    expect(fires(steady, 8, 4) == 1, "a cue fires on its frame");
    expect(fires(steady, 8, 0) == 1, "a cue on the first frame fires");
    const s32 late[] = {0, 1, 2, 3, 6, 7};
    expect(fires(late, 6, 4) == 1, "a cue a late step passed over still fires");
    expect(fires(late, 6, 5) == 1, "every cue passed over fires");
    const s32 held[] = {0, 1, 2, 2, 2, 3};
    expect(fires(held, 6, 2) == 1, "a frame shown again fires nothing more");
    const s32 again[] = {0, 1, 2, 3, 0, 1, 2, 3};
    expect(fires(again, 8, 2) == 2, "a movie started over fires its cues again");
    const s32 before[] = {0, 1, 2};
    expect(fires(before, 3, 5) == 0, "a cue not reached does not fire");
    MovieCueFrames cues;
    s32 from = 99;
    s32 to = 99;
    expect(!cues.advance(-1, &from, &to) && from == 99, "no frame yet: nothing passed");
    expect(cues.advance(3, &from, &to) && from == -1 && to == 3, "the first frame passes everything up to it");
    if (sFailures == 0) {
        printf("movie cues: pass\n");
    }
    return sFailures == 0 ? 0 : 1;
}
