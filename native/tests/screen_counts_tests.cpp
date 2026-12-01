// SPDX-License-Identifier: GPL-3.0-only
// Sizes the 2D screens take from their content (Game/Screen/ScreenCounts.hpp, P-208, P-211): a coin score past 999 and a
// star-piece count of five digits are laid out to their width; a picture past the largest side is shrunk, never dropped.
#include "Game/Screen/ScreenCounts.hpp"

#include <stdio.h>
#include <string.h>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    bool digitsAre(s32 value, s32 minDigits, const char* pText) {
        char32_t digits[10];
        const s32 count = ScreenCounts::toDigits(value, minDigits, digits);
        if (count != static_cast< s32 >(strlen(pText))) {
            return false;
        }
        for (s32 i = 0; i < count; i++) {
            if (digits[i] != static_cast< char32_t >(pText[i])) {
                return false;
            }
        }
        return true;
    }
}  // namespace

int main() {
    expect(digitsAre(7, 3, "007") && digitsAre(999, 3, "999"), "a score to three digits, as the console showed");
    expect(digitsAre(1000, 3, "1000") && digitsAre(12345, 3, "12345"), "a score past 999 to its own width");
    expect(digitsAre(-4, 3, "000"), "below 0 is 0");
    expect(digitsAre(2147483647, 1, "2147483647"), "the largest score whole");

    expect(ScreenCounts::countDigits(0) == 1 && ScreenCounts::countDigits(9) == 1 && ScreenCounts::countDigits(10) == 2,
           "a counter's width from its number");
    expect(ScreenCounts::countDigits(99999) == 5 && ScreenCounts::countDigits(100000) == 6, "five and six digits");
    expect(ScreenCounts::pastWidest(30.0f, 20.0f, 1) == 40.0f && ScreenCounts::pastWidest(30.0f, 20.0f, 2) == 50.0f,
           "past the widest pane, a digit's step for each digit more");
    expect(ScreenCounts::pastWidest(-30.0f, -20.0f, 1) == -40.0f, "the step's way kept");

    expect(ScreenCounts::shrinkFactor(1024, 768, 4096) == 1, "a picture that fits is not shrunk");
    expect(ScreenCounts::shrinkFactor(4097, 10, 4096) == 2 && ScreenCounts::shrinkFactor(8192, 8192, 4096) == 2,
           "a picture past the side, shrunk by a whole factor to fit");
    expect(ScreenCounts::shrinkFactor(10, 12289, 4096) == 4, "the taller side counts too");
    expect(ScreenCounts::shrunkSide(4097, 2) == 2048 && ScreenCounts::shrunkSide(1, 3) == 1, "a side shrunk, at least one");

    // 4 by 2 RGBA shrunk by 2: each texel its block's mean.
    const u8 from[4 * 2 * 4] = {
        0, 0, 0, 255,   100, 0, 0, 255, 10, 10, 10, 10, 30, 30, 30, 30,
        100, 0, 0, 255, 200, 4, 0, 255, 50, 50, 50, 50, 70, 70, 70, 70,
    };
    u8 to[2 * 1 * 4] = {};
    ScreenCounts::shrinkPicture(from, 4, 2, 2, to);
    expect(to[0] == 100 && to[1] == 1 && to[2] == 0 && to[3] == 255, "the first block's mean");
    expect(to[4] == 40 && to[5] == 40 && to[6] == 40 && to[7] == 40, "the second block's mean");
    // A picture thinner than the factor: the block past the edge takes the edge's texels.
    const u8 thin[1 * 3 * 4] = {10, 20, 30, 40, 10, 20, 30, 40, 10, 20, 30, 40};
    u8 one[4] = {};
    ScreenCounts::shrinkPicture(thin, 1, 3, 3, one);
    expect(one[0] == 10 && one[1] == 20 && one[2] == 30 && one[3] == 40, "a thin picture's edge stands in past it");

    if (sFailures == 0) {
        printf("screen counts: pass\n");
    }
    return sFailures == 0 ? 0 : 1;
}
