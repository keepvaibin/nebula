#pragma once

// The scene camera's constants block (scene_camera.hlsl, which holds its numbers), the same on every backend, and the
// time its eye adapts by.

#include "galaxy/game_step.h"

#include <cstdint>

namespace galaxy::render::camera {

// The constants of both passes.
struct Constants {
    float width = 0.0f, height = 0.0f;  // the picture's pixels
    float seconds = 0.0f;               // since the last meter
    float unused = 0.0f;                // the block is one 16-byte row
};

// The time since the last meter, which the eye adapts by (scene_camera.hlsl's kCloseSeconds and kOpenSeconds). A run of
// fixed steps (NEBULA_EXT_FIXED_STEPS) takes the frames drawn since, at the game's step: the clock's time would make
// the exposure, and so a few pixels near a rounding step, differ run to run while the eye adapts (P-387). The first
// meter, and one after a load or a pause of over a second, starts the eye open (below zero).
class MeterClock {
public:
    // frame: the renderer's frame count; now: the clock in seconds.
    float since(std::uint64_t frame, double now, bool fixed_steps) noexcept {
        const double passed = !metered_  ? 2.0
                              : fixed_steps ? static_cast<double>(frame - frame_) / static_cast<double>(kGameStepsPerSecond)
                                            : now - at_;
        metered_ = true;
        frame_ = frame;
        at_ = now;
        return passed > 1.0 ? -1.0f : static_cast<float>(passed);
    }

private:
    bool metered_ = false;
    std::uint64_t frame_ = 0u;
    double at_ = 0.0;
};

}  // namespace galaxy::render::camera
