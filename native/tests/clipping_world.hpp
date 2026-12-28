// SPDX-License-Identifier: GPL-3.0-only
// A small world for the tests of actors that act by whether they are seen: the game's own clipping (its judge, its
// actor and group holders) and an actor's own code run step by step as a scene runs them, under a camera and a window
// the test sets. What an actor asks of the rest of the game (LiveActor, MR) is answered here, plainly
// (clipping_world.cpp).
#pragma once

#include "Game/LiveActor/LiveActor.hpp"
#include "Game/Util/Table.hpp"

namespace ClippingWorld {
    // What the next actor's placement says.
    struct Placement {
        Vec3f mPos = Vec3f(0.0f, 0.0f, 0.0f);
        bool mArg0 = false;
        bool mArg1 = false;
        s32 mClippingGroup = -1;
    };

    struct State {
        Placement mPlacement;
        // The camera: its place, where it looks and its up (world Y); the vertical field of view, and the window's shape.
        Vec3f mEye = Vec3f(0.0f, 0.0f, 0.0f);
        Vec3f mLook = Vec3f(0.0f, 0.0f, 1.0f);
        f32 mFovy = 45.0f;
        f32 mAspect = 16.0f / 9.0f;
        bool mDemo = false;
        // What stands where the actor is, for one asking about its own place.
        bool mInDeath = false;
        bool mInWater = false;
        bool mWallBreaks = false;  // a wall that takes its blow
        s32 mEffectSteps = 30;     // how long an emitted effect lasts
        bool mRunAll = false;
        bool mConsoleDistance = false;  // the DRAW DISTANCE setting's Original
        // svc.viewport: a split screen's other view, looking from mViewEye along mViewLook; none unless mView is set.
        bool mView = false;
        Vec3f mViewEye = Vec3f(0.0f, 0.0f, 0.0f);
        Vec3f mViewLook = Vec3f(0.0f, 0.0f, -1.0f);
    };

    extern State sState;

    // An empty scene.
    void begin();
    // One step of the scene: the camera is set; clipping, then every actor that is not clipped.
    void step();
    void lookAt(const Vec3f& rAt);
    // Whether the player's screen shows any of the ball, by this test's own sums, with this step's camera or the one
    // before (the pictures drawn between the two).
    bool isOnScreen(const Vec3f& rPos, f32 radius);
    bool isShown(const LiveActor* pActor);
    // What the game's draw lists would hold: in the scene, its model on, and not taken out by clipping.
    bool isDrawn(const LiveActor* pActor);
    // An actor with no model and no draw code of its own.
    void drawsNothing(LiveActor* pActor);
}  // namespace ClippingWorld
