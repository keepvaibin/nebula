#include "Game/System/PlayOptions.hpp"
#include "Game/System/NebulaHost.hpp"

namespace {
    PlayOptions sOptions;
}  // namespace

namespace PlayOptionsOf {
    const PlayOptions& now() {
        return sOptions;
    }

    void refresh() {
        PlayOptions next;
        hud(&next, NebulaHost::option(NEBULA_OPTION_HUD));
        safe(&next, NebulaHost::option(NEBULA_OPTION_PICTURE_SAFE_TOP_LEFT), NebulaHost::option(NEBULA_OPTION_PICTURE_SAFE_BOTTOM_RIGHT));
        battery(&next, NebulaHost::option(NEBULA_OPTION_PAD_BATTERY));
        // 0 is a host without the option as well as no shake: the aids' word tells them apart.
        const u32 bits = NebulaHost::option(NEBULA_OPTION_PLAY_AIDS);
        shake(&next, (bits & NEBULA_AID_GIVEN) != 0u ? NebulaHost::option(NEBULA_OPTION_SCREEN_SHAKE) : 100u);
        dialogue(&next, NebulaHost::option(NEBULA_OPTION_DIALOGUE));
        aids(&next, bits);
        sOptions = next;
    }
}  // namespace PlayOptionsOf
