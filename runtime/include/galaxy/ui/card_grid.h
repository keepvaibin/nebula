// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The keys on a grid of cards (a mod option whose choices have pictures): the cards are read left to right, line by
// line, the last line perhaps short. The menu draws the grid and says how many columns and lines it shows.

#include <algorithm>

namespace galaxy::ui {

enum class CardMove : unsigned { Left, Right, Up, Down, PageUp, PageDown };

// The card a move takes card `at` to, of `count` in `columns`, with `lines` in sight. `wrap` (a fresh press, as on the
// menu's rows): past an end goes round; a held key stops there. Left and Right go on to the line before and after. Up
// and Down keep the column; Down into a short last line that has no card there takes its last one. A page moves the
// lines in sight and stops at the ends.
[[nodiscard]] constexpr unsigned card_move(unsigned at, unsigned count, unsigned columns, unsigned lines, CardMove move,
                                           bool wrap) noexcept {
    if (count == 0u) return 0u;
    at = std::min(at, count - 1u);
    columns = std::max(columns, 1u);
    const unsigned line = at / columns;
    const unsigned column = at % columns;
    const unsigned last = (count - 1u) / columns;
    const auto in_line = [&](unsigned to) { return std::min(to * columns + column, count - 1u); };
    switch (move) {
    case CardMove::Left: return at != 0u ? at - 1u : wrap ? count - 1u : 0u;
    case CardMove::Right: return at + 1u < count ? at + 1u : wrap ? 0u : at;
    case CardMove::Up:
        if (line != 0u) return at - columns;
        // Round to the bottom: the lowest card of this column.
        return !wrap ? at : last * columns + column < count ? last * columns + column : (last - 1u) * columns + column;
    case CardMove::Down:
        if (line != last) return in_line(line + 1u);
        return wrap ? column : at;
    case CardMove::PageUp: {
        const unsigned by = std::max(lines, 1u);
        return in_line(line > by ? line - by : 0u);
    }
    case CardMove::PageDown: return in_line(std::min(line + std::max(lines, 1u), last));
    }
    return at;
}

}  // namespace galaxy::ui
