#pragma once

// The settings menu's measures and the arithmetic of its pieces, in the menu's units (the screen is 456 high, 810 wide at
// 16:9): how many rows show and how high, which page buttons, how answers share a window, where a scroll bar's thumb is.

#include <nebula_types.h>

namespace NebulaSettingsLayout {
    const f32 cMargin = 12.0f;  // the window from the screen's edges
    const f32 cPadX = 22.0f;    // the window's inside
    const f32 cPadY = 13.0f;
    const f32 cTabHeight = 28.0f;
    const f32 cTabFoot = 7.0f;       // the page buttons to the list
    const f32 cStatusHeight = 28.0f;  // the line under the list: two lines of it
    const f32 cStatusGap = 4.0f;     // above and below it
    const f32 cFooterHeight = 30.0f;
    const f32 cRowLeast = 35.0f;      // a row
    const f32 cRowTouchDp = 44.0f;    // a row under a finger, in density-independent units
    const f32 cRowsLeast = 3.0f;      // rows that stay whatever the text's size
    // The window's title shows where this many rows keep their place beside it: a picture higher than 16:9's (4:3, 16:10,
    // portrait). Nine of 35 are the 315 units ten of 31.5 took before the rows grew, so a screen at the zoom it had keeps its
    // title. A small window the readable-text floor zooms (its text 13.5 units, not 15.5, so 15/100 more zoom for the same
    // 14 dp) has less room in units, and there the title goes first, as on any short screen: 960x720 at 150% shows no title.
    const f32 cTitledRows = 9.0f;
    const f32 cRowGap = 4.5f;         // between two rows' frames
    // A row's card (its frame, mRowHeight - cRowGap high) and what sits on it. The card's own buttons (a setting's
    // arrows, a slider's knob, IMPORT, OPEN) keep cRowCardInset from its top, its bottom and its right end alike, and
    // their corners are the card's drawn that much inside it (concentric). Chosen, a button grows by cFocusGrow; the
    // chosen card's ring (cRingWidth, measured in the art: 5.5 pixels of 720) is inside the card.
    const f32 cRowCardInset = 6.0f;
    const f32 cRowCardRadius = 12.0f;
    const f32 cEdgeDrop = 1.5f;  // a row button's darker edge under it; the two centred together on the row
    const f32 cFocusGrow = 1.05f;
    const f32 cRingWidth = 3.5f;
    // The benchmark's run panel (NebulaRunPanel.hpp), those of its measures tools/settings_fit.py reads.
    const f32 cRunWidth = 344.0f;
    const f32 cRunPad = 16.0f;
    const f32 cRunSmallSize = 10.5f;  // the graph's words
    const f32 cRunListGap = 16.0f;    // the processor's list to the graphics card's
    const f32 cRunKeyGap = 6.0f;      // the key to its word, a part's name to its time, the plot to its line's name

    // Everything of the window that is no row, and the list's room in a screen `height` high.
    inline f32 around() {
        return cMargin * 2.0f + cPadY * 2.0f + cTabHeight + cTabFoot + cStatusGap * 2.0f + cStatusHeight + cFooterHeight;
    }

    struct Rows {
        f32 mHeight;
        s32 mCount;
    };

    // The rows that fill `room`: as many as fit at `least` high, each with its share of what is over.
    inline Rows rows(f32 room, f32 least) {
        Rows out = {room, 1};
        if (least > 0.0f && room > least * 2.0f) {
            out.mCount = static_cast< s32 >(room / least + 0.001f);
            out.mHeight = room / static_cast< f32 >(out.mCount);
        }
        return out;
    }

    // The least height of a row: for a finger where the screen is touched and its density known (`dpUnit`:
    // density-independent units a menu unit), never so high that fewer than cRowsLeast rows fit.
    inline f32 leastRow(bool touch, f32 dpUnit, f32 room) {
        f32 least = cRowLeast;
        if (touch && dpUnit > 0.0f && cRowTouchDp / dpUnit > least) {
            least = cRowTouchDp / dpUnit;
        }
        return least * cRowsLeast > room && room / cRowsLeast > cRowLeast ? room / cRowsLeast : least;
    }

