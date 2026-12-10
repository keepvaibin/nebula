// The MODS page's height (NebulaModsPage.hpp, MODQA-071): laid as placeMods lays it, for every room from a large text
// size's to a tall screen's and one to three rows of buttons. Where they fit the page does not scroll and the frame is
// what the room leaves (as before); where they do not, the lists fill the room at shift 0 with no button over them, and
// each row of buttons can be brought whole into the room, never over the frame.
#include "Game/Screen/NebulaModsPage.hpp"

#include <cmath>
#include <cstdio>

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pWhat, float room, int rows) {
        if (!ok) {
            sFailures++;
            std::fprintf(stderr, "FAIL: %s (room %.1f, %d rows of buttons)\n", pWhat, static_cast< double >(room), rows);
        }
    }
}  // namespace

int main() {
    using namespace NebulaModsPage;
    // The menu's own sizes (NebulaSettingsMenu.cpp): a button 30 high, 8 between rows, a mod 40, the frame's pads 10.
    const float button = 30.0f;
    const float rowGap = 8.0f;
    const float least = 40.0f * 2.0f + 10.0f;
    const float gap = 10.0f;
    const float head = 13.5f + 8.0f;
    // The room at 180% on a 1440-line screen (two rows of 52): the case of the ticket.
    {
        const float buttons = 3.0f * button + 2.0f * rowGap;
        const Layout page = layout(104.0f, head, buttons, least, gap);
        expect(page.over > 0.0f, "at a large text size the page scrolls", 104.0f, 3);
        expect(page.frame >= least, "the lists keep two mods", 104.0f, 3);
    }
    for (int rows = 1; rows <= 3; rows++) {
        const float buttons = rows * button + (rows - 1) * rowGap;
        for (float room = 104.0f; room <= 900.0f; room += 0.5f) {
            const Layout page = layout(room, head, buttons, least, gap);
            const float roomTop = 0.0f;
            const float roomBottom = -room;
            const float frameTop = roomTop - head;
            if (page.over == 0.0f) {
                // Fits: as the page was laid before, the buttons at the room's bottom.
                expect(page.frame >= least, "a page that fits keeps two mods", room, rows);
                expect(std::fabs(frameTop - page.frame - gap - buttons - roomBottom) < 0.01f, "a page that fits ends at the room's bottom", room, rows);
                continue;
            }
            expect(page.frame >= least, "a page that scrolls keeps two mods", room, rows);
            expect(frameTop - page.frame <= roomBottom + 0.01f, "at shift 0 the lists fill the room: no button in it", room, rows);
            // The last row's bottom at the room's bottom at the most shift.
            const float lastBottom = frameTop - page.frame - gap - buttons;
            expect(std::fabs(lastBottom + page.over - roomBottom) < 0.01f, "the most shift brings the last row to the room's bottom", room, rows);
            for (int r = 0; r < rows; r++) {
                const float top = frameTop - page.frame - gap - r * (button + rowGap);
                for (float from = 0.0f; from <= page.over; from += page.over / 7.0f) {
                    const float shift = showRow(from, top, button, roomTop, roomBottom, page.over);
                    expect(shift >= 0.0f && shift <= page.over, "the shift stays in its range", room, rows);
                    expect(top + shift <= roomTop + 0.01f && top - button + shift >= roomBottom - 0.01f,
                           "a focused row of buttons is brought whole into the room", room, rows);
                }
            }
        }
    }
    if (sFailures != 0) {
        std::fprintf(stderr, "mods page tests FAILED (%d)\n", sFailures);
        return 1;
    }
    std::puts("mods page tests passed");
    return 0;
}
