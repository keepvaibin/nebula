// SPDX-License-Identifier: GPL-3.0-only
// Seven rules send a thing back to where it starts only while nobody sees it: meteors (one at a time and in a row), a
// bat, a Topmini that hides, a Blooper, a Meramera, the battleship's sinking steps and a stray Luma. Each is the game's
// own text (cut_functions.py), run in the small world of clipping_world.hpp with the thing at places all round the
// picture, on six shapes of screen: off the player's screen it goes home, on it never. 2.0.0 asked the volume actors run
// in, 155 by 120 degrees on every screen, and a thing beside the picture stayed away.
#include "clipping_world.hpp"

#define private public  // the launcher's own fields
#include "Game/MapObj/MeteorStrikeLauncher.hpp"
#undef private
#include "Game/Enemy/BasaBasa.hpp"
#include "Game/Enemy/BegomanSpring.hpp"
#include "Game/Enemy/BegomanSpringHead.hpp"
#define private public
#include "Game/Enemy/Gesso.hpp"
#undef private
#include "Game/Enemy/Meramera.hpp"
#include "Game/LiveActor/ClippingDirector.hpp"
#include "Game/LiveActor/ClippingJudge.hpp"
#include "Game/LiveActor/HitSensor.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/MapObj/MeteorStrike.hpp"
#include "Game/MapObj/SpaceShipStep.hpp"
#include "Game/NPC/StrayTico.hpp"
#include "Game/System/GameRules.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/Util.hpp"

#include <math.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>

using namespace ClippingWorld;

#include "home_rules_cut.inc"

namespace {
    Vec3f sPlayer(0.0f, 0.0f, 0.0f);
    Vec3f sMeteorPlace(0.0f, 0.0f, 0.0f);
    bool sIsHome = false;

    bool isWithin(const Vec3f& rA, const Vec3f& rB, f32 distance) {
        Vec3f d;
        d.sub(rA, rB);
        return d.dot(d) < distance * distance;
    }

    // An actor of a class whose file is not here: its fields all 0 but the base's, which are an actor's.
    template < typename T >
    T* make(const Vec3f& rPos) {
        LiveActor* const pActor = new (calloc(1, sizeof(T))) LiveActor("a thing with a home");
        static struct Idle : Nerve {
            void execute(Spine*) const override {
            }
        } sIdle;
        pActor->initNerve(&sIdle);
        pActor->mPosition.set(rPos);
        return static_cast< T* >(pActor);
    }

    // Each: the thing at rPlace (and its home at rHome where the rule asks for both) for ten seconds; whether it went home.
    const s32 cSteps = 600;
    const Vec3f cFarOff(0.0f, 0.0f, -9000.0f);

