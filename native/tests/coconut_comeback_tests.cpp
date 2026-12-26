// SPDX-License-Identifier: GPL-3.0-only
// A broken, sunk or fallen coconut comes back as soon as its place is off the player's screen, on every shape of
// screen, and never while its place is on it. The nut and the clipping are the game's own code (clipping_world.hpp).
#include "Game/LiveActor/ClippingJudge.hpp"
#include "Game/MapObj/CocoNut.hpp"
#include "clipping_world.hpp"

#include <math.h>
#include <stdio.h>

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pWhat, const char* pCase, f32 aspect) {
        if (!ok) {
            printf("FAILED: %s (%s, screen %.3f)\n", pWhat, pCase, aspect);
            sFailures++;
        }
    }

    enum End { End_Fall, End_Water, End_Wall };
    const char* const cEndNames[] = {"fallen", "sunk", "broken on an enemy"};

    const Vec3f cPlace(0.0f, 0.0f, 2000.0f);
    const Vec3f cPlaceBeside(200.0f, 0.0f, 2100.0f);
    const f32 cClipRadius = 300.0f;
    // Every shape offered, from a phone held upright to three monitors.
    const f32 cAspects[] = {9.0f / 21.0f, 9.0f / 16.0f, 4.0f / 3.0f, 16.0f / 9.0f, 21.0f / 9.0f, 32.0f / 9.0f};

    CocoNut* place(const Vec3f& rPos, bool respawnsUnseen, s32 group) {
        ClippingWorld::sState.mPlacement.mPos = rPos;
        ClippingWorld::sState.mPlacement.mArg1 = respawnsUnseen;
        ClippingWorld::sState.mPlacement.mClippingGroup = group;
        CocoNut* const pNut = new CocoNut("CocoNut");
        pNut->init(TableIter());
        pNut->initAfterPlacement();
        return pNut;
    }

    void steps(int count) {
        for (int i = 0; i < count; i++) {
            ClippingWorld::step();
        }
    }

    // One nut meets its end; the others stand on.
    void end(CocoNut* pNut, End how) {
        if (how == End_Fall) {
            ClippingWorld::sState.mInDeath = true;
        } else if (how == End_Water) {
            ClippingWorld::sState.mInWater = true;
        } else {
            ClippingWorld::sState.mWallBreaks = true;
        }
        pNut->receiveMsgPlayerAttack(0, pNut->getSensor("body"), pNut->getSensor("body"));
        for (int i = 0; i < 10 && ClippingWorld::isShown(pNut); i++) {
            ClippingWorld::step();
        }
        ClippingWorld::sState.mInDeath = false;
        ClippingWorld::sState.mInWater = false;
        ClippingWorld::sState.mWallBreaks = false;
    }

    void turnTo(f32 degrees) {
        const f32 angle = degrees * 3.14159265f / 180.0f;
        ClippingWorld::sState.mLook.set(sinf(angle), 0.0f, cosf(angle));
    }

    CocoNut* start(f32 aspect, bool respawnsUnseen = false, s32 group = -1) {
        ClippingWorld::begin();
        ClippingWorld::sState.mAspect = aspect;
        turnTo(0.0f);
        CocoNut* const pNut = place(cPlace, respawnsUnseen, group);
        steps(5);
        return pNut;
    }

    // The nut stands where it was placed, and nobody saw it appear. True in the step it comes back.
    bool cameBack(const CocoNut* pNut, bool before, const char* pCase, f32 aspect) {
        const bool now = ClippingWorld::isShown(pNut);
        if (now && !before) {
            expect(!ClippingWorld::isOnScreen(cPlace, 60.0f), "comes back on the screen", pCase, aspect);
            expect(pNut->mPosition.x == cPlace.x && pNut->mPosition.z == cPlace.z, "comes back in another place", pCase, aspect);
        }
        return now && !before;
    }

    // Broken while its place is on the screen: gone for as long as the place is watched; the camera turns away slowly,
    // and it is back within two steps of the place's clipping ball leaving the picture.
    void looksAway() {
        for (const f32 aspect : cAspects) {
            for (int how = 0; how < 3; how++) {
                CocoNut* const pNut = start(aspect);
                end(pNut, static_cast< End >(how));
                expect(!ClippingWorld::isShown(pNut), "the nut is gone", cEndNames[how], aspect);
                steps(600);
                expect(!ClippingWorld::isShown(pNut), "stays gone while its place is watched", cEndNames[how], aspect);
                int late = 0;
                bool back = false;
                for (f32 degrees = 0.0f; degrees <= 180.0f && !back; degrees += 1.5f) {
                    turnTo(degrees);
                    ClippingWorld::step();
                    back = cameBack(pNut, false, cEndNames[how], aspect);
                    late += !ClippingWorld::isOnScreen(cPlace, cClipRadius) ? 1 : 0;
                }
                expect(back, "comes back once its place is off the screen", cEndNames[how], aspect);
                expect(late <= 2, "comes back at once, not later", cEndNames[how], aspect);
            }
        }
    }

    // The camera is turned just past the picture's edge, far inside the volume every screen runs, and stays there.
    void justOffTheScreen() {
        for (const f32 aspect : cAspects) {
            CocoNut* const pNut = start(aspect);
            end(pNut, End_Fall);
            f32 degrees = 0.0f;
            while (ClippingWorld::isOnScreen(cPlace, cClipRadius + 20.0f)) {
                degrees += 0.5f;
                turnTo(degrees);
                steps(2);
            }
            expect(aspect > 3.0f || !MR::getClippingJudge()->isJudgedUnseen(cPlace, cClipRadius, 0), "the place is still in the wide volume", "edge", aspect);
            steps(60);
            expect(ClippingWorld::isShown(pNut), "back just off the screen's edge", "edge", aspect);
        }
    }

    // Broken where nobody was looking all along.
    void neverSeen() {
        for (const f32 aspect : cAspects) {
            CocoNut* const pNut = start(aspect);
            turnTo(170.0f);
            pNut->receiveMsgPlayerAttack(0, pNut->getSensor("body"), pNut->getSensor("body"));
            ClippingWorld::sState.mInWater = true;
            // Off the screen and asleep: rolling again only once something wakes it, as a nut pushed there would be.
            MR::invalidateClipping(pNut);
            steps(3);
            ClippingWorld::sState.mInWater = false;
            expect(!ClippingWorld::isShown(pNut), "sunk behind the camera", "never seen", aspect);
            steps(ClippingWorld::sState.mEffectSteps + 5);
            expect(ClippingWorld::isShown(pNut), "back though nobody ever looked", "never seen", aspect);
        }
    }

    // A demo at the wrong moment: its place leaves the screen while the demo plays, and the nut waits for the demo's
    // end, then comes back though the place left the screen long ago.
    void duringADemo() {
        for (const f32 aspect : cAspects) {
            for (int far = 0; far < 2; far++) {
                CocoNut* const pNut = start(aspect);
                end(pNut, End_Fall);
                steps(60);
                ClippingWorld::sState.mDemo = true;
                steps(2);
                // Just past the edge, or right behind the camera.
                turnTo(far ? 180.0f : 78.0f);
                steps(200);
                expect(!ClippingWorld::isShown(pNut), "waits while the demo plays", "demo", aspect);
                ClippingWorld::sState.mDemo = false;
                steps(2);
                expect(ClippingWorld::isShown(pNut), "back when the demo is over", "demo", aspect);
            }
            // The demo ends with the place on the screen: not there, then as ever.
            CocoNut* const pNut = start(aspect);
            end(pNut, End_Fall);
            steps(60);
            ClippingWorld::sState.mDemo = true;
            turnTo(180.0f);
            steps(100);
            turnTo(0.0f);
            steps(2);
            ClippingWorld::sState.mDemo = false;
            steps(100);
            expect(!ClippingWorld::isShown(pNut), "does not pop in when a demo ends", "demo", aspect);
            turnTo(180.0f);
            steps(3);
            expect(ClippingWorld::isShown(pNut), "back after the demo and a look away", "demo", aspect);
        }
    }

    // Nuts of one clipping group sleep and wake together (Sand Spiral's): one breaks and the whole group goes to sleep in
    // the middle of its breaking; when the camera is back on its place at a stroke it is there. A demo then changes
    // nothing for good.
    void inAGroup() {
        for (const f32 aspect : cAspects) {
            for (int demo = 0; demo < 2; demo++) {
                CocoNut* const pNut = start(aspect, false, 7);
                CocoNut* const pOther = place(cPlaceBeside, false, 7);
                steps(5);
                end(pNut, End_Fall);
                expect(ClippingWorld::isShown(pOther), "the other nut stands", "group", aspect);
                ClippingWorld::sState.mDemo = demo != 0;
                turnTo(180.0f);
                steps(200);
                expect(MR::isClipped(pOther) || demo != 0, "the group sleeps", "group", aspect);
                ClippingWorld::sState.mDemo = false;
                steps(3);
                turnTo(0.0f);
                steps(3);
                expect(ClippingWorld::isShown(pNut) && ClippingWorld::isShown(pOther), "both nuts stand when the camera is back", "group", aspect);
                expect(!MR::isClipped(pNut) && !MR::isClipped(pOther), "both nuts are awake", "group", aspect);
            }
            // Broken and watched: gone, then back past the edge with the group still awake.
            CocoNut* const pNut = start(aspect, false, 7);
            place(cPlaceBeside, false, 7);
            steps(5);
            end(pNut, End_Water);
            steps(100);
            expect(!ClippingWorld::isShown(pNut), "stays gone while watched", "group", aspect);
            bool back = false;
            for (f32 degrees = 0.0f; degrees <= 180.0f && !back; degrees += 1.5f) {
                turnTo(degrees);
                ClippingWorld::step();
                back = cameBack(pNut, false, "group", aspect);
            }
            expect(back, "comes back", "group", aspect);
        }
    }

    // A window made wider in play while the nut waits: its place, off the narrow screen, is on the wide one.
    void windowResized() {
        CocoNut* const pNut = start(16.0f / 9.0f);
        end(pNut, End_Fall);
        steps(100);
        ClippingWorld::sState.mAspect = 32.0f / 9.0f;
        ClippingWorld::step();
        turnTo(48.0f);
        steps(100);
        expect(!ClippingWorld::isShown(pNut), "waits for the wide screen's edge", "resized", 32.0f / 9.0f);
        ClippingWorld::sState.mAspect = 16.0f / 9.0f;
        steps(3);
        expect(ClippingWorld::isShown(pNut), "back once the screen is narrow again", "resized", 16.0f / 9.0f);
    }

    // The step a cut hides the place, the pictures before it are still drawn from the old camera.
    void aCut() {
        for (const f32 aspect : cAspects) {
            CocoNut* const pNut = start(aspect);
            end(pNut, End_Fall);
            steps(100);
            turnTo(180.0f);
            ClippingWorld::step();
            expect(!ClippingWorld::isShown(pNut), "not in the cut's own step", "cut", aspect);
            ClippingWorld::step();
            cameBack(pNut, false, "cut", aspect);
            expect(ClippingWorld::isShown(pNut), "in the step after it", "cut", aspect);
        }
    }

    // Obj_arg1: a nut that goes back to its place whenever it is out of range, whole or not. It leaves in one place and
    // stands in its own; with its place on the screen it waits.
    void respawnsUnseen() {
        for (const f32 aspect : cAspects) {
            CocoNut* const pNut = start(aspect, true);
            pNut->mPosition.set(0.0f, 0.0f, -2000.0f);
            steps(3);
            expect(!ClippingWorld::isShown(pNut), "waits: its place is on the screen", "respawns", aspect);
            expect(!MR::isClipped(pNut), "waits awake", "respawns", aspect);
            turnTo(180.0f);
            steps(3);
            expect(ClippingWorld::isShown(pNut) && pNut->mPosition.z == cPlace.z, "back in its place", "respawns", aspect);
            turnTo(0.0f);
            steps(3);
            expect(ClippingWorld::isShown(pNut) && !MR::isClipped(pNut), "stands there", "respawns", aspect);
        }
    }
}  // namespace

int main() {
    looksAway();
    justOffTheScreen();
    neverSeen();
    duringADemo();
    inAGroup();
    windowResized();
    aCut();
    respawnsUnseen();
    if (sFailures != 0) {
        printf("%d failed\n", sFailures);
        return 1;
    }
    printf("coconuts come back\n");
    return 0;
}
