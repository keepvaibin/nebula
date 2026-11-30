// SPDX-License-Identifier: GPL-3.0-only
// A window over a ring (Game/Util/RingWindow.hpp, P-237: FootPrint's fade window of 10): on every ring of 1 to 40 slots
// and from every first slot, each slot of the window is inside the ring and taken at most once; on a ring of 10 or more
// the window is the 10 slots from the first, as the fade has always read them.
#include "Game/Util/RingWindow.hpp"

#include <stdio.h>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat, s32 ringNum, s32 first) {
        if (!ok) {
            printf("FAIL %s (a ring of %d, from %d)\n", pWhat, static_cast< int >(ringNum), static_cast< int >(first));
            sFailures++;
        }
    }
}  // namespace

int main() {
    const s32 window = 10;
    for (s32 ringNum = 1; ringNum <= 40; ringNum++) {
        for (s32 first = 0; first < ringNum; first++) {
            const RingWindow ring(first, window, ringNum);
            expect(ring.num() == (ringNum < window ? ringNum : window), "the window is 10 slots, or the whole ring", ringNum, first);
            bool inside = true;
            bool once = true;
            bool inOrder = true;
            int taken[40] = {};
            for (s32 i = 0; i < ring.num(); i++) {
                const s32 slot = ring.slot(i);
                if (slot < 0 || slot >= ringNum) {
                    inside = false;
                    continue;
                }
                once = once && taken[slot]++ == 0;
                inOrder = inOrder && slot == (first + i) % ringNum;
            }
            expect(inside, "every slot is inside the ring", ringNum, first);
            expect(once, "no slot is taken twice", ringNum, first);
            expect(inOrder, "the slots follow the first, wrapping at the ring's end", ringNum, first);
        }
    }
    expect(RingWindow(0, window, 0).num() == 0, "a ring of no slots has no window", 0, 0);

    if (sFailures != 0) {
        printf("ring_window_tests: %d failure(s)\n", sFailures);
        return 1;
    }
    printf("ring_window_tests: pass\n");
    return 0;
}
