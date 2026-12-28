// SPDX-License-Identifier: GPL-3.0-only
// Where the screenshot's card stands (Game/Screen/NebulaAchievementToast.hpp): from under the screen's edge to its margin
// over it, and above the achievement's card while that one is up, whichever comes or goes first, never over it.
#include "Game/Screen/NebulaAchievementToast.hpp"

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
                lift = NebulaScreenshotToast::follow(lift, topOf(other));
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
    expect(near(NebulaScreenshotToast::follow(10.0f, 72.0f), 72.0f), "up with the other card at once");
    const f32 soft = NebulaScreenshotToast::follow(72.0f, 0.0f);
    expect(soft > 40.0f && soft < 72.0f, "down after it softly");
    if (sFailures == 0) {
        printf("toast stack: every case holds\n");
    }
    return sFailures == 0 ? 0 : 1;
}
