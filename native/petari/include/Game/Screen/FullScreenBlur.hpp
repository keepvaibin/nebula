#pragma once

#include "Game/System/NebulaFrameClock.hpp"

namespace MR {
    // Its two pipelines registered with the scene's own (CenterScreenBlur::init), so its first picture has them.
    void prepareFullScreenBlur();
    void drawFullScreenBlur(f32);
    void drawFullScreenBlur(f32, f32, u8, u8);

    // A blur layer's rectangle in the 2D view (MR::getScreenWidth across, NebulaFrameClock::cScreenHeight down): the
    // screen grown by `grow` down on each side and by as much of the 4:3 width across (NebulaFrameClock::cLayoutWidth,
    // the frame the amounts were authored for), so the zoom across is the same share of the width on every screen and
    // the layer stays centred. Grown by the same units across, a wider screen zoomed less across than down: at 21:9 and
    // wider the blur's streaks bent toward the horizon.
    struct FullScreenBlurLayer {
        f32 mX;
        f32 mY;
        f32 mWidth;
        f32 mHeight;
    };
    inline FullScreenBlurLayer fullScreenBlurLayer(f32 grow, f32 screenWidth) {
        const f32 across = grow * (screenWidth / NebulaFrameClock::cLayoutWidth);
        return {-across, -grow, screenWidth + across * 2.0f, NebulaFrameClock::cScreenHeight + grow * 2.0f};
    }
};  // namespace MR
