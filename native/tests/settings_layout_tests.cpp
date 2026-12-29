// The settings menu's measures and colours (NebulaSettingsLayout.hpp, NebulaSettingsPalette.hpp): nine or ten whole rows
// on a 16:9 screen, room for a finger where the screen is touched, the page buttons that show, the answers' widths, the
// scroll bar's thumb under the pointer, and every text at least 4.5 to 1 against the darkest of what it is drawn on.
#include "Game/Screen/NebulaSettingsLayout.hpp"
#include "Game/Screen/NebulaSettingsPalette.hpp"

#include <cmath>
#include <cstdio>
#include <initializer_list>

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pWhat, double a = 0.0, double b = 0.0) {
        if (!ok) {
            sFailures++;
            std::fprintf(stderr, "FAIL: %s (%.3f, %.3f)\n", pWhat, a, b);
        }
    }

    double channel(u32 color, int shift) {
        const double c = static_cast< double >(color >> shift & 0xFF) / 255.0;
        return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    }

    double luminance(u32 color) {
        return 0.2126 * channel(color, 24) + 0.7152 * channel(color, 16) + 0.0722 * channel(color, 8);
    }

    double contrast(u32 a, u32 b) {
        const double la = luminance(a) + 0.05;
        const double lb = luminance(b) + 0.05;
        return la > lb ? la / lb : lb / la;
    }

    // `over` with its alpha on an opaque `under`.
    u32 blend(u32 over, u32 under) {
        const double alpha = static_cast< double >(over & 0xFF) / 255.0;
        u32 out = 0xFF;
        for (int shift = 8; shift < 32; shift += 8) {
            const double c = (over >> shift & 0xFF) * alpha + (under >> shift & 0xFF) * (1.0 - alpha);
            out |= static_cast< u32 >(c) << shift;
        }
        return out;
    }
}  // namespace

