// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The Star Ball's steering from the player's lean (NebulaInputSample::lean, MR::getMainTilt: right, forward, upright;
// (0, 0, 1) at the neutral): a dead zone, and the lean that reaches full input. Tamakoro rolls by it.

#include "Game/Util/MathUtil.hpp"
#include <nebula_geometry.hpp>

namespace StarBallTilt {
    const f32 cDeadDegrees = 5.0f;
    const f32 cFullDegrees = 25.0f;
    // The sideways lean is read against the upright as it stands this far back from the neutral (the rest angle the
    // steering was tuned with), so the sideways input of a hold is the same whichever way it is measured.
    const f32 cSideRestDegrees = 10.0f;

    // Signed angle from rV2 to rV1; both unit length.
    inline f32 calcSignedAngle(const Vec2f& rV1, const Vec2f& rV2) {
        const f32 orientation = rV1.y * rV2.x - rV1.x * rV2.y;
        f32 angle = MR::acos(rV1.dot(rV2));
        if (orientation < 0.0f) {
            angle = -angle;
        }

        return angle;
    }

    // Removes the dead zone and scales the rest of the lean to [-1, 1] over the range.
    inline f32 mapAngle(f32 angle, f32 margin, f32 range) {
        if (MR::abs(angle) < margin) {
            return 0.0f;
        }

        if (angle > 0.0f) {
            return (angle - margin) / (range - margin);
        }

        return (angle + margin) / (range - margin);
    }

    // The input the lean gives: *pX right, *pY forward, each 0 in the dead zone and 1 or -1 at the full lean (more
    // beyond it).
    inline void calcInput(const Vec3f& rLean, f32* pX, f32* pY) {
        const f32 margin = MR::toRadian(cDeadDegrees);
        const f32 range = MR::toRadian(cFullDegrees);
        const f32 rest = MR::toRadian(cSideRestDegrees);

        f32 angleX = 0.0f;
        Vec2f side(rLean.x, MR::abs(rLean.z * MR::cos(rest) - rLean.y * MR::sin(rest)));
        if (!side.isZero()) {
            MR::normalizeOrZero(&side);
            angleX = MR::asin(side.x);
        }

        f32 angleY = 0.0f;
        Vec2f ahead(rLean.z, rLean.y);
        if (!ahead.isZero()) {
            MR::normalizeOrZero(&ahead);
            angleY = calcSignedAngle(ahead, Vec2f(1.0f, 0.0f));
        }

        *pX = mapAngle(angleX, margin, range);
        *pY = mapAngle(angleY, margin, range);
    }
};  // namespace StarBallTilt
