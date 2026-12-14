// Game/System/CameraFrame.hpp (A1.6): the pushed camera's axes square and unit at every step (CameraViewInterpolator: the
// console's side kept the length of up x front, so the view was no rotation and the renderer lerped the camera matrix
// instead of turning it), no roll flip where the wanted up passes the view axis (the console's 0.98 cone edge), and the
// twisted passage's rail coordinate taken only from a chord the point projects within (the console's || for &&).
#include "Game/System/CameraFrame.hpp"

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

    float length(const float* v) {
        return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    }

    float degrees(const float* a, const float* b) {
        float c = (a[0] * b[0] + a[1] * b[1] + a[2] * b[2]) / (length(a) * length(b));
        c = c > 1.0f ? 1.0f : (c < -1.0f ? -1.0f : c);
        return std::acos(c) * 57.29578f;
    }

    void squareAndUnit(const float* front, const float* side, const float* up, const char* what) {
        expect(near(length(side), 1.0f, 1e-5f), what);
        expect(near(length(up), 1.0f, 1e-5f), what);
        expect(near(NebulaCameraFrame::dot(side, up), 0.0f, 1e-5f), what);
        expect(near(NebulaCameraFrame::dot(side, front), 0.0f, 1e-5f), what);
        expect(near(NebulaCameraFrame::dot(up, front), 0.0f, 1e-5f), what);
        // A right-handed rotation: side x up = front.
        float c[3];
        NebulaCameraFrame::cross(side, up, c);
        expect(near(c[0], front[0], 1e-4f) && near(c[1], front[1], 1e-4f) && near(c[2], front[2], 1e-4f), what);
    }
}  // namespace