    bool meteor(const Vec3f& rPlace, bool isRow) {
        MeteorStrike* pStrike = make< MeteorStrike >(rPlace);
        sMeteorPlace.set(rPlace);
        MeteorStrikeLauncher* const pLauncher = make< MeteorStrikeLauncher >(cFarOff);
        pLauncher->mMeteorStrikeArray = &pStrike;
        pLauncher->mMeteorStrikeCount = 1;
        pLauncher->mIntervalStep = 60;
        pLauncher->mIsMeteorStrike = true;
        pLauncher->mIsValidMultiMeteor = isRow;
        pLauncher->create();
        return !pStrike->mFlag.mIsDead;
    }
    bool meteorAlone(const Vec3f& rPlace, const Vec3f&) {
        return meteor(rPlace, false);
    }
    bool meteorInRow(const Vec3f& rPlace, const Vec3f&) {
        return meteor(rPlace, true);
    }
    bool bat(const Vec3f& rPlace, const Vec3f&) {
        BasaBasa* const pBat = make< BasaBasa >(rPlace);
        pBat->mHomePos.set(cFarOff);
        for (s32 i = 0; i < cSteps; i++) {
            if (pBat->tryClippingAndResetPos()) {
                return isWithin(pBat->mPosition, cFarOff, 1.0f);
            }
        }
        return false;
    }
    bool topmini(const Vec3f& rPlace, const Vec3f& rHome) {
        BegomanSpring* const pTop = make< BegomanSpring >(rPlace);
        pTop->mHead = static_cast< BegomanSpringHead* >(calloc(1, sizeof(BegomanSpringHead)));
        pTop->mIsHideType = true;
        pTop->mHidePos.set(rHome);
        for (s32 i = 0; i < cSteps && !pTop->isNerve(GET_NERVE(BegomanSpring, HostTypeNrvHide)); i++) {
            pTop->BegomanSpring::control();
        }
        return pTop->isNerve(GET_NERVE(BegomanSpring, HostTypeNrvHide)) && isWithin(pTop->mPosition, rHome, 1.0f);
    }
    bool blooper(const Vec3f& rPlace, const Vec3f&) {
        Gesso* const pGesso = make< Gesso >(rPlace);
        pGesso->mInitPos.set(cFarOff);
        for (s32 i = 0; i < cSteps; i++) {
            if (pGesso->clipAndInitPos()) {
                return isWithin(pGesso->mPosition, cFarOff, 1.0f);
            }
        }
        return false;
    }
    bool meramera(const Vec3f& rPlace, const Vec3f& rHome) {
        Meramera* const pMeramera = make< Meramera >(rPlace);
        pMeramera->mHomePosition.set(rHome);
        for (s32 i = 0; i < cSteps && !sIsHome; i++) {
            pMeramera->tryRecovery();
        }
        return sIsHome;
    }
    bool shipStep(const Vec3f& rPlace, const Vec3f&) {
        SpaceShipStep* const pStep = make< SpaceShipStep >(Vec3f(0.0f, 0.0f, 4000.0f));
        pStep->updateResetToInitPosCheck();  // seen once, then carried off
        pStep->mPosition.set(rPlace);
        for (s32 i = 0; i < cSteps && !sIsHome; i++) {
            pStep->updateResetToInitPosCheck();
        }
        return sIsHome;
    }
    bool strayLuma(const Vec3f& rPlace, const Vec3f& rHome) {
        StrayTico* const pTico = make< StrayTico >(rPlace);
        pTico->mWarpPos.set(cFarOff);
        sPlayer.set(rHome);  // it warps to where the player was
        for (s32 i = 0; i < cSteps; i++) {
            pTico->updateWarp();
        }
        return isWithin(pTico->mPosition, rHome, 1.0f);
    }

    const struct {
        const char* mName;
        bool (*mGoesHome)(const Vec3f&, const Vec3f&);
        f32 mRadius;  // of the ball the rule asks for
        bool mAsksHome;
    } cRules[] = {{"a meteor", meteorAlone, 200.0f, false}, {"meteors in a row", meteorInRow, 200.0f, false}, {"a bat", bat, 100.0f, false},
                  {"a hiding Topmini", topmini, 100.0f, true}, {"a Blooper", blooper, 100.0f, false}, {"a Meramera", meramera, 100.0f, true},
                  {"a sinking step", shipStep, 700.0f, false}, {"a stray Luma", strayLuma, 200.0f, true}};

    const struct {
        const char* mName;
        f32 mAspect;
    } cShapes[] = {{"16:9", 16.0f / 9.0f}, {"4:3", 4.0f / 3.0f}, {"21:9", 21.0f / 9.0f}, {"32:9", 32.0f / 9.0f}, {"48:9", 48.0f / 9.0f}, {"9:20", 9.0f / 20.0f}};
}  // namespace

