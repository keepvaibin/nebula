// The full-screen blur's layers (Game/Screen/FullScreenBlur.hpp, Hor+): grown by an amount down and by the same share of
// the width across on every screen (the share the 4:3 frame had), and centred, from 4:3 to 32:9.
#include "Game/Screen/FullScreenBlur.hpp"
#include <cmath>
#include <cstdio>

int main() {
    int failures = 0;
    const f32 widths[] = {608.0f, 832.0f, 1064.0f, 1216.0f, 1621.0f};  // 4:3, 16:9, 21:9, 24:9, 32:9 at 456 lines
    const f32 grows[] = {0.0f, 4.0f, 30.0f, 60.0f};
    for (f32 width : widths) {
        for (f32 grow : grows) {
            const MR::FullScreenBlurLayer layer = MR::fullScreenBlurLayer(grow, width);
            const f32 across = (layer.mWidth - width) / width;
            const f32 down = (layer.mHeight - NebulaFrameClock::cScreenHeight) / NebulaFrameClock::cScreenHeight;
            const f32 want = grow * 2.0f / NebulaFrameClock::cLayoutWidth;
            const bool share = std::fabs(across - want) < 1e-6f;
            const bool tall = std::fabs(down - grow * 2.0f / NebulaFrameClock::cScreenHeight) < 1e-6f;
            const bool centred = std::fabs(layer.mX * 2.0f + layer.mWidth - width) < 1e-3f &&
                                 std::fabs(layer.mY * 2.0f + layer.mHeight - NebulaFrameClock::cScreenHeight) < 1e-3f;
            if (!share || !tall || !centred) {
                printf("FAIL width %g grow %g: across %g (want %g), down %g, centred %d\n", width, grow, across, want, down, centred);
                failures++;
            }
        }
    }
    // At 4:3 the console's own rectangle.
    const MR::FullScreenBlurLayer console = MR::fullScreenBlurLayer(30.0f, 608.0f);
    if (console.mX != -30.0f || console.mY != -30.0f || console.mWidth != 668.0f || console.mHeight != 516.0f) {
        printf("FAIL at 4:3 the layer is the console's (-30, -30, 668, 516)\n");
        failures++;
    }
    if (failures != 0) {
        printf("full_screen_blur_tests: %d failed\n", failures);
        return 1;
    }
    printf("full_screen_blur_tests: all passed\n");
    return 0;
}
