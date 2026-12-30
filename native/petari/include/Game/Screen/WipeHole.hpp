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
        bool mHole;      // false: the hole is closed and the first of mBlack is the whole canvas
        Rect mBlack[4];  // left, right, below and above of it, each a little under the square
    };

    // The square's half side in radii, and where the black around it starts: between the two both are black.
    inline constexpr f32 cReach = 1.25f;
    inline constexpr f32 cUnder = 1.125f;
    // A side with nothing to cover stands this wide just off the canvas. All four are drawn in every step, in this order:
    // the renderer pairs a step's pieces with the last step's by their order, and a side left out made it draw the pictures
    // between two steps from two different pieces (a black side on its way into the hole's square).
    inline constexpr f32 cAside = 1.0f;

    inline Shape shape(f32 x, f32 y, f32 radius, f32 halfWidth, f32 halfHeight) {
        Shape out = {};
        const f32 farLeft = -halfWidth - cAside, farRight = halfWidth + cAside;
        const f32 farBottom = -halfHeight - cAside, farTop = halfHeight + cAside;
        if (!(radius > 0.0f)) {
            out.mBlack[0] = Rect{farLeft, farBottom, farRight, farTop};
            out.mBlack[1] = Rect{halfWidth, farBottom, farRight, farTop};
            out.mBlack[2] = Rect{farLeft, farBottom, farRight, -halfHeight};
            out.mBlack[3] = Rect{farLeft, halfHeight, farRight, farTop};
            return out;
        }
        out.mHole = true;
        out.mSquare = Rect{x - radius * cReach, y - radius * cReach, x + radius * cReach, y + radius * cReach};
        const f32 under = radius * cUnder;
        const auto within = [](f32 value, f32 least, f32 most) { return value < least ? least : value > most ? most : value; };
        out.mBlack[0] = Rect{farLeft, farBottom, within(x - under, -halfWidth, farRight), farTop};
        out.mBlack[1] = Rect{within(x + under, farLeft, halfWidth), farBottom, farRight, farTop};
        out.mBlack[2] = Rect{farLeft, farBottom, farRight, within(y - under, -halfHeight, farTop)};
        out.mBlack[3] = Rect{farLeft, within(y + under, farBottom, halfHeight), farRight, farTop};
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
