// Where the D-pad and stick move a menu's highlight (MenuFocusSearch.hpp): by where the places are on screen.
#include <cstdio>
#include <initializer_list>

#include "Game/Screen/MenuFocusSearch.hpp"

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pWhat, s32 value = 0) {
        if (!ok) {
            sFailures++;
            std::printf("FAILED: %s (%d)\n", pWhat, value);
        }
    }
};  // namespace

int main() {
    using namespace MenuFocusSearch;

    // The star select: a page of six, three over three and not in line, and Back at the bottom left (6).
    const Vec2f stars[] = {Vec2f(-170.0f, 35.0f), Vec2f(0.0f, 55.0f),  Vec2f(170.0f, 35.0f),  Vec2f(-120.0f, -65.0f),
                           Vec2f(0.0f, -85.0f),   Vec2f(120.0f, -65.0f), Vec2f(-181.0f, -176.0f)};
    expect(next(stars, 7, 0, 1.0f, 0.0f) == 1, "right from the first star: the one beside it", next(stars, 7, 0, 1.0f, 0.0f));
    expect(next(stars, 7, 1, 1.0f, 0.0f) == 2, "right again");
    expect(next(stars, 7, 2, 1.0f, 0.0f) == 2, "nothing lies that way: the highlight stays");
    expect(next(stars, 7, 1, 0.0f, -1.0f) == 4, "down from the middle: the star under it", next(stars, 7, 1, 0.0f, -1.0f));
    expect(next(stars, 7, 3, 0.0f, -1.0f) == 6, "down from the lower left: Back");
    expect(next(stars, 7, 6, 0.0f, 1.0f) == 3, "and up from Back", next(stars, 7, 6, 0.0f, 1.0f));

    // Every place can be reached from every other.
    for (s32 from = 0; from < 7; from++) {
        bool reached[7] = {};
        reached[from] = true;
        for (s32 pass = 0; pass < 7; pass++) {
            for (s32 i = 0; i < 7; i++) {
                if (reached[i]) {
                    reached[next(stars, 7, i, 1.0f, 0.0f)] = true;
                    reached[next(stars, 7, i, -1.0f, 0.0f)] = true;
                    reached[next(stars, 7, i, 0.0f, 1.0f)] = true;
                    reached[next(stars, 7, i, 0.0f, -1.0f)] = true;
                }
            }
        }
        for (s32 i = 0; i < 7; i++) {
            expect(reached[i], "a place cannot be reached", from * 10 + i);
        }
    }

    // The pages turn past the last star that way, whatever else the screen offers there: the stars alone are asked.
    expect(isEdge(stars, 6, 2, 1.0f, 0.0f), "the right edge of the page");
    expect(isEdge(stars, 6, 0, -1.0f, 0.0f), "the left edge");
    expect(!isEdge(stars, 6, 5, 1.0f, 0.0f), "the upper right star lies right of the lower one");
    expect(!isEdge(stars, 6, 1, 1.0f, 0.0f) && !isEdge(stars, 6, 1, -1.0f, 0.0f), "the middle is no edge");

    // The first press lights the place farthest that way; on the next page that is the near side.
    expect(start(stars, 6, -1.0f, 0.0f) == 0 && start(stars, 6, 1.0f, 0.0f) == 2, "from nothing, the farthest that way");
    expect(start(stars, 6, 0.0f, 1.0f) == 1 && start(stars, 6, 0.0f, -1.0f) == 4, "up and down too");
    expect(start(stars, 0, 1.0f, 0.0f) == -1, "no places, none");
    expect(start(stars, 1, 1.0f, 0.0f) == 0 && isEdge(stars, 1, 0, 1.0f, 0.0f), "one star: each way is an edge");

    // The galaxy map: one straight ahead before a closer one off to the side.
    const Vec2f map[] = {Vec2f(0.0f, 0.0f), Vec2f(40.0f, 45.0f), Vec2f(90.0f, 2.0f)};
    expect(next(map, 3, 0, 1.0f, 0.0f) == 2, "straight ahead wins", next(map, 3, 0, 1.0f, 0.0f));
    expect(next(map, 3, 0, 0.0f, 1.0f) == 1, "up: the one above");

    // The pause menu with a mod's four entries, as LumaKit's kit.menu places them: Back and Quit moved up, two rows of two,
    // Settings. The fourth entry is disabled, so it is no place.
    const Vec2f pause[] = {Vec2f(0.0f, 48.0f),     Vec2f(0.0f, -12.0f),     Vec2f(-105.0f, -70.0f),
                           Vec2f(105.0f, -70.0f), Vec2f(-105.0f, -115.0f), Vec2f(0.0f, -161.0f)};
    expect(next(pause, 6, 2, 1.0f, 0.0f) == 3, "right from a mod's entry: the one beside it, not Quit", next(pause, 6, 2, 1.0f, 0.0f));
    expect(next(pause, 6, 3, -1.0f, 0.0f) == 2, "and left back", next(pause, 6, 3, -1.0f, 0.0f));
    expect(next(pause, 6, 1, -1.0f, 0.0f) == 2, "left from Quit: the first entry", next(pause, 6, 1, -1.0f, 0.0f));
    expect(next(pause, 6, 3, 0.0f, -1.0f) == 5, "down past the disabled entry: Settings", next(pause, 6, 3, 0.0f, -1.0f));
    expect(next(pause, 6, 5, -1.0f, 0.0f) == 4, "left from Settings: the entry over it", next(pause, 6, 5, -1.0f, 0.0f));

    std::printf(sFailures == 0 ? "menu focus: all passed\n" : "menu focus: %d failed\n", sFailures);
    return sFailures == 0 ? 0 : 1;
}
