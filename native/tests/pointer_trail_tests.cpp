// Game/System/PointerTrail.hpp (A2.6): player 1's pointer trail and tether at the picture's moment. The trail's head goes
// with the pointer and its tail stays; the tether's held end stays and its head goes with the pointer, the line between
// stretching. The console drew both at the step's place: between steps the pointer (moved to the picture's moment, P-078)
// left them behind, 60 times a second.
#include "Game/System/PointerTrail.hpp"

#include <cmath>
#include <cstdio>

namespace {
    int failures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) {
            std::printf("FAIL: %s\n", what);
            failures++;
        }
    }

    bool near(float a, float b, float eps) {
        return std::fabs(a - b) <= eps;
    }
}  // namespace

int main() {
    {
        float w[4];
        NebulaPointerTrail::trailWeight(w);
        // StarPointerBlur's 20 points, the newest at 0: the head on the pointer, the rest where the steps put them.
        expect(near(NebulaPointerTrail::weightAt(w, 320.0f, 240.0f, NebulaPointerTrail::trailDepth(0)), 1.0f, 0.0f),
               "the trail's head moves with the pointer");
        for (int point = 1; point < 20; ++point) {
            expect(NebulaPointerTrail::weightAt(w, 100.0f + point, 50.0f, NebulaPointerTrail::trailDepth(point)) == 0.0f,
                   "the trail's older points stay where the steps drew them");
        }
        expect(NebulaPointerTrail::weightAt(w, 9000.0f, -9000.0f, 0.0f) == 0.0f, "the trail's weight takes no part of its place");
    }
    {
        float w[4];
        expect(NebulaPointerTrail::tetherWeight(100.0f, 100.0f, 400.0f, 500.0f, w), "a tether with two ends has a line");
        expect(near(NebulaPointerTrail::weightAt(w, 100.0f, 100.0f, 0.0f), 0.0f, 1e-6f), "the tether's held end stays");
        expect(near(NebulaPointerTrail::weightAt(w, 400.0f, 500.0f, 0.0f), 1.0f, 1e-6f), "the tether's head goes with the pointer");
        expect(near(NebulaPointerTrail::weightAt(w, 250.0f, 300.0f, 0.0f), 0.5f, 1e-6f), "the tether stretches evenly between");
        // Across the tether (its width) the weight is the same: the ribbon keeps its width as it stretches.
        expect(near(NebulaPointerTrail::weightAt(w, 250.0f - 40.0f, 300.0f + 30.0f, 0.0f), 0.5f, 1e-6f),
               "a point beside the tether's line moves as the line does");
        expect(near(NebulaPointerTrail::weightAt(w, 250.0f, 300.0f, 7.0f), 0.5f, 1e-6f), "the tether's weight takes no depth");
        float held[4] = {9.0f, 9.0f, 9.0f, 9.0f};
        expect(!NebulaPointerTrail::tetherWeight(50.0f, 60.0f, 50.0f, 60.0f, held) && held[0] == 9.0f,
               "a tether whose ends meet has no line and keeps the step's place");
    }
    if (failures != 0) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("PASS: the pointer's trail and tether heads go with the pointer, their tails stay.\n");
    return 0;
}
