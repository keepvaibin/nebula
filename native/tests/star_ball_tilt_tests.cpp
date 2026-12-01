// SPDX-License-Identifier: GPL-3.0-only
// The record's tilt in the game's terms (P-282): the drivers' lean (a pad's, the stick's, a real remote's) through the
// game's own Star Ball steering (Game/Ride/StarBallTilt.hpp) gives the input the former remote-shaped record gave, with
// the same dead zones and ranges; a Ray reads the same bits as before; the lesson's raise waits for the same hold; and a
// pointer's roll and distance come only from a real remote, the game's own defaults else (PlayerInputSample).
#include "Game/Ride/StarBallTilt.hpp"
#include "Game/System/PlayerInputs.hpp"
#include "galaxy/input/wiimote_lean.h"
#include "galaxy/tilt.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

namespace {
    namespace tilt = galaxy::input::tilt;
    using galaxy::input::Lean;

    const float cDegree = 3.14159265358979f / 180.0f;
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    bool isNear(f32 a, f32 b, f32 tolerance) {
        return fabsf(a - b) <= tolerance;
    }

    Vec3f toVec(const Lean& rLean) {
        return Vec3f(rLean[0], rLean[1], rLean[2]);
    }

    void steer(const Lean& rLean, f32* pX, f32* pY) {
        StarBallTilt::calcInput(toVec(rLean), pX, pY);
    }

    tilt::Vec3 unit(const tilt::Vec3& rVec) {
        const float length = sqrtf(rVec[0] * rVec[0] + rVec[1] * rVec[1] + rVec[2] * rVec[2]);
        return {rVec[0] / length, rVec[1] / length, rVec[2] / length};
    }

    // The record this one replaced, kept here as the measure: a controller's relative up written as a remote's
    // acceleration (upright with a 10-degree lean in the Star Ball, flat for a Ray)...
    tilt::Vec3 formerRemote(tilt::Section section, const tilt::Vec3& rUp) {
        const tilt::Vec3 u = unit(rUp);
        if (section == tilt::Section::StarBall) {
            const tilt::Vec3 g{-u[0], -u[1], u[2]};
            const float c = cosf(10.0f * cDegree);
            const float s = sinf(10.0f * cDegree);
            return unit({g[0], g[1] * c + g[2] * s, -g[1] * s + g[2] * c});
        }
        return unit({-u[0], u[2], u[1]});
    }

    // ...and the steering that read it (Tamakoro's calcTiltXY).
    void formerSteer(const tilt::Vec3& rRemote, f32* pX, f32* pY) {
        const f32 base = MR::toRadian(10.0f);
        f32 angleXY = 0.0f;
        Vec2f tiltXY(rRemote[0], MR::abs(rRemote[1]));
        if (!tiltXY.isZero()) {
            MR::normalizeOrZero(&tiltXY);
            angleXY = MR::asin(tiltXY.x);
        }
        f32 angleYZ = 0.0f;
        Vec2f tiltYZ(-rRemote[1], rRemote[2]);
        if (!tiltYZ.isZero()) {
            MR::normalizeOrZero(&tiltYZ);
            angleYZ = StarBallTilt::calcSignedAngle(tiltYZ, Vec2f(MR::cos(base), MR::sin(base)));
        }
        *pX = StarBallTilt::mapAngle(angleXY, MR::toRadian(5.0f), MR::toRadian(25.0f));
        *pY = StarBallTilt::mapAngle(angleYZ, MR::toRadian(5.0f), MR::toRadian(25.0f));
    }

    bool isSameInput(const Lean& rLean, const tilt::Vec3& rFormer) {
        f32 x, y, formerX, formerY;
        steer(rLean, &x, &y);
        formerSteer(rFormer, &formerX, &formerY);
        return isNear(x, formerX, 0.003f) && isNear(y, formerY, 0.003f);
    }