int main() {
    using namespace NebulaSettingsLayout;
    // The rows: the screen is 456 high whatever its shape; the menu's text size divides it.
    {
        const f32 room = 456.0f - around();
        const Rows usual = rows(room, leastRow(false, 2.37f, room));
        expect(usual.mCount >= 8 && usual.mCount <= 9, "eight or nine rows show", usual.mCount);
        expect(usual.mHeight >= 35.0f && usual.mHeight <= 40.0f, "each near three times its text's size high", usual.mHeight);
        expect(std::fabs(usual.mHeight * usual.mCount - room) < 0.01f, "whole, filling the list", usual.mHeight * usual.mCount, room);
        for (f32 zoom = 1.0f; zoom <= 1.8f; zoom += 0.1f) {
            const f32 high = 456.0f / zoom - around();
            for (f32 wide = 480.0f; wide <= 1400.0f; wide += 92.0f) {
                const f32 dpUnit = wide / 810.0f * zoom;
                const f32 least = leastRow(true, dpUnit, high);
                const Rows touched = rows(high, least);
                expect(touched.mHeight * dpUnit >= cRowTouchDp - 0.01f || touched.mCount <= 3, "a row under a finger is 44 dp high",
                       touched.mHeight * dpUnit, touched.mCount);
                expect(touched.mHeight >= cRowLeast - 0.01f || high < cRowLeast * 3.0f, "and never lower than another", touched.mHeight, high);
            }
        }
        expect(rows(40.0f, cRowLeast).mCount == 1, "a list too low for two rows shows one");
        // The window's title asks no more height than when rows were 31.5 and it took ten (315): a 4:3 screen of 720 lines
        // kept it then (mod test safestart/6606), and a 16:9 one did not.
        expect(cRowLeast * cTitledRows <= 31.5f * 10.0f + 0.01f && cRowLeast * (cTitledRows + 1.0f) > 31.5f * 10.0f,
               "the title's rows take the room ten rows of 31.5 took", cRowLeast * cTitledRows, cTitledRows);
    }
    // A row's own buttons inside its card: chosen and grown, a button and its edge stay clear of the card's ring by a unit
    // above and below, and its inset above and below is the inset at the card's right end (within 1), on every row a
    // window can have without a finger; under a finger (taller rows) it stays inside.
    {
        const f32 most = 38.0f;  // NebulaSettingsMenu.cpp cRowButtonMost
        for (s32 touch = 0; touch < 2; touch++) {
            for (f32 zoom = 1.0f; zoom <= 1.8f; zoom += 0.1f) {
                const f32 high = 456.0f / zoom - around();
                for (f32 wide = 480.0f; wide <= 1400.0f; wide += 46.0f) {
                    const f32 dpUnit = wide / 810.0f * zoom;
                    const f32 rowHeight = rows(high, leastRow(touch == 1, dpUnit, high)).mHeight;
                    const f32 card = rowHeight - cRowGap;
                    const f32 face = rowButton(rowHeight, 18.0f, most);
                    const f32 drawn = (face + cEdgeDrop) * cFocusGrow;
                    expect(drawn <= card - cRingWidth * 2.0f - 2.0f, "a chosen row button clears the card's ring", drawn, card);
                    const f32 vertical = (card - face - cEdgeDrop) * 0.5f;
                    if (touch == 0) {
                        expect(std::fabs(vertical - cRowCardInset) <= 1.0f, "a row button's inset is the same above, below and at the right",
                               vertical, cRowCardInset);
                    }
                }
            }
        }
        expect(cRowCardRadius - cRowCardInset > 0.0f, "a row button's corners round inside the card's");
    }
    // The page buttons.
    {
        const f32 needs[9] = {70.0f, 80.0f, 90.0f, 60.0f, 85.0f, 130.0f, 60.0f, 75.0f, 95.0f};
        const Tabs all = tabs(needs, 8, 3, 742.0f, 5.0f, 20.0f);
        expect(all.mFirst == 0 && all.mLast == 8 && all.mExtra > 0.0f, "they all show where they fit", all.mFirst, all.mLast);
        f32 used = 7.0f * 5.0f;
        for (int i = 0; i < 8; i++) {
            used += needs[i] + all.mExtra;
        }
        expect(std::fabs(used - 742.0f) < 0.01f, "and fill the window's width", used);
        for (int count = 1; count <= 9; count++) {
            for (int open = 0; open < count; open++) {
                for (f32 room = 150.0f; room < 800.0f; room += 37.0f) {
                    const Tabs some = tabs(needs, count, open, room, 5.0f, 20.0f);
                    expect(some.mFirst <= open && some.mLast > open, "the open page's button shows", open, room);
                    f32 width = 5.0f * static_cast< f32 >(some.mLast - some.mFirst - 1) + (some.mFirst > 0 ? 20.0f : 0.0f) +
                                (some.mLast < count ? 20.0f : 0.0f);
                    for (int i = some.mFirst; i < some.mLast; i++) {
                        width += needs[i] + some.mExtra;
                    }
                    expect(width <= room + 0.01f || some.mLast - some.mFirst == 1, "the ones that show fit, each word whole", width, room);
                    expect(some.mExtra >= 0.0f, "none is narrower than its word", some.mExtra);
                }
            }
        }
    }
    // The answers.
    {
        f32 widths[4];
        const f32 even[3] = {100.0f, 90.0f, 80.0f};
        expect(share(even, 3, 330.0f, widths) == 1.0f && widths[0] == 110.0f && widths[2] == 110.0f, "answers that fit alike are alike");
        const f32 odd[3] = {160.0f, 60.0f, 60.0f};
        expect(share(odd, 3, 310.0f, widths) == 1.0f && widths[0] == 170.0f && widths[1] == 70.0f, "a long one takes what it needs", widths[0], widths[1]);
        expect(share(odd, 3, 140.0f, widths) == 0.5f && widths[0] == 80.0f, "only a window too narrow for all makes them smaller", widths[0]);
    }
    // The scroll bar: the thumb's ends at the track's, and the list where the thumb is let go.
    {
        const f32 top = 120.0f;
        const f32 high = 300.0f;
        for (f32 over = 10.0f; over < 9000.0f; over *= 2.3f) {
            const f32 thumb = thumbHeight(high, high, over);
            expect(thumb >= cThumbLeast && thumb < high, "the thumb can be taken and moved", thumb, over);
            expect(std::fabs(thumbMiddle(top, high, thumb, over, 0.0f) + thumb * 0.5f - top) < 0.01f, "at the list's top it is at the track's");
            expect(std::fabs(thumbMiddle(top, high, thumb, over, over) - thumb * 0.5f - (top - high)) < 0.01f, "at its end at the track's");
            for (f32 at = 0.0f; at <= 1.0f; at += 0.125f) {
                const f32 y = thumbMiddle(top, high, thumb, over, over * at);
                expect(std::fabs(scrollAt(top, high, thumb, over, y) - over * at) < over * 0.001f + 0.01f, "the list follows the thumb", over, at);
            }
            expect(scrollAt(top, high, thumb, over, top + 500.0f) == 0.0f && scrollAt(top, high, thumb, over, top - 900.0f) == over,
                   "past the track's ends the list stops at its own");
        }
    }
    // An update's notice (its window's middle at 0, up positive): head, well and answers never lie over each other, the
    // window stays on the screen, and the notes scroll from their first line to their last, no further.
    {
        const f32 pad = 22.0f, answers = 52.0f, least = 180.0f;
        for (f32 screen = 260.0f; screen <= 608.0f; screen += 29.0f) {
            for (f32 head = 17.0f; head <= 60.0f; head += 19.0f) {
                for (const f32 content : {0.0f, 36.25f, 97.3f, 150.0f, 211.7f, 305.0f, 420.4f, 1230.0f}) {
                    const f32 most = screen - cMargin * 2.0f;
                    const Notice at = notice(least, most, pad, head, answers, content);
                    const f32 top = at.mHeight * 0.5f;
                    const f32 answersTop = -top + answers;
                    expect(at.mHeight >= least && at.mHeight <= most + 0.01f, "a notice's window on the screen", at.mHeight, most);
                    expect(at.mHeadY + head * 0.5f <= top - pad + 0.01f, "its head under the window's edge", at.mHeadY, top);
                    if (content == 0.0f) {
                        expect(at.mTop == at.mBottom && at.mOver == 0.0f, "no notes, no well", at.mTop, at.mBottom);
                        continue;
                    }
                    const f32 well = at.mTop - at.mBottom;
                    expect(std::fabs(at.mHeadY - head * 0.5f - cNoticeHeadGap - at.mTop) < 0.01f, "the well right under the head", at.mTop, at.mHeadY);
                    expect(std::fabs(at.mBottom - answersTop - cNoticeGap) < 0.01f, "and right over the answers", at.mBottom, answersTop);
                    expect(at.mOver >= 0.0f && (at.mOver > 0.0f) == (content > well + 0.001f), "it scrolls what it does not show", at.mOver, content);
                    expect(at.mOver == 0.0f || std::fabs(at.mHeight - most) < 0.01f, "only on a window as high as the screen allows", at.mHeight, most);
                    // The first line's top and the last one's foot are as far from the well's edges at both ends of the scroll.
                    const f32 above = at.mTop - at.mTextTop;
                    const f32 below = at.mTextTop + at.mOver - (content - cWellPadY * 2.0f) - at.mBottom;
                    expect(above >= cWellPadY - 0.01f && std::fabs(above - below) < 0.01f, "the last line comes whole into the well", above, below);
                    for (f32 asked = -400.0f; asked <= 2400.0f; asked += 6.7f) {
                        const f32 scroll = noticeScroll(asked, at.mOver);
                        expect(scroll >= 0.0f && scroll <= at.mOver, "the notes' scroll between its ends", scroll, at.mOver);
                        expect(asked < 0.0f || asked > at.mOver || scroll == asked, "and anywhere between them", scroll, asked);
                    }
                }
            }
        }
        expect(notice(least, 432.0f, pad, 17.0f, answers, 36.25f).mHeight == least, "one line keeps the window's least height");
        // Across the well: the scroll bar inside its right edge, and the notes never under it.
        for (const f32 well : {496.0f, 460.0f, 400.0f}) {
            const f32 bar = noticeBarX(well);
            const f32 right = -well * 0.5f + cWellPadX + noticeTextWidth(well, true);
            expect(std::fabs(well * 0.5f - (bar + cBarWidth * 0.5f) - cWellBarInset) < 0.01f, "the bar inside the well's right edge", bar, well);
            expect(bar - cBarWidth * 0.5f - right >= 9.99f, "the notes clear of their scroll bar", right, bar);
            expect(std::fabs(noticeTextWidth(well, false) - (well - cWellPadX * 2.0f)) < 0.01f, "the whole well without one", well, well);
        }
        // Its answers side by side: Update, Skip this version, Later, as wide as their words need (in the menu's units, the
        // disc's font: tools/settings_fit.py measures every language), on the screens 16:9, 4:3, 20:9 and the narrowest.
        const f32 english[3] = {32.7f, 76.0f, 24.3f};
        const f32 german[3] = {59.5f, 125.8f, 30.6f};  // the longest
        for (const f32* const words : {english, german}) {
            for (const f32 screen : {810.0f, 608.0f, 1013.0f, 540.0f, 504.0f}) {
                for (const s32 count : {3, 2}) {
                    f32 needs[3];
                    f32 widths[3];
                    for (s32 i = 0; i < count; i++) {
                        needs[i] = words[3 - count + i] + 32.0f;
                    }
                    const f32 wide = noticeWidth(screen);
                    const f32 room = wide - 44.0f - 10.0f * static_cast< f32 >(count - 1);
                    expect(share(needs, count, room, widths) == 1.0f, "the notice's words whole, at their full size", wide, screen);
                    expect(wide <= screen - cMargin * 2.0f && wide <= cNoticeWidth, "the notice between the screen's margins", wide, screen);
                    f32 used = 0.0f;
                    for (s32 i = 0; i < count; i++) {
                        expect(widths[i] >= needs[i], "an answer as wide as its word", widths[i], needs[i]);
                        used += widths[i];
                    }
                    expect(std::fabs(used - room) < 0.01f, "the answers fill the notice's width", used, room);
                    expect(screen < 608.0f || (widths[0] == widths[1] && widths[count - 1] == widths[0]), "all alike at 16:9, 4:3 and 20:9", widths[0], screen);
                }
            }
        }
    }
    // The colours.
    {
        using namespace NebulaSettingsPalette;
        const u32 row = blend(cFrameFill, cWindowArt);
        const u32 fixedRow = blend(cFrameFixed, cWindowArt);
        const u32 offPlate = blend((cButtonArt & 0xFFFFFF00) | static_cast< u32 >(cOffPlate * 255.0f), cWindowArt);
        struct Pair {
            const char* mName;
            u32 mText;
            u32 mUnder;
            double mLeast;
        };
        // Standard: a text 4.5 to 1 (AA), a mark 3 to 1. HIGH CONTRAST: a text 7 to 1 (AAA), a mark 4.5 to 1.
        for (int set = 0; set < 2; set++) {
            const bool high = set == 1;
            const Inks& k = inks(high);
            const double text = high ? 7.0 : 4.5;
            const double mark = high ? 4.5 : 3.0;
            const Pair pairs[] = {
                {"a row's text", k.mText, row, text},
                {"a fixed row's text", k.mText, fixedRow, text},
                {"the chosen row's text", k.mText, cHighlightFill, text},
                {"a title on the window", k.mText, cWindowArt, text},
                {"a fixed row's value", k.mDisabled, fixedRow, text},
                {"the chosen fixed row's value", k.mDisabled, cHighlightFill, text},
                {"a hint that does nothing now", k.mDisabled, cWindowArt, text},
                {"the line under the list", k.mSubText, cWindowArt, text},
                {"a heading", k.mAccent, cWindowArt, text},
                {"the open page's name", k.mAccent, cButtonArt, text},
                {"an arrow", k.mAccent, cRowButtonFill, text},
                {"a warning on the window", k.mWarning, cWindowArt, text},
                {"a shared binding", k.mWarning, row, text},
                {"a button's word", k.mButtonText, cButtonArt, text},
                {"a row button's word", k.mButtonText, cRowButtonFill, text},
                {"a row button's word, lit", k.mButtonText, cRowButtonLit, text},
                {"an unavailable row button's word", k.mButtonOffText, cRowButtonOff, text},
                {"an unavailable button's word", k.mButtonOffText, offPlate, text},
                {"a changed row's mark", k.mChanged, row, mark},
                {"a changed fixed row's mark", k.mChanged, fixedRow, mark},
                {"the ring round what is chosen, on its fill", k.mHighlightRing, cHighlightFill, mark},
                {"the ring round what is chosen, on the window", k.mHighlightRing, cWindowArt, mark},
                {"the ring round what is chosen, on a row", k.mHighlightRing, row, mark},
                {"the ring round a chosen button", k.mHighlightRing, cRowButtonFill, mark},
                {"the scroll bar's thumb", k.mThumb, cWindowArt, mark},
                {"the thumb under the pointer", k.mThumbLit, cWindowArt, mark},
            };
            for (const Pair& rPair : pairs) {
                expect(contrast(rPair.mText, rPair.mUnder) >= rPair.mLeast, rPair.mName, contrast(rPair.mText, rPair.mUnder),
                       rPair.mLeast);
            }
        }
        expect(&inks(false) == &cStandardInks && cStandardInks.mText == cText && cStandardInks.mThumbLit == cThumbLit,
               "the standard set is the palette's own colours", 0.0, 0.0);
    }
    if (sFailures == 0) {
        std::puts("settings layout: all passed");
    }
    return sFailures == 0 ? 0 : 1;
}