    // A row button's face height (its edge under it adds cEdgeDrop) on a row `rowHeight` high: the card less its inset
    // above and below, between `least` and `most`.
    inline f32 rowButton(f32 rowHeight, f32 least, f32 most) {
        const f32 face = rowHeight - cRowGap - cRowCardInset * 2.0f - cEdgeDrop;
        return face < least ? least : face > most ? most : face;
    }

    // Which page buttons show when all do not fit at the width their words need: those around the open page, with room
    // for an arrow (`arrow` wide, its gap in it) at an end that has more. `first` to `last` (not included).
    struct Tabs {
        s32 mFirst;
        s32 mLast;
        f32 mExtra;  // what each gets beside its need: the page buttons fill the window's width
    };
    inline Tabs tabs(const f32* pNeeds, s32 count, s32 open, f32 room, f32 gap, f32 arrow) {
        Tabs out = {0, count, 0.0f};
        if (count <= 0) {
            return out;
        }
        f32 all = gap * static_cast< f32 >(count - 1);
        for (s32 i = 0; i < count; i++) {
            all += pNeeds[i];
        }
        if (all > room) {
            out.mFirst = open < 0 ? 0 : open < count ? open : count - 1;
            out.mLast = out.mFirst + 1;
            all = pNeeds[out.mFirst];
            for (bool grown = true; grown;) {
                grown = false;
                for (s32 side = 0; side < 2; side++) {
                    // On first, then back: the pages after the open one are the ones turned to next.
                    const s32 next = side == 0 ? out.mLast : out.mFirst - 1;
                    if (next < 0 || next >= count) {
                        continue;
                    }
                    const s32 first = side == 0 ? out.mFirst : next;
                    const s32 last = side == 0 ? next + 1 : out.mLast;
                    const f32 arrows = (first > 0 ? arrow : 0.0f) + (last < count ? arrow : 0.0f);
                    if (all + gap + pNeeds[next] + arrows <= room) {
                        all += gap + pNeeds[next];
                        out.mFirst = first;
                        out.mLast = last;
                        grown = true;
                    }
                }
            }
            all += (out.mFirst > 0 ? arrow : 0.0f) + (out.mLast < count ? arrow : 0.0f);
        }
        out.mExtra = room > all ? (room - all) / static_cast< f32 >(out.mLast - out.mFirst) : 0.0f;
        return out;
    }

    // A window's answers in a row `room` wide (their gaps left out): all the same width where each one's word fits it,
    // else each as wide as its word needs and an even share of what is left. The narrowing when even that is too wide.
    inline f32 share(const f32* pNeeds, s32 count, f32 room, f32* pWidths) {
        f32 all = 0.0f;
        f32 most = 0.0f;
        for (s32 i = 0; i < count; i++) {
            all += pNeeds[i];
            most = pNeeds[i] > most ? pNeeds[i] : most;
        }
        const f32 same = count > 0 ? room / static_cast< f32 >(count) : 0.0f;
        const f32 narrow = all > room && all > 0.0f ? room / all : 1.0f;
        for (s32 i = 0; i < count; i++) {
            pWidths[i] = most <= same ? same : all > room ? pNeeds[i] * narrow : pNeeds[i] + (room - all) / static_cast< f32 >(count);
        }
        return narrow;
    }

    // A scroll bar `high` high from `top` down, for a list that scrolls `over` past what its `seen` height shows.
    const f32 cThumbLeast = 26.0f;
    const f32 cBarWidth = 7.0f;
    const f32 cBarReach = 12.0f;  // on each side of its middle the pointer has it
    inline f32 thumbHeight(f32 high, f32 seen, f32 over) {
        const f32 part = seen + over > 0.0f ? high * seen / (seen + over) : high;
        return part > cThumbLeast ? part : cThumbLeast < high ? cThumbLeast : high;
    }
    // The thumb's middle with the list scrolled `scroll`, and the scroll that puts it at `y`.
    inline f32 thumbMiddle(f32 top, f32 high, f32 thumb, f32 over, f32 scroll) {
        const f32 at = over > 0.0f ? scroll / over : 0.0f;
        return top - thumb * 0.5f - (high - thumb) * (at < 0.0f ? 0.0f : at > 1.0f ? 1.0f : at);
    }
    inline f32 scrollAt(f32 top, f32 high, f32 thumb, f32 over, f32 y) {
        const f32 run = high - thumb;
        const f32 at = run > 0.0f ? (top - thumb * 0.5f - y) / run : 0.0f;
        return over * (at < 0.0f ? 0.0f : at > 1.0f ? 1.0f : at);
    }

