// SPDX-License-Identifier: GPL-3.0-only
// svc.viewport's culling union: what only another view of the split screen can see runs and is drawn, as long as that
// view is open. The clipping is the game's own code (clipping_world.hpp).
#include "Game/LiveActor/ClippingDirector.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "clipping_world.hpp"

#include <stdio.h>

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAILED: %s\n", pWhat);
            sFailures++;
        }
    }

    class Still : public Nerve {
    public:
        void execute(Spine*) const override {}
    };
    const Still sStill;

    class Still3D : public LiveActor {
    public:
        explicit Still3D(const Vec3f& rPos) : LiveActor("model") {
            mPosition.set(rPos);
            initNerve(&sStill);
            appear();
        }
        void control() override { mRan++; }

        s32 mRan = 0;
    };

    void steps(s32 count) {
        for (s32 i = 0; i < count; i++) {
            ClippingWorld::step();
        }
    }
}  // namespace

int main() {
    ClippingWorld::begin();
    Still3D* pAhead = new Still3D(Vec3f(0.0f, 0.0f, 3000.0f));
    Still3D* pBehind = new Still3D(Vec3f(0.0f, 0.0f, -3000.0f));
    steps(120);
    expect(ClippingWorld::isDrawn(pAhead), "one screen: what is ahead of the camera is drawn");
    expect(!ClippingWorld::isDrawn(pBehind), "one screen: what is behind the camera is left out");

    ClippingWorld::sState.mView = true;  // a view that looks back
    steps(120);
    const s32 ran = pBehind->mRan;
    steps(10);
    expect(ClippingWorld::isDrawn(pBehind), "a second view: what only it sees is drawn");
    expect(pBehind->mRan == ran + 10, "a second view: what only it sees runs every step");
    expect(ClippingWorld::isDrawn(pAhead), "a second view: what the game's camera sees is still drawn");

    ClippingWorld::sState.mView = false;
    steps(120);
    expect(!ClippingWorld::isDrawn(pBehind), "the view closed: what is behind the camera is left out again");

    if (sFailures != 0) {
        printf("%d failures\n", sFailures);
        return 1;
    }
    printf("view clipping: all pass\n");
    return 0;
}
