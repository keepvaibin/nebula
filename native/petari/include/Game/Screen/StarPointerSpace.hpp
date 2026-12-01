// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The Star Pointer's spaces. The picture's: -1..1 across and down (NebulaInputSample::pointer). The screen's:
// MR::getScreenWidth by MR::getScreenHeight units, which the layouts and the scene query take; its width follows the
// picture's shape. The rules' (P-244): one fixed space whatever the picture's shape, a 16:9 picture in the screen's
// height units, the same units across and down. A rule that compares the pointer's position or speed with a number
// reads it there, so the same input gives the same result on every screen.

#include "Game/System/NebulaFrameClock.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include <nebula_geometry.hpp>

namespace StarPointerSpace {
    const f32 cRuleHeight = NebulaFrameClock::cScreenHeight;
    const f32 cRuleWidth = cRuleHeight * 16.0f / 9.0f;

    inline void pictureToScreen(Vec2f* pScreen, const Vec2f& rPicture) {
        pScreen->x = (rPicture.x + 1.0f) * (MR::getScreenWidth() * 0.5f);
        pScreen->y = (rPicture.y + 1.0f) * (static_cast< s32 >(NebulaFrameClock::cScreenLines) * 0.5f);
    }

    // A point of the picture in the rules' space, held to the picture.
    inline void pictureToRules(Vec2f* pRules, const Vec2f& rPicture) {
        const f32 x = rPicture.x < -1.0f ? -1.0f : rPicture.x > 1.0f ? 1.0f : rPicture.x;
        const f32 y = rPicture.y < -1.0f ? -1.0f : rPicture.y > 1.0f ? 1.0f : rPicture.y;
        pRules->x = (x + 1.0f) * (cRuleWidth * 0.5f);
        pRules->y = (y + 1.0f) * (cRuleHeight * 0.5f);
    }

    // A point of the screen (on it or past an edge) in the rules' space.
    inline void screenToRules(Vec2f* pRules, const Vec2f& rScreen) {
        pRules->x = rScreen.x * cRuleWidth / MR::getScreenWidth();
        pRules->y = rScreen.y;
    }

    // Whether a screen point is on a unit of the screen (the scene query is asked only there).
    inline bool isOnScreen(const Vec2f& rScreen) {
        return rScreen.x >= 0.0f && rScreen.x <= static_cast< f32 >(MR::getScreenWidth() - 1) && rScreen.y >= 0.0f &&
               rScreen.y <= static_cast< f32 >(MR::getScreenHeight() - 1);
    }
};  // namespace StarPointerSpace
