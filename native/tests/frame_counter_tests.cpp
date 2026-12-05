// SPDX-License-Identifier: GPL-3.0-only
// The frame counter's text and place (Game/Screen/NebulaFrameCounter.hpp): the rate rounded to a whole picture, the frame
// time to a tenth of a millisecond, a rate not yet known shown as "--", the text cut at its room, and the safe area's
// insets in the screen's units, never more than half the screen.
#include "Game/Screen/NebulaFrameCounter.hpp"

#include <stdio.h>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    bool is(u32 rate, bool withTime, const char* pWant) {
        char32_t codes[32];
        const u32 n = NebulaFrameCounter::format(codes, 32u, rate, withTime);
        u32 i = 0;
        for (; pWant[i] != 0; i++) {
            if (i >= n || codes[i] != static_cast< char32_t >(pWant[i])) {
                return false;
            }
        }
        return i == n;
    }

    void testText() {
        expect(is(6000u, false, "60 FPS"), "60 FPS");
        expect(is(6000u, true, "60 FPS  16.7 ms"), "60 FPS with its frame time");
        expect(is(14400u, true, "144 FPS  6.9 ms"), "144 FPS: 6.94 ms rounds to 6.9");
        expect(is(5994u, true, "60 FPS  16.7 ms"), "59.94 rounds to 60");
        expect(is(2950u, true, "30 FPS  33.9 ms"), "29.5 rounds up to 30, 33.90 ms");
        expect(is(100u, true, "1 FPS  1000.0 ms"), "one picture a second");
        expect(is(1u, true, "0 FPS  100000.0 ms"), "a hundredth of a picture a second");
        expect(is(0u, true, "-- FPS"), "no rate known: no figures and no time");
        expect(is(100000u, false, "1000 FPS"), "1000 FPS");
        char32_t codes[4];
        expect(NebulaFrameCounter::format(codes, 4u, 6000u, true) == 4u && codes[3] == U'F', "cut at its room");
    }

    void testInsets() {
        f32 top = -1.0f;
        f32 right = -1.0f;
        NebulaFrameCounter::safeInsets(0u, 810.0f, 456.0f, &top, &right);
        expect(top == 0.0f && right == 0.0f, "no insets");
        NebulaFrameCounter::safeInsets((50u << 16) | 100u, 1000.0f, 400.0f, &top, &right);
        expect(top > 39.99f && top < 40.01f && right > 49.99f && right < 50.01f, "a notch's insets in the screen's units");
        NebulaFrameCounter::safeInsets((9000u << 16) | 9000u, 1000.0f, 400.0f, &top, &right);
        expect(top == 200.0f && right == 500.0f, "insets held to half the screen");
    }
}  // namespace

int main() {
    testText();
    testInsets();
    if (sFailures != 0) {
        printf("%d failed\n", sFailures);
        return 1;
    }
    printf("frame counter: all passed\n");
    return 0;
}
