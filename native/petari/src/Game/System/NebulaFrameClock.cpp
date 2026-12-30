#include "Game/System/NebulaFrameClock.hpp"

#include <nebula_game_api.h>
#include "Game/System/DisplayShape.hpp"
#include "Game/System/NebulaSystemSettings.hpp"
#include "Game/System/PlayOptions.hpp"

extern "C" const NebulaHostServices* nebula_host(void);

namespace {
    u32 sFrames;
    // What the screen shows from the next frame on (show()).
    bool sPicture;

    // The design's picture until the host reports a shape: 16:9 at NebulaFrameClock::cWideScreenWidth screen units.
    NebulaDisplay sDisplay = DisplayShape::design();
    u32 sDisplayExtent;
    const NebulaDisplay* sShape = nullptr;  // shapeFor's

    // The client's shape (DisplayShape::forClient, one rule for the 3D view, the screen units and the layouts' canvas),
    // latched when the host's extent changes.
    void refreshDisplay() {
        const NebulaHostServices* const host = nebula_host();
        const u32 extent = host->display_extent != nullptr ? host->display_extent(host->user) : 0;
        if (extent == sDisplayExtent) {
            return;
        }

        sDisplayExtent = extent;
        sDisplay = DisplayShape::forClient(extent >> 16, extent & 0xFFFF);
    }

    void onFrame() {
        sFrames++;
        const NebulaHostServices* const host = nebula_host();
        host->frame_begun(host->user, sPicture ? 0 : 1, sFrames);
        refreshDisplay();
        PlayOptionsOf::refresh();
    }

}  // namespace

namespace NebulaFrameClock {
    u32 count() {
        return sFrames;
    }

    void waitFrame() {
        sleepUntilFrame();
        beginFrame();
    }

    // Deterministic test runs (the host's test_frame_step) step the clock here instead.
    void sleepUntilFrame() {
        const NebulaHostServices* const host = nebula_host();
        if (host->test_frame_step != nullptr) {
            host->test_frame_step(host->user);
        } else {
            host->frame_wait(host->user);
        }
    }

    void beginFrame() {
        onFrame();
    }

    void show(bool picture) {
        sPicture = picture;
    }

    const NebulaDisplay& display() {
        return sShape != nullptr ? *sShape : sDisplay;
    }

    void shapeFor(const NebulaDisplay* pShape) {
        sShape = pShape;
    }

}  // namespace NebulaFrameClock
