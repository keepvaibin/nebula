#pragma once

#include "Game/Ui/Font.hpp"

// What a glyph's picture shows, read from its sheet as the glyph writer's shader draws it (font_text.hlsl).
namespace Ui {
    // The part of a picture looked at: the letter itself, or everything drawn (a letter with its ring).
    enum InkPart { INK_LETTER, INK_WHOLE };

    struct InkBox {
        f32 left;
        f32 top;
        f32 right;
        f32 bottom;
    };

    // The box of the ink from the picture's own corner, in the font's pixels at the glyph's scale (Glyph::scale, not its
    // left or its lift); false when the picture cannot be read or holds no ink. A distance sheet's texels are finer than
    // the font's pixels: its edge is where the field crosses one half between two texels' centres, as the GPU samples it.
    // A picture's ink is a texel at a quarter or more.
    bool glyphInk(const Glyph& rGlyph, InkPart part, InkBox* pBox);

    // How thick an upright stroke is, in the same pixels: the middle width of the first stroke across the rows between the
    // letter's top and bottom tenths. 0 when the picture cannot be read.
    f32 glyphStroke(const Glyph& rGlyph);

    // The mean colour of a picture's lit texels (as bright as `least` in any channel, opaque), each counted by how much
    // colour it has, so a shine or a shadow does not wash it out, between `from` and `to` of its ink's height; false when there are none, or the sheet has no colours.
    bool glyphColour(const Glyph& rGlyph, f32 from, f32 to, u8 least, f32 (&rColour)[3]);
}  // namespace Ui
