#pragma once

#include <nebula_types.h>

/// @brief The choices a step made from its one camera that each picture now makes for itself (G5.3, P-248), with G5's
/// switch on: what the step decides holds for every picture between two steps, and none reads the window.
namespace PictureChoice {
    // A bubble's surface subdivision (BezierSurface's level, 1 to 6). With the switch off, from its radius on the screen
    // in pixels, as the game chose it; with it on, the finest for every picture, as every picture of a bubble 50 pixels
    // across or more took, so no step reads the bubble's size on the screen.
    inline s32 bubbleDivideLevel(bool runAll, f32 screenRadius) {
        if (runAll) {
            return 6;
        }
        const f32 cFrom[] = {50.0f, 30.0f, 15.0f, 7.0f, 3.0f, 0.0f};  // levels 6 down to 1
        for (s32 i = 0; i < 6; i++) {
            if (screenRadius >= cFrom[i]) {
                return 6 - i;
            }
        }
        return 0;
    }

    // A boss part the step hid while it was outside the window's view (TripodBossFixPartsBase): with the switch on, never;
    // each picture culls it by its own bound (R5.7).
    inline bool isPartHiddenByStep(bool runAll, bool outsideView) {
        return !runAll && outsideView;
    }

    // A surface hidden while the camera looks along `pAxis` past `cosLimit` (the dot of the camera's direction with the
    // axis below it): hidden over a pair of steps only when the camera of both steps looks past it. The directions
    // that look past it form a cap smaller than a half sphere (cosLimit below 0), and a picture between the two steps
    // looks between the two directions, inside the cap when both ends are; a pair with one end outside is drawn, as a
    // bound culled at one end is (R5.7).
    inline bool isHiddenOverPair(const f32* pNow, const f32* pBefore, const f32* pAxis, f32 cosLimit) {
        const f32 now = pNow[0] * pAxis[0] + pNow[1] * pAxis[1] + pNow[2] * pAxis[2];
        const f32 before = pBefore[0] * pAxis[0] + pBefore[1] * pAxis[1] + pBefore[2] * pAxis[2];
        return now < cosLimit && before < cosLimit;
    }
}  // namespace PictureChoice
