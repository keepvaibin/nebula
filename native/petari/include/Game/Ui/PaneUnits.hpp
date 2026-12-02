#pragma once

#include <nebula_types.h>

namespace Ui {
    // The layouts were authored on a 608x456 canvas shown 16:9: one authored unit is 4/3 as wide as tall. The canvas is
    // square (MR::getLayoutCanvasWidth); a layout's root takes the authored width (Pane::CalculateMtxSelf).
    inline constexpr f32 cAuthoredToSquare = 4.0f / 3.0f;
    inline constexpr f32 cSquareToAuthored = 0.75f;

    // A pane's units across. `parentAuthored`: its parent's branch is in authored units (the root's is). A pane that
    // adjusts its location (flagged, under a DrawInfo that adjusts) there is made square, its x-scale times
    // cSquareToAuthored, and its branch with it; elsewhere it is square already and nothing changes. Returns whether
    // the pane's own branch is in authored units.
    inline bool branchUnits(bool parentAuthored, bool adjusts, f32* pScaleX) {
        if (parentAuthored && adjusts) {
            *pScaleX *= cSquareToAuthored;
            return false;
        }
        return parentAuthored;
    }
}  // namespace Ui
