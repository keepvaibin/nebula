#pragma once

#include "Game/System/NebulaFrameClock.hpp"

// Sizes the 2D screens take from their content (P-208, P-211): a number laid out to its own width, a counter's place
// past the widest its layout names, a picture shrunk to a side every renderer takes.
namespace ScreenCounts {
    // The decimal digits of `value` (below 0: 0), at least `minDigits`, the most significant first in pDigits (room for
    // 10); their count.
    inline s32 toDigits(s32 value, s32 minDigits, char32_t* pDigits) {
        char32_t reversed[10];
        s32 count = 0;
        u32 rest = value < 0 ? 0u : static_cast< u32 >(value);
        do {
            reversed[count++] = static_cast< char32_t >(u'0' + rest % 10u);
            rest /= 10u;
        } while ((rest != 0u || count < minDigits) && count < 10);
        for (s32 i = 0; i < count; i++) {
            pDigits[i] = reversed[count - 1 - i];
        }
        return count;
    }

    // The digits `value` is written with (0 to 9: one).
    inline s32 countDigits(s32 value) {
        s32 digits = 1;
        while (value >= 10) {
            value /= 10;
            digits++;
        }
        return digits;
    }

    // A place past the widest a layout names: the widest moved on by the step between the two widest (`next`, a digit
    // fewer) for each of `more` digits more.
    inline f32 pastWidest(f32 widest, f32 next, s32 more) {
        return widest + (widest - next) * static_cast< f32 >(more);
    }

    // The whole factor a picture of `width` by `height` is shrunk by so neither side passes `side` (1: it fits).
    inline u32 shrinkFactor(u32 width, u32 height, u32 side) {
        const u32 longest = width > height ? width : height;
        return longest > side ? (longest + side - 1u) / side : 1u;
    }

    // A side shrunk by `factor` (at least 1).
    inline u32 shrunkSide(u32 side, u32 factor) {
        return side / factor > 0u ? side / factor : 1u;
    }

    // RGBA8 pixels of `width` by `height` shrunk by `factor` into pTo (shrunkSide of each): each texel is its block's
    // mean, a block past the picture's edge taking the edge's texels.
    inline void shrinkPicture(const u8* pFrom, u32 width, u32 height, u32 factor, u8* pTo) {
        const u32 toWidth = shrunkSide(width, factor);
        const u32 toHeight = shrunkSide(height, factor);
        for (u32 y = 0; y < toHeight; y++) {
            for (u32 x = 0; x < toWidth; x++) {
                u32 sum[4] = {0u, 0u, 0u, 0u};
                for (u32 by = 0; by < factor; by++) {
                    const u32 sy = y * factor + by < height ? y * factor + by : height - 1u;
                    for (u32 bx = 0; bx < factor; bx++) {
                        const u32 sx = x * factor + bx < width ? x * factor + bx : width - 1u;
                        const u8* const pTexel = pFrom + (static_cast< u64 >(sy) * width + sx) * 4u;
                        for (u32 c = 0; c < 4u; c++) {
                            sum[c] += pTexel[c];
                        }
                    }
                }
                for (u32 c = 0; c < 4u; c++) {
                    pTo[(static_cast< u64 >(y) * toWidth + x) * 4u + c] = static_cast< u8 >(sum[c] / (factor * factor));
                }
            }
        }
    }
}  // namespace ScreenCounts
