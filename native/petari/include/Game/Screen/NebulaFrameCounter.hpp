#pragma once

#include <nebula_types.h>

// The frame counter (runtime settings SHOW FPS: off, FPS, FPS + frame time): the pictures the window shows a second and,
// with the frame time, how long each took, in the screen's top right corner inside the safe area, over the game and its
// screens and under Nebula's settings menu. The host gives the setting (NEBULA_OPTION_SHOW_FPS: 0 while a benchmark runs
// or a test's extension is attached, so no measured or kept picture has it), the rate the renderer measured over the
// last second (NEBULA_OPTION_PRESENT_RATE, hundredths) and the safe area's insets (NEBULA_OPTION_SAFE_TOP_RIGHT).
namespace NebulaFrameCounter {
    void draw();  // GameSystem::draw, after the benchmark's panel

    // The counter's text into pOut (at most `room` code points): "60 FPS", or "60 FPS  16.7 ms" with the frame time; the
    // rate rounded to a whole picture, the time to a tenth of a millisecond. "-- FPS" while no rate is known (0). The
    // count of code points written.
    inline u32 format(char32_t* pOut, u32 room, u32 rateHundredths, bool withTime) {
        u32 n = 0;
        const auto put = [&](char32_t c) {
            if (n < room) {
                pOut[n++] = c;
            }
        };
        const auto putNumber = [&](u32 value) {
            char32_t digits[10];
            u32 count = 0;
            do {
                digits[count++] = static_cast< char32_t >(U'0' + value % 10u);
                value /= 10u;
            } while (value != 0u && count < 10u);
            while (count > 0u) {
                put(digits[--count]);
            }
        };
        if (rateHundredths == 0u) {
            put(U'-');
            put(U'-');
        } else {
            putNumber((rateHundredths + 50u) / 100u);
        }
        put(U' ');
        put(U'F');
        put(U'P');
        put(U'S');
        if (withTime && rateHundredths != 0u) {
            // Tenths of a millisecond: 1000 ms / (h / 100) pictures a second, times 10, rounded.
            const u32 tenths = static_cast< u32 >((1000000ull + rateHundredths / 2u) / rateHundredths);
            put(U' ');
            put(U' ');
            putNumber(tenths / 10u);
            put(U'.');
            put(static_cast< char32_t >(U'0' + tenths % 10u));
            put(U' ');
            put(U'm');
            put(U's');
        }
        return n;
    }

    // The safe area's top and right insets as the host packs them (NEBULA_OPTION_SAFE_TOP_RIGHT: top in thousandths of
    // the window's height in the low 16 bits, right in thousandths of its width in the high 16), in the screen's units.
    inline void safeInsets(u32 packed, f32 screenWidth, f32 screenHeight, f32* pTop, f32* pRight) {
        const u32 top = packed & 0xFFFFu;
        const u32 right = packed >> 16;
        *pTop = static_cast< f32 >(top < 500u ? top : 500u) * 0.001f * screenHeight;
        *pRight = static_cast< f32 >(right < 500u ? right : 500u) * 0.001f * screenWidth;
    }
}  // namespace NebulaFrameCounter
