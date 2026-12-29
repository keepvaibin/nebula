// SPDX-License-Identifier: GPL-3.0-only
// The screenshot's card (Game/Screen/NebulaAchievementToast.hpp): how its camera and lines are laid out in it, and where it
// stands: from under the screen's edge to its margin over it, above the achievement's card while that one is up, whichever
// comes or goes first, and clear of the version, the counters and the buttons the screen shows there.
#include "Game/Screen/NebulaAchievementToast.hpp"
#include "Game/Screen/NebulaSettingsLayout.hpp"

#include <math.h>
#include <stdio.h>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    bool near(f32 a, f32 b) {
        return fabsf(a - b) < 0.001f;
    }

    const f32 cHeight = 80.0f;  // the screenshot's card
    const f32 cOther = 64.0f;   // the achievement's
    const f32 cMargin = 8.0f;

    f32 edge(f32 rise, f32 lift) {
        return NebulaScreenshotToast::lowerEdge(rise, cHeight, cMargin, lift);
    }

    // A card's rise at `step` of 24 up or 16 down, past 1 on its way as the cards ease.
    f32 up(s32 step) {
        const f32 u = (step < 24 ? step / 24.0f : 1.0f) - 1.0f;
        return 1.0f + u * u * (2.2f * u + 1.2f);
    }
    f32 down(s32 step) {
        const f32 t = step < 16 ? step / 16.0f : 1.0f;
        return 1.0f - t * t * t;
    }
    // The achievement's card's top at a rise (NebulaAchievementToast::place, getTop).
    f32 topOf(f32 rise) {
        const f32 top = rise * (cOther + cMargin);
        return top > 0.0f ? top : 0.0f;
    }

    // Two and three lines of every length and size: the same blue left and right, over and under the lines, and between each
    // two; the camera's middle and the lines' the card's.
    void testPlan() {
        const f32 edge = 20.0f;
        const f32 gap = 12.0f;
        const f32 beside = 14.0f;
        bool across = true;
        bool down = true;
        bool rhythm = true;
        bool holds = true;
        for (s32 num = 2; num <= 3; num++) {
            for (f32 widest = 60.0f; widest <= 224.0f; widest += 7.5f) {
                for (f32 first = 9.0f; first <= 17.0f; first += 1.0f) {
                    const f32 capitals[3] = {first, 11.4f, 8.8f};
                    const NebulaScreenshotToast::Plan plan = NebulaScreenshotToast::plan(capitals, num, widest, 56.0f, 47.0f, edge, gap, beside);
                    const f32 left = plan.mCamera - 28.0f + plan.mWidth * 0.5f;
                    const f32 right = plan.mWidth * 0.5f - (plan.mText + widest);
                    across = across && near(left, right) && near(left, edge) && near(plan.mText - (plan.mCamera + 28.0f), beside);
                    const f32 over = plan.mHeight * 0.5f - plan.mTop[0];
                    const f32 under = plan.mHeight * 0.5f + plan.mTop[num - 1] - capitals[num - 1];
                    down = down && near(over, under) && over >= edge - 0.001f;
                    for (s32 i = 1; i < num; i++) {
                        rhythm = rhythm && near(plan.mTop[i - 1] - capitals[i - 1] - plan.mTop[i], gap);
                    }
                    holds = holds && plan.mHeight >= 47.0f + edge * 2.0f - 0.001f;
                }
            }
        }
        expect(across, "as much blue left of the camera as right of the longest line");
        expect(down, "as much blue over the first line as under the last");
        expect(rhythm, "the same space between each two lines");
        expect(holds, "the camera has its space over and under it with two short lines");
    }

    typedef NebulaScreenshotToast::Box Box;

    // An update's notice, laid as the menu lays it (placeHome), with two and three answers, however long its notes: the card
    // is clear of every answer, in the corner where there is room beside or under them, else right over their row.
    void testNotice() {
        namespace Menu = NebulaSettingsLayout;
        const f32 english[3] = {32.7f, 76.0f, 24.3f};
        const f32 german[3] = {59.5f, 125.8f, 30.6f};
        const f32* const languages[] = {english, german};
        const f32 cardWidth = 211.0f;
        const f32 cardHeight = 60.0f;
        const s32 longest = 60;
        // The canvas and the menu's size: 16:9 and 4:3, each also in a small window, where the menu grows; 20:9, 21:9, 32:9.
        const struct {
            f32 mWidth;
            f32 mHeight;
            f32 mZoom;
            bool mBeside;
        } screens[] = {{811.0f, 456.0f, 1.0f, false},  {811.0f, 456.0f, 1.31f, false}, {811.0f, 608.0f, 1.0f, false}, {811.0f, 608.0f, 1.31f, false},
                       {1013.0f, 456.0f, 1.0f, true}, {1081.0f, 456.0f, 1.0f, true},  {1621.0f, 456.0f, 1.0f, true}};
        bool clear = true;
        bool lowest = true;
        bool over = true;
        bool beside = true;
        for (const auto& rScreen : screens) {
            for (const f32* const words : languages) {
                for (s32 count = 2; count <= 3; count++) {
                    for (s32 lines = 0; lines <= longest; lines++) {
                        const f32 menuHeight = rScreen.mHeight / rScreen.mZoom;
                        const f32 wide = Menu::noticeWidth(rScreen.mWidth / rScreen.mZoom);
                        const f32 high = Menu::notice(180.0f, menuHeight - Menu::cMargin * 2.0f, 22.0f, 17.0f, 52.0f, lines > 0 ? static_cast< f32 >(lines) * 20.25f + 16.0f : 0.0f).mHeight;
                        f32 needs[3];
                        f32 widths[3];
                        for (s32 i = 0; i < count; i++) {
                            needs[i] = words[3 - count + i] + 32.0f;
                        }
                        (void)Menu::share(needs, count, wide - 44.0f - 10.0f * static_cast< f32 >(count - 1), widths);
                        Box answers[3];
                        f32 from = -wide * 0.5f + 22.0f;
                        for (s32 i = 0; i < count; i++) {
                            answers[i] = NebulaScreenshotToast::buttonBox(from + widths[i] * 0.5f, -high * 0.5f + 37.0f, widths[i], 30.0f, menuHeight, rScreen.mZoom);
                            from += widths[i] + 10.0f;
                        }
                        const f32 right = rScreen.mWidth * 0.5f - cMargin;
                        const f32 floor = NebulaScreenshotToast::standOn(answers, count, right - cardWidth, right, cardHeight, cMargin, rScreen.mHeight, 0.0f);
                        // The answers' row: the window's inner margin from its right side and from its foot.
                        const f32 side = (wide * 0.5f - 22.0f) * rScreen.mZoom;
                        const f32 foot = ((menuHeight - high) * 0.5f + 22.0f) * rScreen.mZoom;
                        const f32 top = foot + 30.0f * rScreen.mZoom;
                        const f32 bottom = floor + cMargin;
                        clear = clear && (side <= right - cardWidth || bottom >= top + cMargin - 0.01f || bottom + cardHeight <= foot);
                        lowest = lowest && (floor == 0.0f || fabsf(floor - top) < 0.01f);
                        over = over && (rScreen.mBeside || lines < longest || fabsf(floor - top) < 0.01f);
                        beside = beside && (!rScreen.mBeside || floor == 0.0f);
                    }
                }
            }
        }
        expect(clear, "the card covers no answer of an update's notice");
        expect(lowest, "it stands in the corner or right over the notice's answers");
        expect(over, "over them where long notes bring them down to it");
        expect(beside, "and in the corner where there is room beside the window");
    }

    f32 placeOn(const Box* pBoxes, s32 num, f32 least = 0.0f) {
        return NebulaScreenshotToast::standOn(pBoxes, num, 180.0f, 397.0f, 64.0f, cMargin, 456.0f, least);
    }

    // The boxes as the screens give them at 16:9 (811 x 456 units).
    void testPlace() {
        const Box version = {345.0f, 20.0f, 381.0f, 27.8f};
        const Box apply = {180.0f, 25.0f, 280.0f, 55.0f};
        const Box back = {290.0f, 25.0f, 380.0f, 55.0f};
        const Box coins = {235.0f, 76.0f, 365.0f, 112.0f};
        const Box bits = {285.0f, 36.0f, 365.0f, 68.0f};
        const Box quit = {-168.0f, 119.0f, 168.0f, 195.0f};
        expect(near(placeOn(nullptr, 0), 0.0f), "the screen's edge with nothing in the corner");
        expect(near(placeOn(&version, 1), 27.8f), "over the title's version");
        const Box menu[] = {apply, back};
        expect(near(placeOn(menu, 2), 55.0f), "over Apply and Back");
        const Box paused[] = {quit, coins, bits};
        expect(near(placeOn(paused, 3), 112.0f), "over both counters, beside the pause menu's buttons");
        const Box counters[] = {bits, coins};
        expect(near(placeOn(counters, 2), 112.0f), "in whatever order they are told");
        expect(near(placeOn(counters, 2, 72.0f), 112.0f), "the counters higher than an achievement's card");
        expect(near(placeOn(&bits, 1, 72.0f), 72.0f), "the achievement's card higher than what it covers");
        const Box wide = {-235.0f, 119.0f, 235.0f, 195.0f};
        const Box pausedWide[] = {wide, bits, coins};
        expect(near(placeOn(pausedWide, 3), 195.0f), "over a button the counters would push it onto");
        const Box high = {180.0f, 200.0f, 380.0f, 230.0f};
        expect(near(placeOn(&high, 1), 0.0f), "what is over the card's reach moves nothing");
        const Box aside = {-100.0f, 10.0f, 100.0f, 60.0f};
        expect(near(placeOn(&aside, 1), 0.0f), "nor what is beside it");
        const Box wall = {180.0f, 0.0f, 390.0f, 440.0f};
        expect(near(placeOn(&wall, 1), 0.0f), "a screen without a free place keeps it in the corner");

        // The coin swings 4 units up and down as it waits: the card goes up to its highest and stays there.
        f32 held = 0.0f;
        f32 highest = 0.0f;
        bool still = true;
        for (s32 step = 0; step < 600; step++) {
            const f32 top = 110.0f + 2.0f * sinf(step * 0.05f);
            held = NebulaScreenshotToast::holdTop(held, top, true);
            highest = held > highest ? held : highest;
            still = still && held >= top && held == highest;
        }
        expect(still && highest > 111.9f, "a swinging counter keeps its highest");
        expect(near(NebulaScreenshotToast::holdTop(140.0f, 110.0f, false), 110.0f), "one on its way in or out is taken where it is");
    }
}  // namespace