int main() {
    // A push that turns the view 60 degrees: the target's frame carried by the turn. The console's side = up x front has
    // length sin 30 there before anything normalises it.
    {
        const float fromFront[3] = {0.0f, 0.0f, 1.0f};
        const float fromUp[3] = {0.0f, 1.0f, 0.0f};
        const float front[3] = {0.0f, 0.8660254f, 0.5f};  // turned 60 degrees towards the up
        float side[3], up[3];
        expect(NebulaCameraFrame::carriedAxes(front, fromFront, fromUp, side, up), "a turned view makes axes");
        squareAndUnit(front, side, up, "a 60-degree push gives square unit axes (the view is a rotation)");
        expect(near(side[0], 1.0f, 1e-5f), "turning about the side keeps the side (no roll added)");
        expect(near(up[1], 0.5f, 1e-5f) && near(up[2], -0.8660254f, 1e-5f), "the up turned with the view by 60 degrees");
    }

    // The push turning the view a degree a step from the target's view through 170 degrees (past its up: where the
    // console's |up . front| crossed 0.98 and it switched to another up): the axes turn with it a degree a step, no flip.
    {
        const float fromFront[3] = {0.0f, 0.0f, 1.0f};
        const float fromUp[3] = {0.0f, 1.0f, 0.0f};
        float prevUp[3] = {0.0f, 1.0f, 0.0f};
        float prevSide[3] = {1.0f, 0.0f, 0.0f};
        float worstUp = 0.0f, worstSide = 0.0f;
        bool ok = true;
        for (int step = 0; step <= 170; step++) {
            const float angle = static_cast< float >(step) * 0.017453292f;
            const float front[3] = {0.0f, std::sin(angle), std::cos(angle)};
            float side[3], up[3];
            if (!NebulaCameraFrame::carriedAxes(front, fromFront, fromUp, side, up)) {
                ok = false;
                break;
            }
            squareAndUnit(front, side, up, "axes stay square and unit through the turn");
            const float u = degrees(prevUp, up), s = degrees(prevSide, side);
            worstUp = u > worstUp ? u : worstUp;
            worstSide = s > worstSide ? s : worstSide;
            for (int i = 0; i < 3; i++) {
                prevUp[i] = up[i];
                prevSide[i] = side[i];
            }
        }
        expect(ok, "axes stand at every step of the turn");
        expect(worstUp < 1.01f, "the up turns a degree a step with a degree of view turn (no flip at the cone edge)");
        expect(worstSide < 1e-2f, "the side never flips");
    }

    // A turn about the view axis itself carries nothing away: the roll is the target's.
    {
        const float fromFront[3] = {0.0f, 0.0f, 1.0f};
        const float fromUp[3] = {0.0f, 0.70710677f, 0.70710677f};  // not square to the front: laid square first
        const float front[3] = {0.0f, 0.0f, 1.0f};
        float side[3], up[3];
        expect(NebulaCameraFrame::carriedAxes(front, fromFront, fromUp, side, up), "an unturned view makes axes");
        squareAndUnit(front, side, up, "an up off square is laid square to the view (Gram-Schmidt)");
        expect(near(up[1], 1.0f, 1e-5f), "its square part is the up");
    }

    // The twisted passage: a straight rail (a coordinate is a place on x). The point projects within the chord behind:
    // that coordinate; within the chord ahead only: that one; within neither: the rail's nearest.
    {
        const auto project = [](float point) {
            return [point](float a, float b) {
                // The chord from a to b on a straight rail: the point's coordinate along it, not held to it.
                return a + (b - a) * ((point - a) / (b - a));
            };
        };
        expect(near(NebulaCameraFrame::nearestRailCoord(500.0f, 110.0f, project(450.0f)), 450.0f, 1e-3f), "a point behind takes the chord behind");
        expect(near(NebulaCameraFrame::nearestRailCoord(500.0f, 110.0f, project(560.0f)), 560.0f, 1e-3f),
               "a point ahead takes the chord ahead (the console's || never tried it)");
        expect(near(NebulaCameraFrame::nearestRailCoord(500.0f, 110.0f, project(900.0f)), 500.0f, 1e-3f),
               "a point past both chords keeps the rail's nearest (the console moved the camera 400 along the rail)");
        expect(near(NebulaCameraFrame::nearestRailCoord(500.0f, 110.0f, project(100.0f)), 500.0f, 1e-3f), "and so far behind");
    }

    // calcSafePose's up: a wanted up swept through the view axis turns over to the carried fallback with no step larger
    // than the sweep's own (the console's 0.98 switch jumped by the angle between the two ups), square and unit throughout.
    {
        const float front[3] = {0.0f, 0.0f, 1.0f};
        const float fallback[3] = {1.0f, 0.0f, 0.0f};  // the man's up carried onto this view: 90 degrees off the wanted's
        float last[3] = {0.0f, 0.0f, 0.0f};
        float worst = 0.0f;
        bool ok = true;
        for (int i = 0; i <= 900; ++i) {
            const float a = static_cast<float>(i) * 0.1f * 3.14159265f / 180.0f;  // 0 .. 90 degrees from up to the view axis
            const float wanted[3] = {0.0f, std::cos(a), std::sin(a)};
            float up[3];
            ok = ok && NebulaCameraFrame::safeUp(front, wanted, fallback, up);
            ok = ok && near(length(up), 1.0f, 1e-5f) && near(NebulaCameraFrame::dot(up, front), 0.0f, 1e-5f);
            if (i != 0) worst = std::fmax(worst, degrees(last, up));
            last[0] = up[0];
            last[1] = up[1];
            last[2] = up[2];
        }
        expect(ok, "the safe up is square to the view and unit at every step");
        expect(worst < 2.5f, "the safe up turns over to the fallback with no jump (at most 2.5 degrees a 0.1 degree step)");
        expect(near(last[0], 1.0f, 1e-5f), "an up along the view is the fallback");
        const float far[3] = {0.0f, 1.0f, 0.2f};
        float up[3];
        expect(NebulaCameraFrame::safeUp(front, far, fallback, up) && near(up[1], 1.0f, 1e-5f), "an up well off the view is its own, squared");
        const float none[3] = {0.0f, 0.0f, 0.0f};
        expect(NebulaCameraFrame::safeUp(front, none, fallback, up) && near(up[0], 1.0f, 1e-5f), "no up: the fallback");
    }

    // The first-person look: a held stick turns as fast either way, and the pitch reaches 85 degrees either way.
    {
        float a[2] = {0.0f, 0.0f}, r[2] = {0.0f, 0.0f};
        float b[2] = {0.0f, 0.0f}, s[2] = {0.0f, 0.0f};
        for (int i = 0; i < 300; ++i) {
            NebulaCameraFrame::lookStep(0.0f, 1.0f, a, r);
            NebulaCameraFrame::lookStep(0.0f, -1.0f, b, s);
        }
        expect(near(a[0], 85.0f, 1e-4f) && near(b[0], -85.0f, 1e-4f), "the pitch reaches +-85 degrees, no further");
        float c[2] = {0.0f, 0.0f}, t[2] = {0.0f, 0.0f};
        float d[2] = {0.0f, 0.0f}, u[2] = {0.0f, 0.0f};
        for (int i = 0; i < 6; ++i) {
            NebulaCameraFrame::lookStep(1.0f, 0.0f, c, t);
            NebulaCameraFrame::lookStep(-1.0f, 0.0f, d, u);
        }
        expect(near(c[1], -d[1], 1e-5f) && c[1] < 0.0f, "a held stick turns as fast left as right");
        float e[2] = {0.0f, 0.0f}, v[2] = {0.0f, 0.0f};
        for (int i = 0; i < 60; ++i) NebulaCameraFrame::lookStep(-1.0f, 0.0f, e, v);
        expect(near(v[1], 1.0f, 0.01f), "the turn rate's limit is the same both ways (1 at a full stick's balance)");
        // A small stick still turns: the host's deadzone was the only one (the console's 0.3 play left 0.25 dead).
        float g[2] = {0.0f, 0.0f}, w[2] = {0.0f, 0.0f};
        NebulaCameraFrame::lookStep(0.25f, 0.0f, g, w);
        expect(w[1] < 0.0f, "a quarter stick turns the look");
    }

    {
        // The pointer camera's pitch (A1.6): within cLookPitch either way with the tilt on top, the pointer's middle and a
        // pitch inside the limit unchanged, and symmetric about the tilt.
        const float limit = NebulaCameraFrame::cLookPitch * 3.14159265f / 180.0f;
        const float range = 3.14159265f / 2.0f;
        expect(near(NebulaCameraFrame::pointerPanPitch(1.0f, range, 0.0f), limit, 1e-5f), "the pointer at the top looks up to the limit, not the pole");
        expect(near(NebulaCameraFrame::pointerPanPitch(-1.0f, range, 0.0f), -limit, 1e-5f), "and down to the limit");
        // The view's pitch is the pan's less the tilt: a tilt up (positive) brings the limit nearer looking down.
        expect(near(NebulaCameraFrame::pointerPanPitch(-1.0f, range, 0.3f) - 0.3f, -limit, 1e-5f), "a tilt counts toward the limit");
        expect(near(NebulaCameraFrame::pointerPanPitch(1.0f, range, -0.3f) + 0.3f, limit, 1e-5f), "either way");
        expect(near(NebulaCameraFrame::pointerPanPitch(1.0f, range, 0.3f), range, 1e-5f), "a tilt away from the limit leaves the pan whole");
        expect(near(NebulaCameraFrame::pointerPanPitch(0.4f, range, 0.2f), 0.4f * range, 1e-5f), "a pitch inside the limit is the pointer's");
        expect(near(NebulaCameraFrame::pointerPanPitch(3.0f, 0.5f, 0.0f), 0.5f, 1e-5f), "the pointer's height is read within -1..1");
    }

    {
        // The median planet camera's target frame (A1.6): a rotation from axes leaned off square in a gravity's turn, its up
        // the gravity's, its front the player's squared to it; a front along the up takes the side's.
        const float side[3] = {0.9f, 0.3f, 0.1f};
        const float up[3] = {0.2f, 2.0f, -0.4f};
        const float front[3] = {-0.1f, 0.5f, 1.1f};
        float s[3], u[3], fr[3];
        expect(NebulaCameraFrame::targetAxes(side, up, front, s, u, fr), "a leaned target frame squares");
        squareAndUnit(fr, s, u, "the target frame is a rotation");
        float upUnit[3] = {up[0], up[1], up[2]};
        NebulaCameraFrame::normalize(upUnit);
        expect(degrees(u, upUnit) < 1e-3f, "the target frame keeps the gravity's up");
        expect(degrees(fr, front) < 25.0f && NebulaCameraFrame::dot(fr, front) > 0.0f, "the target frame's front leans no farther than it must");
        const float alongUp[3] = {0.0f, 3.0f, 0.0f};
        const float plainSide[3] = {1.0f, 0.0f, 0.0f};
        const float plainUp[3] = {0.0f, 1.0f, 0.0f};
        expect(NebulaCameraFrame::targetAxes(plainSide, plainUp, alongUp, s, u, fr) && fr[2] > 0.999f && s[0] > 0.999f,
               "a front along the up takes the side's (front = side x up)");
        const float none[3] = {0.0f, 0.0f, 0.0f};
        expect(!NebulaCameraFrame::targetAxes(plainSide, none, front, s, u, fr), "a target with no up keeps its axes");
    }

    {
        // The picture's near plane (A1.6, CameraViewInterpolator's wall ball sized at 16:9): its corner reaches no farther
        // from the view axis than the 16:9 picture's on any screen, and 16:9 or narrower keeps the camera's near.
        const float fovy = 45.0f;
        const float up = std::tan(fovy * 3.14159265f / 360.0f);
        auto tangents = [up](float aspect, float* across, float* tall) {
            const float t = aspect < 4.0f / 3.0f ? up * (4.0f / 3.0f) / aspect : up;
            *across = aspect * t;
            *tall = t;
        };
        float ballAcross = 0.0f, ballUp = 0.0f;
        tangents(16.0f / 9.0f, &ballAcross, &ballUp);
        const float ballCorner = 100.0f * std::sqrt(ballAcross * ballAcross + ballUp * ballUp);
        const float shapes[] = {16.0f / 9.0f, 4.0f / 3.0f, 1.6f, 1.85f, 2.0f, 19.5f / 9.0f, 21.0f / 9.0f, 32.0f / 9.0f, 48.0f / 9.0f, 9.0f / 16.0f, 1.0f};
        for (float aspect : shapes) {
            float across = 0.0f, tall = 0.0f;
            tangents(aspect, &across, &tall);
            const float pictureNear = NebulaCameraFrame::pictureNear(100.0f, across, tall, ballAcross, ballUp);
            const float corner = pictureNear * std::sqrt(across * across + tall * tall);
            expect(corner <= ballCorner * (1.0f + 1e-5f), "the picture's near corner stays inside the camera's wall ball");
            expect(pictureNear <= 100.0f, "the picture's near plane is never pushed out");
            const bool wider = across * across + tall * tall > ballAcross * ballAcross + ballUp * ballUp;
            expect(wider ? near(corner, ballCorner, ballCorner * 1e-5f) : pictureNear == 100.0f,
                   "a wider picture's corner meets the ball (pulled in no more than it must); a narrower keeps the near");
        }
        expect(NebulaCameraFrame::pictureNear(0.0f, 4.0f, 1.0f, 1.0f, 1.0f) == 0.0f, "no near plane is left alone");
    }

    if (failures != 0) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("PASS: camera axes square, unit and roll-continuous; rail coordinates only from chords they project within.\n");
    return 0;
}
