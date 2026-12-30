// The keys of the picker's grid of cards (galaxy/ui/card_grid.h): two dimensions, wrapping as the menus do, page keys.
#include "galaxy/ui/card_grid.h"

#include <cstdio>

namespace {
using galaxy::ui::CardMove;
using Move = unsigned (*)(unsigned, unsigned, unsigned, unsigned, CardMove, bool);

int check(Move move, bool say) {
    int failures = 0;
    const auto want = [&](const char* what, unsigned got, unsigned expected) {
        if (got == expected) return;
        ++failures;
        if (say) std::fprintf(stderr, "FAIL: %s (got %u, want %u)\n", what, got, expected);
    };
    // Ten cards, four to a line: 0 1 2 3 / 4 5 6 7 / 8 9.
    const auto at = [&](unsigned from, CardMove to, bool wrap = true) { return move(from, 10u, 4u, 2u, to, wrap); };
    want("right", at(1u, CardMove::Right), 2u);
    want("right runs on to the next line", at(3u, CardMove::Right), 4u);
    want("right wraps from the last card", at(9u, CardMove::Right), 0u);
    want("a held right stops at the last", at(9u, CardMove::Right, false), 9u);
    want("left", at(4u, CardMove::Left), 3u);
    want("left wraps from the first", at(0u, CardMove::Left), 9u);
    want("a held left stops at the first", at(0u, CardMove::Left, false), 0u);
    want("down keeps the column", at(1u, CardMove::Down), 5u);
    want("down into a short line takes its last card", at(6u, CardMove::Down), 9u);
    want("down wraps to the column's top", at(9u, CardMove::Down), 1u);
    want("a held down stops on the last line", at(9u, CardMove::Down, false), 9u);
    want("up keeps the column", at(5u, CardMove::Up), 1u);
    want("up wraps to the column's bottom", at(1u, CardMove::Up), 9u);
    want("up wraps to the lowest card of its column", at(3u, CardMove::Up), 7u);
    want("a held up stops on the first line", at(2u, CardMove::Up, false), 2u);
    // Thirty cards, four to a line, two lines in sight.
    const auto page = [&](unsigned from, CardMove to) { return move(from, 30u, 4u, 2u, to, true); };
    want("a page down", page(1u, CardMove::PageDown), 9u);
    want("a page down stops at the last line", page(27u, CardMove::PageDown), 29u);
    want("a page up", page(17u, CardMove::PageUp), 9u);
    want("a page up stops at the first line", page(6u, CardMove::PageUp), 2u);
    // One card, one column, and none.
    for (const CardMove to : {CardMove::Left, CardMove::Right, CardMove::Up, CardMove::Down, CardMove::PageUp, CardMove::PageDown}) {
        want("one card stays", move(0u, 1u, 4u, 2u, to, true), 0u);
        want("no cards", move(0u, 0u, 4u, 2u, to, true), 0u);
    }
    want("one column: down is the next card", move(1u, 3u, 1u, 3u, CardMove::Down, true), 2u);
    want("no grid told yet", move(1u, 3u, 0u, 0u, CardMove::Down, true), 2u);
    want("a selection past the cards is the last one", move(40u, 10u, 4u, 2u, CardMove::Left, true), 8u);
    return failures;
}

// The planted faults.
unsigned down_is_next(unsigned at, unsigned count, unsigned columns, unsigned lines, CardMove to, bool wrap) {
    if (to == CardMove::Down) to = CardMove::Right;  // the grid walked as a list
    return galaxy::ui::card_move(at, count, columns, lines, to, wrap);
}
unsigned never_wraps(unsigned at, unsigned count, unsigned columns, unsigned lines, CardMove to, bool) {
    return galaxy::ui::card_move(at, count, columns, lines, to, false);
}
unsigned pages_one_line(unsigned at, unsigned count, unsigned columns, unsigned, CardMove to, bool wrap) {
    return galaxy::ui::card_move(at, count, columns, 1u, to, wrap);
}
}  // namespace

int main() {
    int failures = check(&galaxy::ui::card_move, true);
    for (const Move plant : {&down_is_next, &never_wraps, &pages_one_line}) {
        if (check(plant, false) == 0) {
            std::fprintf(stderr, "FAIL: a planted fault is not caught\n");
            ++failures;
        }
    }
    if (failures != 0) return 1;
    std::puts("card grid tests passed");
    return 0;
}
