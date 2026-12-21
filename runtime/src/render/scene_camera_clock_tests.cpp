// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Tests for galaxy/render/scene_camera_shape.h's MeterClock: in a run of fixed steps the eye adapts by the frames drawn
// since the last meter, whatever the clock did (P-387: the clock's time made a few pixels differ run to run while the
// eye adapted); otherwise by the clock; the first meter and one after a gap of over a second start the eye open.
#include "galaxy/render/scene_camera_shape.h"

#include <cmath>
#include <cstdio>

namespace {

int failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++failures;
    }
}

bool near(float a, double b) {
    return std::fabs(static_cast<double>(a) - b) < 1e-6;
}

}  // namespace

int main() {
    using galaxy::render::camera::MeterClock;
    {
        // Fixed steps: two runs whose clocks differ take the same times.
        MeterClock fast, slow;
        expect(fast.since(10u, 5.0, true) < 0.0f && slow.since(10u, 7.0, true) < 0.0f, "fixed steps: first meter opens the eye");
        expect(near(fast.since(11u, 5.004, true), 1.0 / 60.0), "fixed steps: one frame is one step (fast clock)");
        expect(near(slow.since(11u, 7.090, true), 1.0 / 60.0), "fixed steps: one frame is one step (slow clock)");
        expect(near(fast.since(14u, 5.010, true), 3.0 / 60.0), "fixed steps: three frames are three steps");
        expect(fast.since(14u + 61u, 5.011, true) < 0.0f, "fixed steps: over a second of frames opens the eye");
    }
    {
        // A player's run: the clock.
        MeterClock clock;
        expect(clock.since(1u, 100.0, false) < 0.0f, "clock: first meter opens the eye");
        expect(near(clock.since(2u, 100.025, false), 0.025), "clock: the time since the last meter");
        expect(near(clock.since(3u, 100.030, false), 0.005), "clock: frames do not count");
        expect(clock.since(4u, 101.5, false) < 0.0f, "clock: a pause of over a second opens the eye");
        expect(near(clock.since(5u, 101.51, false), 0.01), "clock: after the pause it runs on");
    }
    if (failures == 0) {
        std::printf("scene camera clock: all passed\n");
    }
    return failures == 0 ? 0 : 1;
}
