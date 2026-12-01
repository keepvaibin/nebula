// SPDX-License-Identifier: GPL-3.0-only
// The Star Pointer's speed for the game's rules (P-244): StarPointerController, the game's own, plays one recorded
// pointer on a 4:3, a 16:9 and a 21:9 screen. The velocity the rules read is the same in every bit on all three, in one
// space with the same units across and down, so the fireball, bell and cocoon rules answer alike; the screen positions
// and the screen step stay in the screen's units.
#include "Game/Screen/StarPointerController.hpp"
#include "Game/Screen/StarPointerDirector.hpp"
#include "Game/Screen/StarPointerSpace.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/PlayerInputUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/StarPointerUtil.hpp"

#include <stdio.h>
#include <string.h>

namespace {
    // The recorded input, one entry a step: the pointer on the picture, -1..1 across and down.
    struct Sample {
        bool on;
        f32 x;
        f32 y;
    };
    const Sample cRecorded[] = {
        {true, 0.0f, 0.0f},    {true, 0.004f, 0.0f},  {true, 0.019f, 0.0f},   {true, 0.040f, 0.0f},  {true, 0.108f, 0.0f},
        {true, 0.190f, 0.0f},  {true, 0.190f, 0.060f}, {true, 0.190f, 0.200f}, {true, 0.140f, 0.150f}, {true, -0.020f, -0.030f},
        {true, -0.020f, -0.030f}, {true, 0.700f, -0.030f}, {true, 0.750f, 0.0f},  {true, 0.752f, 0.002f}, {false, 0.0f, 0.0f},
        {false, 0.0f, 0.0f},   {true, -0.500f, 0.500f}, {true, -0.478f, 0.500f},
    };
    const u32 cSteps = sizeof(cRecorded) / sizeof(cRecorded[0]);

    // The three rules' own thresholds: FireBall (cReflectCursorSpeed), MagicBell (sPointerFlickSpeedSq) and
    // SpaceCocoon (sPointerSpeedMin).
    const f32 cFireBallSpeed = 30.0f;
    const f32 cBellSpeedSq = 64.0f;
    const f32 cCocoonSpeed = 5.0f;

    s32 sScreenWidth = 832;
    u32 sStep;
    u32 sSceneQueries;
    f32 sIdentity34[3][4] = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}};
    f32 sIdentity44[4][4] = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}};
    int sFailures;

    void expect(bool ok, const char* pWhat, u32 step) {
        if (!ok) {
            printf("FAIL %s (screen %d, step %u)\n", pWhat, static_cast< int >(sScreenWidth), static_cast< unsigned >(step));
            sFailures++;
        }
    }

    bool isNear(f32 a, f32 b) {
        return MR::abs(a - b) <= 0.001f;
    }

    bool isSameBits(f32 a, f32 b) {
        return memcmp(&a, &b, sizeof(f32)) == 0;
    }

    struct Step {
        Vec2f screen;
        Vec2f velocity;
        Vec2f delta;
        f32 speed;
        bool fireBall;
        bool bell;
        bool cocoon;
    };

    void play(s32 screenWidth, Step* pOut) {
        sScreenWidth = screenWidth;
        StarPointerController controller;
        controller.initAndSetPort(0);
        for (sStep = 0; sStep < cSteps; sStep++) {
            controller.movement(true);
            Step& rStep = pOut[sStep];
            rStep.screen = controller.mInfo.mPos;
            rStep.velocity = controller.mScreenVel;
            rStep.delta = controller.mScreenDelta;
            rStep.speed = controller.mScreenSpeed;
            rStep.fireBall = cFireBallSpeed < rStep.velocity.length();
            rStep.bell = rStep.velocity.x * rStep.velocity.x + rStep.velocity.y * rStep.velocity.y > cBellSpeedSq;
            rStep.cocoon = rStep.speed > cCocoonSpeed;
        }
        delete[] controller.mNextPastPosition;
    }
}  // namespace

// What the controller takes from the rest of the game.
namespace MR {
    s32 getScreenWidth() {
        return sScreenWidth;
    }

    void getPointerPastPos(Vec2f* pPos, s32, s32) {
        pPos->set(cRecorded[sStep].x, cRecorded[sStep].y);
    }

    s32 getPointerPastCount(s32) {
        return cRecorded[sStep].on ? 1 : 0;
    }

    bool isPointerInScreen(s32) {
        return cRecorded[sStep].on;
    }

    f32 getPointerDistance(s32) {
        return 1.0f;
    }

    MtxPtr getStarPointerViewMtx() {
        return sIdentity34;
    }

    Mtx44Ptr getStarPointerProjMtx() {
        return sIdentity44;
    }

    void calcScenePointUnderScreen(Vec3f* pWorldPos, const Vec2f&, MtxPtr, Mtx44Ptr) {
        pWorldPos->zero();
        sSceneQueries++;
    }