    // A pad's holds and the stick's, against the former record.
    void testSameAsBefore() {
        bool pads = true;
        bool remote = true;
        for (int roll = -60; roll <= 60; roll += 3) {
            for (int pitch = -60; pitch <= 60; pitch += 3) {
                const tilt::Vec3 up = tilt::up_from_angles(static_cast< float >(roll), static_cast< float >(pitch));
                pads = pads && isSameInput(tilt::lean_from_up(up), formerRemote(tilt::Section::StarBall, up));
                // A real remote held at that angle from upright: what it reads, as it reads it.
                const tilt::Vec3 g = formerRemote(tilt::Section::StarBall, up);
                remote = remote && isSameInput(galaxy::input::wiimote::lean_from_remote(tilt::Section::StarBall, g), g);
            }
        }
        expect(pads, "a controller's hold gives the Star Ball the input it gave before");
        expect(remote, "a real remote's acceleration gives the Star Ball the input it gave before");
        bool stick = true;
        for (int x = -10; x <= 10; x++) {
            for (int y = -10; y <= 10; y++) {
                const tilt::Vec3 up = tilt::up_from_stick(tilt::Section::StarBall, x * 0.1f, y * 0.1f);
                stick = stick && isSameInput(tilt::lean_from_up(up), formerRemote(tilt::Section::StarBall, up));
            }
        }
        expect(stick, "the stick gives the Star Ball the input it gave before");
    }

