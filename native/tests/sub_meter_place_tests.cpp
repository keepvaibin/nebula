// SPDX-License-Identifier: GPL-3.0-only
// The air gauge's place (Game/Screen/SubMeterPlace.hpp): a swim seen from Mario's own eyes moves his feet from 15 units before the camera to 40
// behind it, and the gauge stands still; from the game's own cameras it stands beside him, where it always did.
#include "Game/Screen/SubMeterPlace.hpp"

#include <cmath>
#include <cstdio>
#include <limits>

namespace {
    int sFailures = 0;
    void expect(bool holds, const char* pWhat) {
        if (!holds) {
            std::printf("FAIL %s\n", pWhat);
            ++sFailures;
        }
    }
    // The feet of a swimmer at step `k`, `x` beside the look and `depth` before it, on a picture 832 wide.
    float own(float x, float depth) { return 416.0f + 416.0f * 1.3f * x / depth; }
    float most(bool planted) {
        float worst = 0.0f, last = 0.0f;
        for (int k = 0; k < 240; ++k) {
            const float t = static_cast<float>(k), depth = -12.5f + 27.5f * std::sin(t * 0.13f), x = 20.0f * std::sin(t * 0.07f);
            const float now = planted ? own(x, depth) : SubMeterPlace::at(depth, 416.0f, own(x, depth));
            worst = k != 0 && std::fabs(now - last) > worst ? std::fabs(now - last) : worst;
            last = now;
        }
        return worst;
    }
}  // namespace

int main() {
    expect(most(false) == 0.0f, "from his own eyes the gauge stands still");
    expect(most(true) > 36.0f, "planted: at his feet's place it runs over the picture");
    for (float depth = SubMeterPlace::cBesideTo; depth < 5000.0f; depth *= 1.1f) {
        expect(SubMeterPlace::at(depth, 416.0f, 123.4f) == 123.4f, "from the game's cameras it is beside him, to the bit");
    }
    float last = SubMeterPlace::at(100.0f, 416.0f, 300.0f);
    for (float depth = 100.0f; depth < 400.0f; depth += 1.0f) {
        const float now = SubMeterPlace::at(depth, 416.0f, 300.0f);
        expect(now <= last && last - now < 3.0f, "a camera that comes near takes it over without a jump");
        last = now;
    }
    const float none = std::numeric_limits<float>::quiet_NaN();
    expect(SubMeterPlace::at(none, 416.0f, none) == 416.0f && SubMeterPlace::at(-1.0f, 416.0f, none) == 416.0f, "no number is by the middle");
    if (sFailures == 0) {
        std::printf("native_sub_meter_place_tests passed\n");
    }
    return sFailures == 0 ? 0 : 1;
}