    bool normalizeOrZero(Vec3f* pVec) {
        const f32 length = pVec->length();
        if (length < 0.001f) {
            pVec->zero();
            return true;
        }
        pVec->set(pVec->x / length, pVec->y / length, pVec->z / length);
        return false;
    }
};  // namespace MR

namespace StarPointerFunction {
    bool isInScreen(const Vec2f& rPos, f32 marginX, f32 marginY) {
        return !(rPos.x < marginX || rPos.y < marginY || sScreenWidth - marginX < rPos.x || MR::getScreenHeight() - marginY < rPos.y);
    }

    bool forceInsideScreenEdge(Vec2f* pPos) {
        pPos->x = pPos->x < 0.0f ? 0.0f : sScreenWidth < pPos->x ? static_cast< f32 >(sScreenWidth) : pPos->x;
        pPos->y = pPos->y < 0.0f ? 0.0f : MR::getScreenHeight() < pPos->y ? static_cast< f32 >(MR::getScreenHeight()) : pPos->y;
        return false;
    }

    // The pointer goes just past the edge it was moving to; the recording leaves the picture slowly, so it is not asked.
    bool forceOutsideScreenEdge(Vec2f*, const Vec2f&, const Vec2f&, f32, f32) {
        return false;
    }
};  // namespace StarPointerFunction

int main() {
    const s32 widths[] = {624, 832, 1092};  // 4:3, 16:9, 21:9
    Step played[3][cSteps];
    for (u32 screen = 0; screen < 3; screen++) {
        play(widths[screen], played[screen]);
    }

    sScreenWidth = 832;
    u32 fired = 0;
    u32 rang = 0;
    u32 touched = 0;
    for (u32 step = 0; step < cSteps; step++) {
        const Step& rWide = played[1][step];
        for (u32 screen = 0; screen < 3; screen++) {
            const Step& rStep = played[screen][step];
            sScreenWidth = widths[screen];
            expect(isSameBits(rStep.velocity.x, rWide.velocity.x) && isSameBits(rStep.velocity.y, rWide.velocity.y) &&
                       isSameBits(rStep.speed, rWide.speed),
                   "the rules' velocity and speed are those of the 16:9 screen in every bit", step);
            expect(rStep.fireBall == rWide.fireBall, "the fireball reflects alike", step);
            expect(rStep.bell == rWide.bell, "the bell rings alike", step);
            expect(rStep.cocoon == rWide.cocoon, "the cocoon is touched alike", step);
            if (cRecorded[step].on) {
                expect(isNear(rStep.screen.x, (cRecorded[step].x + 1.0f) * widths[screen] * 0.5f) &&
                           isNear(rStep.screen.y, (cRecorded[step].y + 1.0f) * 228.0f),
                       "the screen position is in the screen's units", step);
            }
            if (step > 0) {
                expect(isNear(rStep.delta.x, rStep.screen.x - played[screen][step - 1].screen.x) &&
                           isNear(rStep.delta.y, rStep.screen.y - played[screen][step - 1].screen.y),
                       "the screen step is the difference of the screen positions", step);
            }
        }
        fired += rWide.fireBall ? 1u : 0u;
        rang += rWide.bell ? 1u : 0u;
        touched += rWide.cocoon ? 1u : 0u;
    }
    sScreenWidth = 832;
    // The rules both answer and do not over the recording, so equal answers say something.
    expect(fired > 0 && fired < cSteps && rang > fired && rang < cSteps && touched >= rang && touched < cSteps,
           "the recording reaches every rule and stays under it too", 0);
    // The rules' space: 16/9 of the screen's height across, the same units across and down.
    const f32 across = 456.0f * 16.0f / 9.0f;
    expect(isNear(played[1][4].velocity.x, (0.108f - 0.040f) * across * 0.5f) && played[1][4].velocity.y == 0.0f,
           "a step across the picture, in the rules' units", 4);
    expect(isNear(played[1][7].velocity.y, (0.200f - 0.060f) * 456.0f * 0.5f) && played[1][7].velocity.x == 0.0f,
           "a step down the picture, in the screen's height units", 7);
    Vec2f right;
    Vec2f down;
    StarPointerSpace::pictureToRules(&right, Vec2f(0.1f * 9.0f / 16.0f, 0.0f));
    StarPointerSpace::pictureToRules(&down, Vec2f(0.0f, 0.1f));
    expect(isNear(right.x - across * 0.5f, down.y - 228.0f), "equal distances on a 16:9 picture are equal units", 0);
    // Off the picture the pointer rests where it left: no speed.
    expect(played[0][15].speed == 0.0f && played[2][15].speed == 0.0f, "a pointer off the picture has no speed", 15);
    // The scene is asked only while the pointer is on a unit of the screen, on every screen alike.
    expect(sSceneQueries > 0 && sSceneQueries % 3 == 0, "the scene query follows the screen", 0);

    if (sFailures != 0) {
        printf("%d failed\n", sFailures);
        return 1;
    }
    printf("native_star_pointer_rules_tests passed\n");
    return 0;
}
