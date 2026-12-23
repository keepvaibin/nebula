#include "Game/MapObj/AstroCountDownPlate.hpp"
#include "Game/LiveActor/MaterialCtrl.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/MapObj/AstroMapObjFunction.hpp"
#include "Game/Util/DemoUtil.hpp"
#include "Game/Util/EffectUtil.hpp"
#include "Game/Util/EventUtil.hpp"
#include "Game/Util/GameLightSignal.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/ModelUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/System/LumaCore.hpp"

namespace NrvAstroCountDownPlate {
    NEW_NERVE(AstroCountDownPlateNrvDead, AstroCountDownPlate, Wait);
    NEW_NERVE(AstroCountDownPlateNrvAlive, AstroCountDownPlate, Wait);
    NEW_NERVE(AstroCountDownPlateNrvRevival, AstroCountDownPlate, Revival);
    NEW_NERVE(AstroCountDownPlateNrvCountToZero, AstroCountDownPlate, CountToZero);
};  // namespace NrvAstroCountDownPlate

namespace {
    const char* cMaterialName01 = "StarNumber01_v_x";
    const char* cMaterialName10 = "StarNumber01_v_x(2)";
    const char* cLastBattleDemoName = "ロゼッタ最終決戦デモ";
    const char* cStartCountDownDemoName = "ロゼッタカウントダウン開始デモ";
    const s32 sStepForCountToZero = 50;
};  // namespace

AstroCountDownPlate::AstroCountDownPlate(const char* pName) : LiveActor(pName), mIsLightOn() {
    lumacore::setClass(this, lumacore::kClassId< AstroCountDownPlate >);
}

void AstroCountDownPlate::init(const TableIter& rIter) {
    MR::initDefaultPos(this, rIter);
    initModelManagerWithAnm("AstroCountDownPlate", nullptr, true);
    initTextureAtNumLeftStar();
    MR::prepareMaterials(this);
    MR::connectToSceneMapObj(this);
    initEffectKeeper(0, nullptr);
    initSound(2, false);
    MR::invalidateClipping(this);

    if (MR::tryRegisterDemoCast(this, ::cStartCountDownDemoName, rIter)) {
        MR::tryRegisterDemoActionFunctorDirect(this, MR::Functor(this, &AstroCountDownPlate::startDemoStartCountDown), ::cStartCountDownDemoName,
                                               nullptr);
    }

    if (MR::tryRegisterDemoCast(this, ::cLastBattleDemoName, rIter)) {
        MR::tryRegisterDemoActionFunctorDirect(this, MR::Functor(this, &AstroCountDownPlate::startDemoLastBattle), ::cLastBattleDemoName, nullptr);
    }

    MR::registerDemoSimpleCastAll(this);
    initNerve(GET_NERVE(AstroCountDownPlate, AstroCountDownPlateNrvDead));
    selectNrvWait();
    makeActorAppeared();
    GameLightSignal::registerPart(this, &AstroCountDownPlate::calcDark);
}

// How much of the plate is off: all of it while dead, then what is left of its revival clip.
f32 AstroCountDownPlate::calcDark(const LiveActor* pActor) {
    const AstroCountDownPlate* pPlate = static_cast< const AstroCountDownPlate* >(pActor);

    if (pPlate->isNerve(GET_NERVE(AstroCountDownPlate, AstroCountDownPlateNrvDead))) {
        return 1.0f;
    }

    if (pPlate->isNerve(GET_NERVE(AstroCountDownPlate, AstroCountDownPlateNrvRevival))) {
        const f32 done = MR::getBrkFrame(pPlate) / MR::getBrkFrameMax(pPlate);
        return done < 1.0f ? 1.0f - done : 0.0f;
    }

    return 0.0f;
}

void AstroCountDownPlate::exeWait() {
    if (MR::isFirstStep(this) && isNerve(GET_NERVE(AstroCountDownPlate, AstroCountDownPlateNrvAlive)) && !MR::isEffectValid(this, "Light")) {
        MR::emitEffect(this, "Light");

        mIsLightOn = true;
    }

    if (mIsLightOn) {
        MR::startLevelSound(this, "SE_OJ_LV_CDN_PLATE_LIGHT");
    }
}

