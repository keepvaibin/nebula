#pragma once

#include <nebula_game_api.h>
#include <nebula_types.h>

// Where the corner displays and the menus' corner buttons sit on a picture of any shape: as far out as the picture goes,
// or as a 16:9 or 21:9 picture would (the player's HUD SHAPE), never under a notch or a rounded corner (the safe area), and
// further in by the player's HUD MARGIN. In the layouts' square units: the canvas is 456 high at 16:9 and wider.
namespace HudFrame {
    struct Wish {
        u32 mShape = NEBULA_HUD_MATCH;
        f32 mMargin = 0.0f;  // of the 456 lines
        f32 mScale = 1.0f;
        f32 mSafeLeft = 0.0f;  // shares of the canvas
        f32 mSafeTop = 0.0f;
        f32 mSafeRight = 0.0f;
        f32 mSafeBottom = 0.0f;
    };

    // How much further out each edge lies than the authored canvas's (negative: further in), and the corner displays' size.
    struct Edges {
        f32 mLeft = 0.0f;
        f32 mRight = 0.0f;
        f32 mTop = 0.0f;
        f32 mBottom = 0.0f;
        f32 mScale = 1.0f;
    };

    inline constexpr f32 cAuthoredWidth = 608.0f * 4.0f / 3.0f;
    inline constexpr f32 cAuthoredHeight = 456.0f;

    inline f32 inset(f32 barred, f32 safe, f32 margin, f32 most) {
        const f32 sum = (barred > safe ? barred : safe) + margin;
        return sum < most ? sum : most;
    }

    inline Edges edges(const Wish& rWish, f32 width, f32 height) {
        const f32 aspect = rWish.mShape == NEBULA_HUD_16_9 ? 16.0f / 9.0f : rWish.mShape == NEBULA_HUD_21_9 ? 21.0f / 9.0f : 0.0f;
        const f32 shown = aspect * cAuthoredHeight;
        const f32 barred = aspect > 0.0f && shown < width ? (width - shown) * 0.5f : 0.0f;
        const f32 margin = rWish.mMargin * cAuthoredHeight;
        const f32 mostX = width * 0.4f;
        const f32 mostY = height * 0.4f;
        Edges out;
        out.mLeft = (width - cAuthoredWidth) * 0.5f - inset(barred, rWish.mSafeLeft * width, margin, mostX);
        out.mRight = (width - cAuthoredWidth) * 0.5f - inset(barred, rWish.mSafeRight * width, margin, mostX);
        out.mTop = (height - cAuthoredHeight) * 0.5f - inset(0.0f, rWish.mSafeTop * height, margin, mostY);
        out.mBottom = (height - cAuthoredHeight) * 0.5f - inset(0.0f, rWish.mSafeBottom * height, margin, mostY);
        out.mScale = rWish.mScale;
        return out;
    }

    // Moves a span into low..high: the shift that does it, the span centred where it is the longer of the two.
    inline f32 shiftInside(f32 spanLow, f32 spanHigh, f32 low, f32 high) {
        if (spanHigh - spanLow >= high - low) {
            return (low + high) * 0.5f - (spanLow + spanHigh) * 0.5f;
        }
        if (spanHigh > high) {
            return high - spanHigh;
        }
        return spanLow < low ? low - spanLow : 0.0f;
    }
}  // namespace HudFrame