    // An update's notice, its window's middle at 0 and up positive: its head `head` high, its notes in a well (a panel set
    // into the window), and its answers `answers` high with the margin under them. `content` is the notes' height with
    // the well's padding above and below them; 0 for none, and no well. The window is `least` high at the least and grows
    // to `most`; notes too long for that scroll `mOver` under the well's edges.
    const f32 cNoticeGap = 12.0f;      // the well from the answers
    const f32 cNoticeHeadGap = 9.0f;   // and from the head's line, whose letters are lower than it: as far to the eye
    const f32 cWellPadX = 15.0f;   // the notes from the well's sides, and from its top and foot at the scroll's ends
    const f32 cWellPadY = 8.0f;
    const f32 cWellRadius = 10.0f;
    const f32 cWellEdge = 1.0f;    // its line round it, which the notes scroll under
    const f32 cWellBarInset = 10.0f;  // their scroll bar from its right, its top and its foot
    const f32 cWellLeast = 32.0f;  // it holds a line of notes on any screen
    const f32 cBarGutter = cBarWidth + 10.0f;  // what the notes leave their scroll bar
    // Its window's width on a screen `screen` wide: three answers side by side, each with its words whole (German's Skip
    // this version is the longest), and no wider than the screen's margins leave.
    const f32 cNoticeWidth = 540.0f;
    inline f32 noticeWidth(f32 screen) {
        const f32 room = screen - cMargin * 2.0f;
        return room < cNoticeWidth ? room : cNoticeWidth;
    }
    // How wide the notes' lines run in a well `well` wide, and their scroll bar's middle from the well's middle.
    inline f32 noticeTextWidth(f32 well, bool scrolls) {
        return well - cWellPadX * 2.0f - (scrolls ? cBarGutter : 0.0f);
    }
    inline f32 noticeBarX(f32 well) {
        return well * 0.5f - cWellBarInset - cBarWidth * 0.5f;
    }
    // The highest the well gets in a window `most` high.
    inline f32 noticeWellMost(f32 most, f32 pad, f32 head, f32 answers) {
        const f32 room = most - pad - head - cNoticeHeadGap - cNoticeGap - answers;
        return room > cWellLeast ? room : cWellLeast;
    }
    struct Notice {
        f32 mHeight;
        f32 mHeadY;    // the head's middle
        f32 mTop;      // the well
        f32 mBottom;
        f32 mTextTop;  // the notes' first line's top with nothing scrolled
        f32 mOver;
    };
    inline Notice notice(f32 least, f32 most, f32 pad, f32 head, f32 answers, f32 content) {
        const bool notes = content > 0.0f;
        const f32 around = pad + head + answers + cNoticeGap + (notes ? cNoticeHeadGap : 0.0f);
        const f32 room = noticeWellMost(most, pad, head, answers);
        const f32 shown = content < room ? content : room;
        const f32 needed = around + (notes ? shown : 0.0f);
        Notice out;
        out.mHeight = needed > least ? needed : least;
        // With notes the head and the answers keep their places and the well fills what is between; without, the head is in
        // the middle of what the answers leave.
        out.mHeadY = (notes ? out.mHeight : needed) * 0.5f - pad - head * 0.5f;
        out.mTop = out.mHeadY - head * 0.5f - cNoticeHeadGap;
        out.mBottom = notes ? -out.mHeight * 0.5f + answers + cNoticeGap : out.mTop;
        out.mOver = notes ? content - shown : 0.0f;
        // Short notes in the middle of a well higher than they are.
        out.mTextTop = out.mTop - (notes ? cWellPadY + (out.mTop - out.mBottom - shown) * 0.5f : 0.0f);
        return out;
    }
    // Its notes' scroll, held to their ends.
    inline f32 noticeScroll(f32 scroll, f32 over) {
        return scroll < 0.0f ? 0.0f : scroll > over ? over : scroll;
    }
}  // namespace NebulaSettingsLayout
