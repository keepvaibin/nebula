#pragma once

#include <nebula_types.h>
#include "Game/LiveActor/ViewGroupCtrl.hpp"

// svc.viewport: every view's player counts in the view cubes too, so a group is hidden only where each of them is in a
// hiding cube, and near or far where any of them is. `pData` holds the player's own answers already.
// Cubes: count(), group(i) (negative: none), level(i) (Obj_arg1) and holds(i, view).
template < typename Cubes >
void countViewGroupViews(ViewGroupCtrlDataEntry* pData, s32 groups, u32 views, const Cubes& rCubes) {
    for (u32 v = 0; v < views; v++) {
        for (s32 group = 0; group < groups; group++) {
            if (!pData[group].mIsHidden) {
                continue;
            }
            bool hides = false;
            for (s32 i = 0; i < rCubes.count(); i++) {
                hides = hides || (rCubes.group(i) == group && rCubes.level(i) == 4 && rCubes.holds(i, v));
            }
            if (!hides) {
                pData[group].mIsHidden = false;
            }
        }
        for (s32 i = 0; i < rCubes.count(); i++) {
            const s32 group = rCubes.group(i);
            if (group >= 0 && rCubes.level(i) != 4 && rCubes.holds(i, v)) {
                ViewGroupCtrlDataEntry& rEntry = pData[group];
                rEntry.mIsPlayerInside = true;
                rEntry.mIsNear = rEntry.mIsNear || rCubes.level(i) == 1;
                rEntry.mIsFar = rEntry.mIsFar || rCubes.level(i) == 3;
            }
        }
    }
}
