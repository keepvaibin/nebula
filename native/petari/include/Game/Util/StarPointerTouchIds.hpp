#pragma once

// The pointer's touch ids (P-237). A layout tells a new touch from the same one by comparing the id of what it touches
// now with the id it holds (StarPointerLayout::updateTouch). A target is a key of two pointers (an actor; a layout and a
// pane's name; a position) and its id comes from a counter, never 0, the first time it is touched: two targets never
// share an id, as two addresses or their sums could. The keys live in a table of cKeyNum; when it is full, the oldest
// key whose id no layout holds gives its place, so a held target keeps its id and one given up gets a new one, which no
// layout holds either. All zero is the empty table (a static needs no constructor).
struct StarPointerTouchIds {
    static const s32 cKeyNum = 32;

    // The id of the target (pA, pB); pHeld: the ids the layouts hold (heldNum of them, fewer than cKeyNum).
    u64 idOf(const void* pA, const void* pB, const u64* pHeld, s32 heldNum) {
        for (s32 i = 0; i < mKeyNum; i++) {
            if (mKeys[i].mA == pA && mKeys[i].mB == pB) {
                return mKeys[i].mId;
            }
        }
        s32 slot = mKeyNum;
        if (mKeyNum < cKeyNum) {
            mKeyNum++;
        } else {
            for (s32 k = 0; k < cKeyNum; k++) {
                slot = mOldest + k < cKeyNum ? mOldest + k : mOldest + k - cKeyNum;
                if (!isHeld(mKeys[slot].mId, pHeld, heldNum)) {
                    break;
                }
            }
            mOldest = slot + 1 < cKeyNum ? slot + 1 : 0;
        }
        mKeys[slot].mA = pA;
        mKeys[slot].mB = pB;
        mKeys[slot].mId = ++mCount;
        return mKeys[slot].mId;
    }

    struct Key {
        const void* mA;
        const void* mB;
        u64 mId;
    };

    Key mKeys[cKeyNum];
    s32 mKeyNum;
    s32 mOldest;  // where the search for a place starts when the table is full
    u64 mCount;   // the last id given

private:
    static bool isHeld(u64 id, const u64* pHeld, s32 heldNum) {
        for (s32 i = 0; i < heldNum; i++) {
            if (pHeld[i] == id) {
                return true;
            }
        }
        return false;
    }
};
