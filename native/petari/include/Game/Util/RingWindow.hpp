#pragma once

// A window over a ring of slots (P-237: FootPrint's fade window): up to `window` slots from `first`, wrapping at the
// ring's end, each slot at most once. A window longer than the ring is the whole ring; a ring of no slots has none.
struct RingWindow {
    RingWindow(s32 first, s32 window, s32 ringNum)
        : mFirst(first), mNum(ringNum <= 0 || window <= 0 ? 0 : (window < ringNum ? window : ringNum)), mRingNum(ringNum) {
    }

    // The window's slots: slot(0) to slot(num() - 1).
    s32 num() const {
        return mNum;
    }

    // The ring's slot of the window's at-th; first is a slot of the ring (0 to ringNum - 1).
    s32 slot(s32 at) const {
        const s32 index = mFirst + at;
        return index >= mRingNum ? index - mRingNum : index;
    }

private:
    s32 mFirst;
    s32 mNum;
    s32 mRingNum;
};