    // A Ray reads right, forward and upright where it read the flat remote's x, y and z: the same bits.
    void testRayBits() {
        bool same = true;
        for (int roll = -80; roll <= 80; roll += 7) {
            for (int pitch = -80; pitch <= 80; pitch += 7) {
                const tilt::Vec3 up = tilt::up_from_angles(static_cast< float >(roll), static_cast< float >(pitch));
                const tilt::Vec3 u = tilt::relative_up(up, {0.0f, 1.0f, 0.0f});
                const Lean lean = tilt::lean_from_up(u);
                // The former operations in their order: the up made unit, permuted, made unit.
                const float first = sqrtf(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
                const tilt::Vec3 n{u[0] / first, u[1] / first, u[2] / first};
                const tilt::Vec3 p{-n[0], n[2], n[1]};
                const float second = sqrtf(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
                const tilt::Vec3 former{p[0] / second, p[1] / second, p[2] / second};
                same = same && memcmp(lean.data(), former.data(), sizeof(float) * 3) == 0;
            }
        }
        expect(same, "a Ray reads the same bits as before");
        const galaxy::input::Gravity g{0.31f, -0.22f, 0.87f};
        const Lean remote = galaxy::input::wiimote::lean_from_remote(tilt::Section::Ray, g);
        expect(remote == Lean{0.31f, -0.22f, 0.87f}, "a real remote on a Ray is read as it lies");
    }

    // The dead zone and the range, on the lean itself.
    void testZones() {
        f32 x, y;
        steer({0.0f, 0.0f, 1.0f}, &x, &y);
        expect(x == 0.0f && y == 0.0f, "the neutral rolls nowhere");
        const auto forward = [&](float degrees) { steer({0.0f, sinf(degrees * cDegree), cosf(degrees * cDegree)}, &x, &y); };
        forward(4.9f);
        expect(x == 0.0f && y == 0.0f, "4.9 degrees forward is in the dead zone");
        forward(5.2f);
        expect(y > 0.0f && y < 0.02f, "past 5 degrees forward rolls");
        forward(15.0f);
        expect(isNear(y, 0.5f, 0.003f), "15 degrees forward is half");
        forward(25.0f);
        expect(isNear(y, 1.0f, 0.003f), "25 degrees forward is full");
        forward(-25.0f);
        expect(isNear(y, -1.0f, 0.003f), "25 degrees back is full back");
        // Sideways, the angle is against the upright taken 10 degrees back: its 5 degrees are a lean of 4.92.
        const auto right = [&](float degrees) { steer({sinf(degrees * cDegree), 0.0f, cosf(degrees * cDegree)}, &x, &y); };
        right(4.8f);
        expect(x == 0.0f && y == 0.0f, "4.8 degrees right is in the dead zone");
        right(5.2f);
        expect(x > 0.0f && x < 0.03f, "past the dead zone right rolls");
        right(24.66f);
        expect(isNear(x, 1.0f, 0.003f), "the full lean right is where it was");
        right(-24.66f);
        expect(isNear(x, -1.0f, 0.003f), "and left");
    }

    // TamakoroTutorial waits for the hold within 30 degrees of its raise lean.
    void testRaise() {
        const Vec3f raise(0.0f, -0.17364818f, 0.98480775f);
        const auto near = [&](const Lean& rLean) {
            const float length = sqrtf(rLean[0] * rLean[0] + rLean[1] * rLean[1] + rLean[2] * rLean[2]);
            return (raise.x * rLean[0] + raise.y * rLean[1] + raise.z * rLean[2]) / length > cosf(30.0f * cDegree);
        };
        const auto lean = [](float x, float y, float z) {
            return galaxy::input::wiimote::lean_from_remote(tilt::Section::StarBall, {x, y, z});
        };
        expect(near({0.0f, 0.0f, 1.0f}), "a controller at its neutral has raised");
        expect(near(lean(0.0f, -1.0f, 0.0f)), "an upright remote has raised");
        expect(!near(lean(0.0f, 0.0f, 1.0f)), "a flat remote has not");
        expect(near(lean(0.0f, -cosf(29.0f * cDegree), sinf(29.0f * cDegree))) &&
                   !near(lean(0.0f, -cosf(31.0f * cDegree), sinf(31.0f * cDegree))),
               "the raise ends 30 degrees from upright, as before");
        expect(near(lean(0.0f, -cosf(29.0f * cDegree), -sinf(29.0f * cDegree))) &&
                   !near(lean(0.0f, -cosf(31.0f * cDegree), -sinf(31.0f * cDegree))),
               "on the other side too");
    }

    // A pointer's roll and distance are a real remote's; without them the game's own.
    void testPointerMeasures() {
        NebulaInputSample sample = {};
        sample.pointer_on = 1;
        sample.pointer[0] = 0.25f;
        sample.pointer[1] = -0.5f;
        sample.roll[0] = 0.0f;
        sample.roll[1] = 1.0f;
        sample.distance = 3.0f;
        PlayerInputSample state = {};
        state.takePointer(sample);
        expect(state.mPointerPos.x == 0.25f && state.mPointerPos.y == -0.5f, "the pointer's position");
        expect(state.mHorizon.x == 1.0f && state.mHorizon.y == 0.0f && state.mDistance == PlayerInputSample::cDefaultDistance,
               "no measure: level, at the game's distance");
        sample.pointer_measures = NEBULA_POINTER_ROLL;
        state.takePointer(sample);
        expect(state.mHorizon.x == 0.0f && state.mHorizon.y == 1.0f && state.mDistance == PlayerInputSample::cDefaultDistance,
               "a measured roll alone");
        sample.pointer_measures = NEBULA_POINTER_ROLL | NEBULA_POINTER_DISTANCE;
        state.takePointer(sample);
        expect(state.mHorizon.y == 1.0f && state.mDistance == 3.0f, "a real remote's roll and distance");
    }
}  // namespace

// MathUtil's, for the steering (the game's own is in a file that needs the whole game).
namespace MR {
    bool normalizeOrZero(Vec2f* pVec) {
        if (pVec->x <= 0.001f && pVec->x >= -0.001f && pVec->y <= 0.001f && pVec->y >= -0.001f) {
            pVec->set(0.0f, 0.0f);
            return true;
        }
        Vec3f vec(pVec->x, pVec->y, 0.0f);
        NebulaVecNormalize(&vec, &vec);
        pVec->set(vec.x, vec.y);
        return false;
    }
};  // namespace MR

int main() {
    testSameAsBefore();
    testRayBits();
    testZones();
    testRaise();
    testPointerMeasures();
    if (sFailures != 0) {
        printf("%d failed\n", sFailures);
        return 1;
    }
    printf("native_star_ball_tilt_tests passed\n");
    return 0;
}
