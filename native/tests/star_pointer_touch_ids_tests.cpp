// SPDX-License-Identifier: GPL-3.0-only
// The pointer's touch ids (Game/Util/StarPointerTouchIds.hpp, P-237): two targets whose addresses sum to the same value
// get two ids, a target keeps its id while a layout holds it, and an id given up is never given again.
#include "Game/Util/StarPointerTouchIds.hpp"

#include <stdio.h>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    // A target's address: the keys are only compared, never read.
    const void* at(unsigned long long address) {
        return reinterpret_cast< const void* >(static_cast< unsigned long long >(address));
    }
}  // namespace

int main() {
    StarPointerTouchIds ids = {};
    const u64 none[1] = {0};

    // The same target twice: one id, never 0.
    const u64 actor = ids.idOf(at(0x1000), nullptr, none, 0);
    expect(actor != 0, "an id is never 0");
    expect(ids.idOf(at(0x1000), nullptr, none, 0) == actor, "the same target keeps its id");

    // A layout and a pane's name whose addresses sum to another target's address, and a second such pair: the console's
    // ids (the sum) were equal for all three.
    const u64 pane = ids.idOf(at(0x0400), at(0x0C00), none, 0);
    const u64 otherPane = ids.idOf(at(0x0800), at(0x0800), none, 0);
    expect(pane != actor, "a layout and a pane's name summing to an actor's address get their own id");
    expect(otherPane != pane && otherPane != actor, "two pairs with the same sum get two ids");
    expect(ids.idOf(at(0x0400), at(0x0C00), none, 0) == pane, "a layout's pane keeps its id");
    // The same layout with no pane, and the pair turned around, are other targets.
    expect(ids.idOf(at(0x0400), nullptr, none, 0) != pane, "a layout alone is not its pane");
    expect(ids.idOf(at(0x0C00), at(0x0400), none, 0) != pane, "the pair turned around is another target");

    // Many more targets than the table holds while a layout holds the actor's id: the actor keeps it, and every other
    // id given is new.
    const u64 held[2] = {actor, 0};
    u64 last = 0;
    bool fresh = true;
    for (unsigned long long i = 0; i < 10 * StarPointerTouchIds::cKeyNum; i++) {
        const u64 id = ids.idOf(at(0x100000 + 16 * i), nullptr, held, 2);
        fresh = fresh && id > last && id != actor && id != pane && id != otherPane;
        last = id;
    }
    expect(fresh, "each new target gets an id never given before");
    expect(ids.idOf(at(0x1000), nullptr, held, 2) == actor, "a held target keeps its id after the table is full many times");
    // The pane was not held: it was given up, and its new id is new.
    const u64 paneAgain = ids.idOf(at(0x0400), at(0x0C00), held, 2);
    expect(paneAgain != pane && paneAgain > last, "a target given up gets a new id");

    if (sFailures != 0) {
        printf("star_pointer_touch_ids_tests: %d failure(s)\n", sFailures);
        return 1;
    }
    printf("star_pointer_touch_ids_tests: pass\n");
    return 0;
}
