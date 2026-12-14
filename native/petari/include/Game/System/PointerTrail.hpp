#pragma once

// Player 1's pointer decoration at the picture's moment (A2.6, nebula_frame_list.h NEBULA_MOVE_WEIGHTED): the render
// thread moves the pointer to where it is when the picture is shown; the trail's head and the tether's head go with it
// while their tails stay where the step drew them, so neither comes off the pointer between steps nor slides as a whole
// (moved as one piece, the ribbon slid sideways between steps and jumped back at each). Header only, no C runtime: the
// rules are tested apart from the game (native/tests/pointer_trail_tests.cpp).

namespace NebulaPointerTrail {
    // The trail's weight: each vertex moves by its depth (StarPointerBlur draws at depth trailDepth).
    inline void trailWeight(float (&pWeight)[4]) {
        pWeight[0] = 0.0f;
        pWeight[1] = 0.0f;
        pWeight[2] = 1.0f;
        pWeight[3] = 0.0f;
    }

    // The depth of the trail's point `point` (StarPointerBlur's points, the newest at 0): its head 1, every other 0, so the
    // segment from the head to the step before's point stretches to the pointer and the rest holds.
    inline float trailDepth(int point) {
        return point == 0 ? 1.0f : 0.0f;
    }

    // The tether's weight, in its view's units: 0 at its held end (heldX, heldY), 1 at its head on the pointer (headX,
    // headY), on a line between and beyond (a plane along the tether). False for two ends at one place: no line to
    // stretch, the tether keeps the step's place.
    inline bool tetherWeight(float heldX, float heldY, float headX, float headY, float (&pWeight)[4]) {
        const float dx = headX - heldX;
        const float dy = headY - heldY;
        const float length2 = dx * dx + dy * dy;
        if (!(length2 > 1e-6f) || !(length2 < 1e30f)) {
            return false;
        }
        pWeight[0] = dx / length2;
        pWeight[1] = dy / length2;
        pWeight[2] = 0.0f;
        pWeight[3] = -(heldX * dx + heldY * dy) / length2;
        return true;
    }

    // The weight a vertex at (x, y, z) takes: how far of the pointer's move it goes.
    inline float weightAt(const float (&weight)[4], float x, float y, float z) {
        return weight[0] * x + weight[1] * y + weight[2] * z + weight[3];
    }
}  // namespace NebulaPointerTrail