int main() {
    expect(near(edge(0.0f, 0.0f), -cHeight), "alone, it starts just under the screen");
    expect(near(edge(1.0f, 0.0f), cMargin), "and stands its margin over the edge");
    const f32 top = cOther + cMargin;
    expect(near(edge(1.0f, top), top + cMargin), "over an achievement's card, its margin above that one's top");
    expect(near(edge(0.0f, top), top), "and never lower than that top");

    // The achievement's card comes 0 to 90 steps before or after this one, and goes while it stands or as it leaves.
    bool clear = true;
    bool settled = true;
    for (s32 start = -90; start <= 90; start++) {
        for (s32 stay = 24; stay <= 200; stay += 11) {
            f32 lift = 0.0f;
            for (s32 step = 0; step < 330; step++) {
                const s32 own = step - start;
                const f32 other = own < 0 || own >= stay + 16 ? 0.0f : own < stay ? up(own) : down(own - stay);
                lift = NebulaScreenshotToast::follow(lift, topOf(other), topOf(other));
                const f32 rise = step < 300 ? up(step) : down(step - 300);
                clear = clear && (topOf(other) == 0.0f || edge(rise, lift) >= topOf(other) - 0.001f);
                const bool still = own < 0 || (own >= 24 && own < stay) || own >= stay + 16 + 40;
                if (step == 299 && still) {
                    settled = settled && near(edge(rise, lift), topOf(other) + cMargin);
                }
            }
        }
    }
    expect(clear, "the two never overlap");
    expect(settled, "and it stands its margin over what is under it once all is still");
    expect(near(NebulaScreenshotToast::follow(10.0f, 72.0f, 72.0f), 72.0f), "up with the other card at once");
    const f32 soft = NebulaScreenshotToast::follow(72.0f, 0.0f, 0.0f);
    expect(soft > 40.0f && soft < 72.0f, "down after it softly");
    const f32 rising = NebulaScreenshotToast::follow(10.0f, 72.0f, 0.0f);
    expect(rising > 10.0f && rising < 40.0f, "up over what a screen shows softly");
    expect(near(NebulaScreenshotToast::follow(10.0f, 110.0f, 72.0f), 72.0f), "and never through the other card on the way");
    testPlan();
    testPlace();
    testNotice();
    if (sFailures == 0) {
        printf("toast stack: every case holds\n");
    }
    return sFailures == 0 ? 0 : 1;
}
