#pragma once

#include <nebula_types.h>

// The ring wipe's picture in plain rectangles: a square about the hole's centre, whose pixels say themselves whether they
// lie in the circle (materials/j2d_picture.hlsl, params.z), and black over the rest of the canvas. Header only.
namespace WipeHole {
    struct Rect {
        f32 mLeft, mBottom, mRight, mTop;
    };

    struct Shape {
        Rect mSquare;    // `cReach` radii each way
        bool mHole;      // false: the hole is closed and mBlack[0] is the whole canvas
        Rect mBlack[4];  // left, right, below and above of it, each a little under the square
        u32 mBlackCount;
    };

    // The square's half side in radii, and where the black around it starts: between the two both are black.
    inline constexpr f32 cReach = 1.25f;
    inline constexpr f32 cUnder = 1.125f;

    inline Shape shape(f32 x, f32 y, f32 radius, f32 halfWidth, f32 halfHeight) {
        Shape out = {};
        if (!(radius > 0.0f)) {
            out.mBlack[0] = Rect{-halfWidth, -halfHeight, halfWidth, halfHeight};
            out.mBlackCount = 1;
            return out;
        }
        out.mHole = true;
        out.mSquare = Rect{x - radius * cReach, y - radius * cReach, x + radius * cReach, y + radius * cReach};
        const f32 under = radius * cUnder;
        const f32 left = x - under < halfWidth ? x - under : halfWidth;
        const f32 right = x + under > -halfWidth ? x + under : -halfWidth;
        const f32 bottom = y - under < halfHeight ? y - under : halfHeight;
        const f32 top = y + under > -halfHeight ? y + under : -halfHeight;
        const Rect around[4] = {Rect{-halfWidth, -halfHeight, left, halfHeight}, Rect{right, -halfHeight, halfWidth, halfHeight},
                                Rect{-halfWidth, -halfHeight, halfWidth, bottom}, Rect{-halfWidth, top, halfWidth, halfHeight}};
        for (const Rect& rRect : around) {
            if (rRect.mLeft < rRect.mRight && rRect.mBottom < rRect.mTop) {
                out.mBlack[out.mBlackCount++] = rRect;
            }
        }
        return out;
    }

    // The ring window's hole: the mask's quarter is 128 texels with the circle's edge 127 from its corner, drawn over half
    // of the window less its border.
    inline f32 radius(f32 windowSize, f32 scale) {
        const f32 half = (windowSize - 16.0f) * 0.5f;
        const f32 size = half * (scale < 0.0f ? -scale : scale) * (127.0f / 128.0f);
        return size > 0.0f ? size : 0.0f;
    }
}  // namespace WipeHole
