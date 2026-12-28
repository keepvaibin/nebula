// SPDX-License-Identifier: GPL-3.0-only
// Past the distance its level gives it, a thing in the player's view stops and stays drawn: a single model, and the
// members of a group that draws nothing itself (flowers, bushes, star pieces, fish), whether it has run before or is met
// from afar first. The clipping is the game's own code (clipping_world.hpp); the group is written as PlantGroup is.
#include "Game/LiveActor/ClippingActorHolder.hpp"
#include "Game/LiveActor/ClippingDirector.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "clipping_world.hpp"

#include <math.h>
#include <stdio.h>

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pWhat, const char* pWho, const char* pWhen) {
        if (!ok) {
            printf("FAILED: %s: %s, %s\n", pWho, pWhat, pWhen);
            sFailures++;
        }
    }

    class Still : public Nerve {
    public:
        void execute(Spine*) const override {}
    };
    const Still sStill;

    class Model : public LiveActor {
    public:
        explicit Model(const Vec3f& rPos) : LiveActor("model") {
            mPosition.set(rPos);
            initNerve(&sStill);
            appear();
        }
        void control() override { mRan++; }

        s32 mRan = 0;
    };

    class Group : public LiveActor {
    public:
        static const s32 cMembers = 4;

        Group(const Vec3f& rPos, bool says) : LiveActor("group") {
            mPosition.set(rPos);
            initNerve(&sStill);
            ClippingWorld::drawsNothing(this);
            if (says) {
                MR::setDrawnPastDistance(this);
            }
            for (s32 i = 0; i < cMembers; i++) {
                mMembers[i] = new Model(Vec3f(rPos.x + 50.0f * static_cast< f32 >(i), rPos.y, rPos.z));
                MR::invalidateClipping(mMembers[i]);
            }
            appear();
        }
        void startClipped() override {
            LiveActor::startClipped();
            for (Model* pMember : mMembers) {
                pMember->startClipped();
            }
        }
        void endClipped() override {
            LiveActor::endClipped();
            for (Model* pMember : mMembers) {
                pMember->endClipped();
            }
        }
        void control() override {}
        s32 countDrawn() const {
            s32 count = 0;
            for (const Model* pMember : mMembers) {
                count += ClippingWorld::isDrawn(pMember) ? 1 : 0;
            }
            return count;
        }

        Model* mMembers[cMembers];
    };

    void steps(int count) {
        for (int i = 0; i < count; i++) {
            ClippingWorld::step();
        }
    }

    const f32 cFar = 20000.0f;  // the default level's distance is 100 m = 10000 units

    // The camera at a distance from the two, looking at them or away.
    void stand(f32 away, bool looks) {
        ClippingWorld::sState.mEye.set(0.0f, 0.0f, -away);
        ClippingWorld::sState.mLook.set(0.0f, 0.0f, looks ? 1.0f : -1.0f);
    }

    void check(const Model* pModel, const Group* pGroup, bool drawn, bool runs, const char* pWhen) {
        expect(ClippingWorld::isDrawn(pModel) == drawn, drawn ? "is not drawn" : "is drawn", "a model", pWhen);
        expect(pGroup->countDrawn() == (drawn ? Group::cMembers : 0), drawn ? "is not drawn" : "is drawn", "a group's members", pWhen);
        expect(pModel->mFlag.mIsClipped == !runs, runs ? "stands still" : "runs", "a model", pWhen);
        for (const Model* pMember : pGroup->mMembers) {
            expect(pMember->mFlag.mIsClipped == !runs, runs ? "stands still" : "runs", "a group's member", pWhen);
            // The far scenery's rule reads it (MR::isDrawnFar): stopped and drawn.
            expect(pMember->mFlag.mIsDrawnClipped == (drawn && !runs), "does not know it is drawn far", "a group's member", pWhen);
        }
    }

    void testDistances() {
        ClippingWorld::begin();
        stand(3000.0f, true);
        const Model* const pModel = new Model(Vec3f(0.0f, 0.0f, 0.0f));
        const Group* const pGroup = new Group(Vec3f(200.0f, 0.0f, 0.0f), true);
        steps(3);
        check(pModel, pGroup, true, true, "near and in view");
        const s32 ran = pModel->mRan;
        for (int turn = 0; turn < 2; turn++) {
            stand(cFar, true);
            steps(3);
            check(pModel, pGroup, true, false, "gone far, in view");
            stand(cFar, false);
            steps(3);
            check(pModel, pGroup, false, false, "far and out of view");
            stand(cFar, true);
            steps(3);
            check(pModel, pGroup, true, false, "far and in view again");
        }
        stand(3000.0f, true);
        steps(3);
        check(pModel, pGroup, true, true, "near again");
        expect(pModel->mRan > ran, "does not run", "a model", "near again");
        stand(3000.0f, false);
        steps(3);
        check(pModel, pGroup, false, false, "near and out of view");
    }

    // The two halves of the walk, each step looked at: nothing drops out and comes back while in view.
    void testNeverDropsOnTheWay() {
        ClippingWorld::begin();
        stand(3000.0f, true);
        const Model* const pModel = new Model(Vec3f(0.0f, 0.0f, 0.0f));
        const Group* const pGroup = new Group(Vec3f(200.0f, 0.0f, 0.0f), true);
        steps(3);
        for (f32 away = 3000.0f; away < 40000.0f; away += 100.0f) {
            stand(away, true);
            steps(1);
            if (!ClippingWorld::isDrawn(pModel) || pGroup->countDrawn() != Group::cMembers) {
                expect(false, "drops out in view", "one of the two", "walking away");
                break;
            }
        }
        for (f32 away = 40000.0f; away > 3000.0f; away -= 100.0f) {
            stand(away, true);
            steps(1);
            if (!ClippingWorld::isDrawn(pModel) || pGroup->countDrawn() != Group::cMembers) {
                expect(false, "drops out in view", "one of the two", "walking back");
                break;
            }
        }
    }

    // Met from afar first: a group is scenery.
    void testMetFromAfar() {
        ClippingWorld::begin();
        stand(cFar, true);
        const Group* const pGroup = new Group(Vec3f(200.0f, 0.0f, 0.0f), true);
        steps(3);
        expect(pGroup->countDrawn() == Group::cMembers, "is not drawn", "a group's members", "met from afar");
        expect(pGroup->mFlag.mIsClipped, "runs", "a group", "met from afar");
    }

    // A group that does not say so is as before: nothing of its own is drawn, and its members go with it.
    void testSaysNothing() {
        ClippingWorld::begin();
        stand(3000.0f, true);
        const Group* const pGroup = new Group(Vec3f(200.0f, 0.0f, 0.0f), false);
        steps(3);
        stand(cFar, true);
        steps(3);
        expect(pGroup->countDrawn() == 0, "is drawn", "a silent group's members", "gone far, in view");
    }
    // DRAW DISTANCE Original: past its distance nothing is drawn, as on the console, and the setting changes in play both
    // ways without the camera or the actor moving.
    void testConsoleDistance() {
        ClippingWorld::begin();
        stand(3000.0f, true);
        const Model* const pModel = new Model(Vec3f(0.0f, 0.0f, 0.0f));
        const Group* const pGroup = new Group(Vec3f(200.0f, 0.0f, 0.0f), true);
        steps(3);
        stand(cFar, true);
        steps(3);
        check(pModel, pGroup, true, false, "far and in view");
        ClippingWorld::sState.mConsoleDistance = true;
        steps(2);
        check(pModel, pGroup, false, false, "Original chosen in play");
        ClippingWorld::sState.mConsoleDistance = false;
        steps(2);
        check(pModel, pGroup, true, false, "Original left in play");
        ClippingWorld::sState.mConsoleDistance = true;
        stand(3000.0f, true);
        steps(3);
        check(pModel, pGroup, true, true, "near under Original");
        ClippingWorld::sState.mConsoleDistance = false;
    }
}  // namespace

int main() {
    testConsoleDistance();
    testDistances();
    testNeverDropsOnTheWay();
    testMetFromAfar();
    testSaysNothing();
    printf(sFailures == 0 ? "drawn parts: passed\n" : "drawn parts: %d failed\n", sFailures);
    return sFailures == 0 ? 0 : 1;
}
