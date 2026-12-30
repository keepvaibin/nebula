// The measures of the picker's grid of cards (Game/Screen/NebulaCardGrid.hpp) at the menu's window sizes.
#include "Game/Screen/NebulaCardGrid.hpp"

#include <cstdio>

static int sFailures = 0;

static void check(bool ok, const char* what, float width, float room) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s (width %.0f, room %.0f)\n", what, width, room);
        sFailures++;
    }
}

int main() {
    using namespace NebulaCardGrid;
    // The window is 480 to 900 units wide, the list 100 to 800 high.
    for (float width = 440.0f; width <= 900.0f; width += 7.0f) {
        for (float room = 100.0f; room <= 800.0f; room += 13.0f) {
            const Grid grid = layout(width, room);
            check(grid.columns >= 2 && grid.columns <= 4, "two to four columns", width, room);
            const float across = grid.columns * grid.width + (grid.columns - 1) * cGap;
            check(across > width - 0.5f && across < width + 0.5f, "the cards fill the width", width, room);
            check(grid.lines == 1 || (grid.lines > 1 && grid.lines * grid.line <= room + 0.5f), "whole lines in sight", width, room);
            check(grid.picture >= 8.0f && grid.picture <= grid.width - cPad * 2.0f + 0.01f, "a picture no higher than wide", width, room);
            check(grid.line >= grid.picture + cAround - 0.01f, "a card holds its picture and two lines of label", width, room);
            if (room >= (cPictureLeast + cAround) * 2.0f) {
                check(grid.lines >= 2 && grid.picture >= cPictureLeast - 0.01f, "two lines with large pictures where they fit", width, room);
            }
        }
    }
    check(columns(880.0f) == 4, "a wide screen has four", 880.0f, 0.0f);
    check(columns(640.0f) == 3, "a phone lying has three", 640.0f, 0.0f);
    check(columns(455.0f) == 2, "a narrow screen has two", 455.0f, 0.0f);
    check(columns(880.0f, true) == 3 && columns(455.0f, true) == 2, "arranged for fingers, two or three", 880.0f, 0.0f);
    if (sFailures != 0) {
        return 1;
    }
    std::puts("card grid layout tests passed");
    return 0;
}
