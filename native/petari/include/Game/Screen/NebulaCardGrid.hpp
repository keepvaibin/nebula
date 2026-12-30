#pragma once

// The measures of the picker's grid of cards (a mod option whose choices have pictures), in the menu's units: as many
// columns as the window holds at a readable size, two to four; each card a picture over its label.
namespace NebulaCardGrid {
    const float cGap = 10.0f;    // between two cards, across and down
    const float cLeast = 178.0f; // a card's width at the least, where two fit
    const int cFewest = 2;
    const int cMost = 4;
    const int cMostForFingers = 3;  // a menu arranged for fingers: cards large enough to tap
    const float cPad = 8.0f;          // a card's edge to its picture
    const float cLabel = 36.0f;       // the label's place: two lines
    const float cPictureLeast = 64.0f;
    const float cShape = 0.66f;       // the picture's place: its height over the card's width, where there is room
    // A card's height beyond its picture's: the gap under it, the pads above and below, the label.
    const float cAround = cGap + cPad * 3.0f + cLabel;

    struct Grid {
        int columns;
        float width;    // a card's
        float line;     // from one line of cards to the next (the card is cGap less high)
        float picture;  // the height of the picture's place; its width is the card's less two pads
        int lines;      // whole lines in sight
    };

    inline int columns(float width, bool fingers = false) {
        const int fit = static_cast< int >((width + cGap) / (cLeast + cGap));
        const int most = fingers ? cMostForFingers : cMost;
        return fit < cFewest ? cFewest : fit > most ? most : fit;
    }

    // A grid `width` wide in a list `room` high: whole lines, at least two where their pictures stay large enough.
    inline Grid layout(float width, float room, bool fingers = false) {
        Grid grid;
        grid.columns = columns(width, fingers);
        grid.width = (width - cGap * static_cast< float >(grid.columns - 1)) / static_cast< float >(grid.columns);
        const float wanted = grid.width * cShape + cAround;
        int lines = static_cast< int >(room / wanted);
        if (lines < 2 && room >= (cPictureLeast + cAround) * 2.0f) {
            lines = 2;
        }
        grid.lines = lines < 1 ? 1 : lines;
        grid.line = room / static_cast< float >(grid.lines);
        const float most = grid.width - cPad * 2.0f;  // never higher than wide
        const float left = grid.line - cAround;
        grid.picture = left > most ? most : left < 8.0f ? 8.0f : left;
        // A card is as high as its picture and label need: a tall window has its lines from the top, not spread.
        grid.line = grid.picture + cAround;
        return grid;
    }
}  // namespace NebulaCardGrid
