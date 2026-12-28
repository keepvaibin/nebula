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

    // An update's notice, its window's middle at 0 and up positive: its head `head` high, `lines` lines of notes `pitch`
    // apart, and its answers `answers` high with the margin under them. The window is `least` high at the least and grows
    // to `most`; notes too long for that show as many whole lines as fit, and scroll `mOver`.
    const f32 cNoticeGap = 12.0f;  // the notes from the head and from the answers
    // Its window's width on a screen `screen` wide: three answers side by side, each with its words whole (German's Skip
    // this version is the longest), and no wider than the screen's margins leave.
    const f32 cNoticeWidth = 540.0f;
    inline f32 noticeWidth(f32 screen) {
        const f32 room = screen - cMargin * 2.0f;
        return room < cNoticeWidth ? room : cNoticeWidth;
    }
    struct Notice {
        f32 mHeight;
        f32 mHeadY;   // the head's middle
        f32 mTop;     // the notes' box
        f32 mBottom;
        f32 mOver;
    };
    inline Notice notice(f32 least, f32 most, f32 pad, f32 head, f32 answers, s32 lines, f32 pitch) {
        const f32 around = pad + head + answers + cNoticeGap * (lines > 0 ? 2.0f : 1.0f);
        const s32 room = static_cast< s32 >((most - around) / pitch + 0.001f);
        const s32 fits = room > 1 ? room : 1;
        const s32 shown = lines < fits ? lines : fits;
        const f32 needed = around + pitch * static_cast< f32 >(shown);
        Notice out;
        out.mHeight = needed > least ? needed : least;
        out.mHeadY = needed * 0.5f - pad - head * 0.5f;
        out.mTop = out.mHeadY - head * 0.5f - cNoticeGap;
        out.mBottom = out.mTop - pitch * static_cast< f32 >(shown);
        out.mOver = pitch * static_cast< f32 >(lines - shown);
        return out;
    }
    // Its notes' scroll, held to their ends; at rest no line is cut at the box's edges.
    inline f32 noticeScroll(f32 scroll, f32 over, f32 pitch, bool moving) {
        const f32 held = scroll < 0.0f ? 0.0f : scroll > over ? over : scroll;
        return moving ? held : pitch * static_cast< f32 >(static_cast< s32 >(held / pitch + 0.5f));
    }
}  // namespace NebulaSettingsLayout
