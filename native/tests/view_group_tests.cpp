// SPDX-License-Identifier: GPL-3.0-only
// svc.viewport in the view cubes (Game/LiveActor/ViewGroupViews.hpp): a group is hidden only where every view's player is
// in a hiding cube, and near or far where any of them is. Every view counts: the first and the last alike.
#include "Game/LiveActor/ViewGroupViews.hpp"

#include <stdio.h>

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAILED: %s\n", pWhat);
            sFailures++;
        }
    }

    // Cube 0 hides group 0, cube 1 has group 1 near, cube 2 has it far; `mIn` holds which views stand in each, a bit each.
    struct Cubes {
        u32 mIn[3];
        s32 count() const { return 3; }
        s32 group(s32 i) const { return i == 0 ? 0 : 1; }
        s32 level(s32 i) const { return i == 0 ? 4 : i == 1 ? 1 : 3; }
        bool holds(s32 i, u32 v) const { return (mIn[i] >> v & 1u) != 0u; }
    };

    void run(ViewGroupCtrlDataEntry (&rData)[2], u32 views, const Cubes& rCubes) {
        rData[0].clear();
        rData[1].clear();
        rData[0].mIsHidden = true;  // the game's player stands in the hiding cube
        countViewGroupViews(rData, 2, views, rCubes);
    }
}  // namespace

int main() {
    ViewGroupCtrlDataEntry data[2];
    for (u32 views = 1; views <= 4; views++) {
        const u32 all = (1u << views) - 1u;
        run(data, views, Cubes{{all, 0u, 0u}});
        expect(data[0].mIsHidden, "every view in the hiding cube: the group stays hidden");
        for (u32 v = 0; v < views; v++) {
            run(data, views, Cubes{{all & ~(1u << v), 0u, 0u}});
            expect(!data[0].mIsHidden, "one view outside the hiding cube: the group is shown");
            run(data, views, Cubes{{all, 1u << v, 0u}});
            expect(data[1].mIsNear && data[1].mIsPlayerInside && !data[1].mIsFar, "one view in the near cube: near");
            run(data, views, Cubes{{all, 0u, 1u << v}});
            expect(data[1].mIsFar && data[1].mIsPlayerInside && !data[1].mIsNear, "one view in the far cube: far");
        }
    }
    if (sFailures != 0) {
        printf("%d failures\n", sFailures);
        return 1;
    }
    printf("view groups: all pass\n");
    return 0;
}
