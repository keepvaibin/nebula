// SPDX-License-Identifier: GPL-3.0-only
// MR::sort (Game/Util/SortUtil.hpp, G3.7): a sort's order among equal elements depends only on its input. The same
// input sorted again after other sorts of the same element and comparer types (which once moved a pivot shuffle shared
// by every sort) comes out in the same order, keys ascending.
#include "Game/Util/SortUtil.hpp"

#include <stdio.h>
#include <string.h>

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pWhat) {
        printf("%s: %s\n", ok ? "ok" : "FAILED", pWhat);
        if (!ok) {
            sFailures++;
        }
    }

    struct Item {
        int mKey;
        int mId;
    };

    bool keyLess(const Item& rA, const Item& rB) {
        return rA.mKey < rB.mKey;
    }

    unsigned sSeed = 12345u;
    unsigned next() {
        sSeed = sSeed * 1664525u + 1013904223u;
        return sSeed >> 8;
    }

    // `count` items with keys 0..keys-1 (many equal), each with its place as its id.
    void fill(Item* pItems, int count, int keys) {
        for (int i = 0; i < count; i++) {
            pItems[i].mKey = static_cast< int >(next() % static_cast< unsigned >(keys));
            pItems[i].mId = i;
        }
    }

    bool ascending(const Item* pItems, int count) {
        for (int i = 1; i < count; i++) {
            if (pItems[i].mKey < pItems[i - 1].mKey) {
                return false;
            }
        }
        return true;
    }
}  // namespace

int main() {
    const int cCount = 500;
    static Item input[cCount];
    static Item first[cCount];
    static Item again[cCount];
    static Item other[cCount];
    fill(input, cCount, 7);

    memcpy(first, input, sizeof(input));
    MR::sort(first, first + cCount, keyLess);
    expect(ascending(first, cCount), "the keys come out ascending");

    bool allSame = true;
    for (int round = 0; round < 40; round++) {
        // Other sorts of the same types, of other lengths, in between.
        const int length = 21 + static_cast< int >(next() % 400u);
        fill(other, length, 5);
        MR::sort(other, other + length, keyLess);
        allSame = ascending(other, length) && allSame;
        memcpy(again, input, sizeof(input));
        MR::sort(again, again + cCount, keyLess);
        allSame = memcmp(again, first, sizeof(first)) == 0 && allSame;
    }
    expect(allSame, "the same input sorts to the same order after other sorts, equal keys too");

    return sFailures == 0 ? 0 : 1;
}