void AstroCountDownPlate::exeRevival() {
    if (MR::isFirstStep(this)) {
        MR::showMaterial(this, ::cMaterialName01);
        MR::showMaterial(this, ::cMaterialName10);
        MR::tryStartAllAnim(this, "Revival");
        MR::emitEffect(this, "Light");

        mIsLightOn = true;
    }

    if (mIsLightOn) {
        MR::startLevelSound(this, "SE_OJ_LV_CDN_PLATE_LIGHT");
    }

    if (MR::isBrkStopped(this)) {
        setNerve(GET_NERVE(AstroCountDownPlate, AstroCountDownPlateNrvAlive));
    }
}

void AstroCountDownPlate::exeCountToZero() {
    if (MR::isFirstStep(this)) {
        MR::showMaterial(this, ::cMaterialName01);
        MR::showMaterial(this, ::cMaterialName10);
        MR::startSound(this, "SE_OJ_CDN_PLATE_ONE_TO_ZERO");
    }

    f32 rate = MR::calcNerveRate(this, ::sStepForCountToZero);
    TextureTransform srt = mOnesTexMtx.getInfo().mSRT;
    srt.mTranslationY = MR::getConvergeVibrationValue(rate, 0.1f, 0.0f, 0.3f, 4.0f);
    mOnesTexMtx.setSRT(srt);

    if (mIsLightOn) {
        MR::startLevelSound(this, "SE_OJ_LV_CDN_PLATE_LIGHT");
    }

    if (MR::isStep(this, ::sStepForCountToZero)) {
        setNerve(GET_NERVE(AstroCountDownPlate, AstroCountDownPlateNrvAlive));
    }
}

void AstroCountDownPlate::initTextureAtNumLeftStar() {
    MR::initMaterialTexMtx(this, ::cMaterialName01)->setTexMtx(0, &mOnesTexMtx);
    MR::initMaterialTexMtx(this, ::cMaterialName10)->setTexMtx(0, &mTensTexMtx);
    setNumLeftStar();
}

void AstroCountDownPlate::setNumLeftStar() {
    s32 starLeft = MR::getPowerStarLeftToDisplayCountDownPlate();
    f32 mod = starLeft % 10;
    TextureTransform tens = mTensTexMtx.getInfo().mSRT;
    tens.mTranslationY = 0.1f * (starLeft / 10);
    mTensTexMtx.setSRT(tens);
    TextureTransform ones = mOnesTexMtx.getInfo().mSRT;
    ones.mTranslationY = 0.1f * mod;
    mOnesTexMtx.setSRT(ones);
}

void AstroCountDownPlate::selectNrvWait() {
    if (AstroMapObjFunction::isAlreadyRevival("AstroCountDownPlate", -1)) {
        setNerve(GET_NERVE(AstroCountDownPlate, AstroCountDownPlateNrvAlive));
    } else {
        setNerve(GET_NERVE(AstroCountDownPlate, AstroCountDownPlateNrvDead));
    }

    setupStateWait();
}

void AstroCountDownPlate::setupStateWait() {
    if (isNerve(GET_NERVE(AstroCountDownPlate, AstroCountDownPlateNrvDead))) {
        MR::hideMaterial(this, ::cMaterialName01);
        MR::hideMaterial(this, ::cMaterialName10);
    } else {
        MR::showMaterial(this, ::cMaterialName01);
        MR::showMaterial(this, ::cMaterialName10);

        if (!MR::isOnGameEventFlagViewNormalEnding()) {
            MR::startBrk(this, "Red");
        } else {
            MR::startBrk(this, "Green");
        }
    }
}

void AstroCountDownPlate::startDemoStartCountDown() {
    setNerve(GET_NERVE(AstroCountDownPlate, AstroCountDownPlateNrvRevival));
}

void AstroCountDownPlate::startDemoLastBattle() {
    setNerve(GET_NERVE(AstroCountDownPlate, AstroCountDownPlateNrvCountToZero));
}