// What the seven ask of the rest of the game.
void BegomanSpring::updateCamera() {
}
bool BegomanSpring::isNrvStarPointerBindable() const {
    return false;
}
void BegomanBase::control() {
}
bool BegomanBase::checkTouchElectricRail(bool) {
    return false;
}
bool BegomanBase::incAndCheckTiredCounter() {
    return false;
}
bool BegomanBase::isInWaterAndSetWaterNerve(const Nerve*, Pos3f*) {
    return false;
}
bool BegomanBase::tryAndSetStarPointerBind(const Nerve*) {
    return false;
}
void BegomanBase::preventSwingby(f32) {
}
void BegomanBase::preventSlopeBlow(f32) {
}
void HitSensor::invalidate() {
}
bool GameRules::begomanFireProof() {
    return false;
}
void Meramera::resetAppear() {
    sIsHome = true;
}
void MapObjActorUtil::resetRailMoverToInitPos(const MapObjActor*) {
    sIsHome = true;
}
MeteorStrike* MeteorStrikeLauncher::getUnusedMeteorStrike() {
    return mMeteorStrikeArray[0];
}
void MeteorStrike::appear(s32) {
    LiveActor::appear();
}
bool MeteorStrike::getMovedPos(Vec3f* pPos, s32) const {
    pPos->set(sMeteorPlace);
    return true;
}
namespace MR {
    bool isOutOfPicture(const Vec3f& rPos, f32 radius) {
        return getClippingDirector()->mJudge->isOutOfPicture(rPos, radius);
    }
    // 2.0.0's question, for the fault planted back.
    bool isJudgedUnseen(const Vec3f& rPos, f32 radius) {
        return getClippingDirector()->mJudge->isJudgedUnseen(rPos, radius, 0);
    }
    bool isNearPlayer(const LiveActor* pActor, f32 distance) {
        return isWithin(pActor->mPosition, sPlayer, distance);
    }
    bool isNearPlayer(const Vec3f& rPos, f32 distance) {
        return isWithin(rPos, sPlayer, distance);
    }
    bool isNearPlayerAnyTime(const LiveActor* pActor, f32 distance) {
        return isWithin(pActor->mPosition, sPlayer, distance);
    }
    Vec3f* getPlayerCenterPos() {
        return &sPlayer;
    }
    void resetPosition(LiveActor* pActor, const Vec3f& rPos) {
        pActor->mPosition.set(rPos);
    }
    bool isBindedGroundDamageFire(const LiveActor*) {
        return false;
    }
    bool isPressedRoofAndGround(const LiveActor*) {
        return false;
    }
}  // namespace MR

int main() {
    s32 bad = 0, off = 0, on = 0;
    for (const auto& rShape : cShapes) {
        for (const auto& rRule : cRules) {
            s32 stayed = 0, popped = 0;
            for (s32 turn = 0; turn < 16; turn++) {
                for (s32 angle = 0; angle <= 85; angle += 5) {
                    begin();
                    sIsHome = false;
                    sPlayer.set(0.0f, 0.0f, -3000.0f);
                    sState.mAspect = rShape.mAspect;
                    step();
                    step();
                    // 4000 units off, `angle` degrees from the look, all round the picture; home stands behind the camera
                    // or, for the rules that ask for it too, where the thing stands with the thing behind.
                    const f32 out = angle * 3.14159265f / 180.0f;
                    const f32 round = turn * 3.14159265f / 8.0f;
                    const Vec3f place(4000.0f * sinf(out) * cosf(round), 4000.0f * sinf(out) * sinf(round), 4000.0f * cosf(out));
                    make< Gesso >(cFarOff)->getSensor("body")->mRadius = rRule.mRadius;
                    // At the very edge the two sums may differ in the last digit.
                    const bool isOn = isOnScreen(place, rRule.mRadius);
                    if (isOn != isOnScreen(place, rRule.mRadius + 5.0f) || isOn != isOnScreen(place, rRule.mRadius - 5.0f)) {
                        continue;
                    }
                    (isOn ? on : off)++;
                    const bool wentHome = rRule.mGoesHome(place, cFarOff);
                    stayed += !isOn && !wentHome;
                    popped += isOn && wentHome;
                    if (rRule.mAsksHome) {
                        begin();
                        sIsHome = false;
                        sState.mAspect = rShape.mAspect;
                        step();
                        step();
                        sPlayer.set(0.0f, 0.0f, -3000.0f);
                        const bool wentTo = rRule.mGoesHome(cFarOff, place);
                        stayed += !isOn && !wentTo;
                        popped += isOn && wentTo;
                    }
                }
            }
            if (stayed != 0 || popped != 0) {
                printf("%s, %s: %d places off the screen it never went home from, %d on the screen it went home at\n", rShape.mName, rRule.mName, stayed,
                       popped);
                bad += stayed + popped;
            }
        }
    }
    if (on < 1000 || off < 1000) {
        printf("too few places: %d on the screen, %d off it\n", on, off);
        bad++;
    }
    printf("home rules: %s, %d places on the screen, %d off it\n", bad == 0 ? "passed" : "FAILED", on, off);
    return bad != 0;
}
