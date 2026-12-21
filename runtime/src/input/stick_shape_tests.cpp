// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The stick's shape (galaxy/input/stick_shape.h): the inner and outer dead zones and the response curve on a push at any
// angle, the defaults equal to the one radial dead zone the controls had, and the trigger threshold's range.
#include "galaxy/input/stick_shape.h"
#if defined(_WINDOWS_) || defined(_INC_WINDOWS)
#error Stick shaping must not include Windows.h
#endif
#include <cmath>
#include <cstdio>
#include <limits>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", what);
    }
}
bool near(float a, float b, float tolerance = 1e-5f) { return std::fabs(a - b) <= tolerance; }
float length(galaxy::input::StickVector v) { return std::sqrt(v.x * v.x + v.y * v.y); }
}  // namespace

int main() {
    using namespace galaxy::input;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    // The defaults are the radial dead zone the controls had, at every push and angle.
    for (float inner : {0.0f, 0.12f, 0.24f}) {
        for (float push : {0.05f, 0.2f, 0.5f, 0.9f, 1.0f, 1.3f}) {
            for (float angle : {0.0f, 0.6f, 2.2f, 4.0f}) {
                const float x = push * std::cos(angle), y = push * std::sin(angle);
                const StickVector shaped = shape_stick(x, y, {inner, 1.0f, 1.0f});
                const StickVector before = apply_radial_deadzone(x, y, inner);
                check(near(shaped.x, before.x) && near(shaped.y, before.y), "the default shape is the radial dead zone it was");
            }
        }
    }
    // The outer dead zone: full from it on, a line from the inner one to it.
    const StickShape outer{0.1f, 0.8f, 1.0f};
    check(near(length(shape_stick(0.8f, 0.0f, outer)), 1.0f), "a push to the outer dead zone is full");
    check(near(length(shape_stick(0.0f, -0.95f, outer)), 1.0f), "a push past it is still full, not more");
    check(near(length(shape_stick(0.45f, 0.0f, outer)), 0.5f), "half way between the dead zones is half");
    check(length(shape_stick(0.07f, 0.07f, outer)) == 0.0f, "inside the inner dead zone is none");
    // The direction is kept whatever the shape.
    const StickVector diagonal = shape_stick(0.3f, 0.4f, {0.1f, 0.9f, 2.0f});
    check(near(diagonal.y / diagonal.x, 0.4f / 0.3f), "a push keeps its angle");
    // The curve: finer near the centre, the ends where they were.
    const StickShape curved{0.0f, 1.0f, 2.0f};
    check(near(length(shape_stick(0.5f, 0.0f, curved)), 0.25f), "a curve of 2 makes half a push a quarter");
    check(near(length(shape_stick(1.0f, 0.0f, curved)), 1.0f), "a curve leaves full at full");
    check(length(shape_stick(0.5f, 0.0f, curved)) < length(shape_stick(0.5f, 0.0f, {0.0f, 1.0f, 1.0f})),
          "a curve above 1 holds the middle finer than the line");
    float last = 0.0f;
    bool rising = true;
    for (int i = 1; i <= 100; ++i) {
        const float now = length(shape_stick(static_cast<float>(i) / 100.0f, 0.0f, {0.15f, 0.85f, 2.5f}));
        rising = rising && now >= last;
        last = now;
    }
    check(rising, "more push never reads as less");
    // Ranges: the live band never closes, the curve stays within its steps, not-a-number takes the default.
    const StickShape closed = usable_stick_shape({0.6f, 0.3f, 9.0f});
    check(near(closed.outer, kStickOuterLeast) && near(closed.inner, 0.6f) && near(closed.curve, kStickCurveMost),
          "each value kept within its own range (the inner past the outer is the player's to set)");
    check(near(length(shape_stick(0.62f, 0.0f, {0.6f, 0.3f, 1.0f})), 0.4f), "the opened band still ramps");
    check(near(usable_stick_shape({0.1f, 0.2f, 1.0f}).outer, kStickOuterLeast), "the outer dead zone never inside half the travel");
    const StickShape unset = usable_stick_shape({nan, nan, nan});
    check(unset.inner == 0.0f && unset.outer == 1.0f && unset.curve == 1.0f, "not-a-number takes the defaults");
    check(length(shape_stick(nan, 0.5f, {})) == 0.0f, "a push that is not a number is none");
    check(near(usable_trigger_threshold(0.0f), kTriggerThresholdLeast) && near(usable_trigger_threshold(1.0f), kTriggerThresholdMost) &&
              near(usable_trigger_threshold(nan), kTriggerThresholdDefault) && near(usable_trigger_threshold(0.4f), 0.4f),
          "the trigger threshold stays within its range");
    if (failures == 0) std::printf("stick shape: dead zones, curve, angle and trigger threshold pass\n");
    return failures == 0 ? 0 : 1;
}
