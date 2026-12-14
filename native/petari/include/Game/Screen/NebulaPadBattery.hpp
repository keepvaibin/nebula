#pragma once

#include <nebula_types.h>

// The controller's battery at the top of the picture, in the middle where none of the game's own counters are
// (NEBULA_OPTION_PAD_BATTERY; CONTROLLER BATTERY on the DISPLAY page): a small case filled by its charge.
namespace NebulaPadBattery {
    void draw();  // GameSystem::draw, after the frame counter

    struct Piece {
        f32 mLeft, mTop, mRight, mBottom;  // in the screen's units, downward
        u32 mColor;                        // RGBA
    };

    inline constexpr u32 cMostPieces = 12;
    inline constexpr f32 cWidth = 30.0f;  // the case, without the knob at its end
    inline constexpr f32 cHeight = 14.0f;
    inline constexpr u32 cEdge = 0x000000C0u;
    inline constexpr u32 cCase = 0xFFFFFFFFu;
    inline constexpr u32 cFull = 0xFFFFFFFFu;
    inline constexpr u32 cLow = 0xFFB300FFu;      // 20 percent and less
    inline constexpr u32 cEmpty = 0xFF4B3EFFu;    // 10 and less; the fill's length says it too
    inline constexpr u32 cCharging = 0x57E389FFu; // and the bolt over it

    // The sign's rectangles in the order they are drawn, its middle at `x` and its top at `y`; how many.
    inline u32 pieces(Piece (&rOut)[cMostPieces], s32 percent, bool charging, f32 x, f32 y, f32 scale) {
        if (percent < 0) {
            return 0;
        }
        const f32 charge = static_cast< f32 >(percent < 100 ? percent : 100) * 0.01f;
        u32 n = 0;
        const auto put = [&](f32 left, f32 top, f32 right, f32 bottom, u32 color) {
            rOut[n++] = Piece{x + (left - cWidth * 0.5f) * scale, y + top * scale, x + (right - cWidth * 0.5f) * scale, y + bottom * scale, color};
        };
        const f32 w = cWidth;
        const f32 h = cHeight;
        // A dark edge round the case and its knob: seen over a bright sky as over the dark.
        put(-1.0f, -1.0f, w + 1.0f, h + 1.0f, cEdge);
        put(w + 1.0f, 3.5f, w + 4.0f, h - 3.5f, cEdge);
        // The case, hollow.
        put(0.0f, 0.0f, w, 1.5f, cCase);
        put(0.0f, h - 1.5f, w, h, cCase);
        put(0.0f, 1.5f, 1.5f, h - 1.5f, cCase);
        put(w - 1.5f, 1.5f, w, h - 1.5f, cCase);
        put(w, 4.5f, w + 3.0f, h - 4.5f, cCase);
        // Its charge, never shorter than can be seen.
        const f32 room = w - 6.0f;
        const f32 length = room * charge > 1.5f ? room * charge : 1.5f;
        put(3.0f, 3.0f, 3.0f + length, h - 3.0f, charging ? cCharging : percent <= 10 ? cEmpty : percent <= 20 ? cLow : cFull);
        if (charging) {
            // A bolt: two strokes and the step between them.
            const f32 m = w * 0.5f;
            put(m - 0.5f, 2.0f, m + 2.5f, h * 0.5f + 1.0f, cEdge | 0xFFu);
            put(m - 3.5f, h * 0.5f - 1.0f, m + 3.5f, h * 0.5f + 1.0f, cEdge | 0xFFu);
            put(m - 2.5f, h * 0.5f - 1.0f, m + 0.5f, h - 2.0f, cEdge | 0xFFu);
        }
        return n;
    }
}  // namespace NebulaPadBattery
