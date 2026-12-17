// The settings menu's measures and colours (NebulaSettingsLayout.hpp, NebulaSettingsPalette.hpp): nine or ten whole rows
// on a 16:9 screen, room for a finger where the screen is touched, the page buttons that show, the answers' widths, the
// scroll bar's thumb under the pointer, and every text at least 4.5 to 1 against the darkest of what it is drawn on.
#include "Game/Screen/NebulaSettingsLayout.hpp"
#include "Game/Screen/NebulaSettingsPalette.hpp"

#include <cmath>
#include <cstdio>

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
        expect(usual.mCount >= 9 && usual.mCount <= 10, "nine or ten rows show", usual.mCount);
        expect(usual.mHeight >= 31.0f && usual.mHeight <= 36.0f, "each a little over twice its text's size high", usual.mHeight);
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
        const Pair pairs[] = {
            {"a row's text", cText, row, 4.5},
            {"a fixed row's text", cText, fixedRow, 4.5},
            {"the chosen row's text", cText, cHighlightFill, 4.5},
            {"a title on the window", cText, cWindowArt, 4.5},
            {"a fixed row's value", cDisabled, fixedRow, 4.5},
            {"the chosen fixed row's value", cDisabled, cHighlightFill, 4.5},
            {"a hint that does nothing now", cDisabled, cWindowArt, 4.5},
            {"the line under the list", cSubText, cWindowArt, 4.5},
            {"a heading", cAccent, cWindowArt, 4.5},
            {"the open page's name", cAccent, cButtonArt, 4.5},
            {"an arrow", cAccent, cRowButtonFill, 4.5},
            {"a warning on the window", cWarning, cWindowArt, 4.5},
            {"a shared binding", cWarning, row, 4.5},
            {"a button's word", cButtonText, cButtonArt, 4.5},
            {"a row button's word", cButtonText, cRowButtonFill, 4.5},
            {"a row button's word, lit", cButtonText, cRowButtonLit, 4.5},
            {"an unavailable row button's word", cButtonOffText, cRowButtonOff, 4.5},
            {"an unavailable button's word", cButtonOffText, offPlate, 4.5},
            {"a changed row's mark", cChanged, row, 3.0},
            {"a changed fixed row's mark", cChanged, fixedRow, 3.0},
            {"the ring round what is chosen, on its fill", cHighlightRing, cHighlightFill, 3.0},
            {"the ring round what is chosen, on the window", cHighlightRing, cWindowArt, 3.0},
            {"the ring round what is chosen, on a row", cHighlightRing, row, 3.0},
            {"the ring round a chosen button", cHighlightRing, cRowButtonFill, 3.0},
            {"the scroll bar's thumb", cThumb, cWindowArt, 3.0},
            {"the thumb under the pointer", cThumbLit, cWindowArt, 3.0},
        };
        for (const Pair& rPair : pairs) {
            expect(contrast(rPair.mText, rPair.mUnder) >= rPair.mLeast, rPair.mName, contrast(rPair.mText, rPair.mUnder), rPair.mLeast);
        }
    }
    if (sFailures == 0) {
        std::puts("settings layout: all passed");
    }
    return sFailures == 0 ? 0 : 1;
}
