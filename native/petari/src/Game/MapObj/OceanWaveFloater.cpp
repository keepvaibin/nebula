#include "Game/MapObj/OceanWaveFloater.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/LiveActor/MaterialCtrl.hpp"
#include "Game/MapObj/FloaterFloatingForceTypeSpring.hpp"
#include "Game/MapObj/MapObjActor.hpp"
#include "Game/MapObj/MapObjActorInitInfo.hpp"
#include "Game/MapObj/WaveFloatingForce.hpp"
#include "Game/Util/ActorSwitchUtil.hpp"
#include "Game/Util/EffectUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/MapUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "math_types.hpp"
#include "Game/System/LumaCore.hpp"

namespace {
    struct Param {
        const char* const mObjectName;
        f32 mAmplitude;
        u32 mStepCount;
        f32 mSinkDepth;
        f32 mRippleHeight;
        bool mIsUseProjmap;
    };

    static const Param sDataTable[] = {
        {"OceanPierFloaterA", 30.0f, 300, 140.0f, 120.0f, false},
        {"OceanHexagonFloater", 50.0f, 330, 150.0f, 100.0f, false},
    };

    static const s32 sWaveSeStepsMin = NebulaFrameClock::stepsOfSeconds(1);
    static const s32 sWaveSeStepsMax = NebulaFrameClock::stepsOfSeconds(2);

    const Param* getParam(const char* pChar) {
        for (u32 i = 0; i < ARRAY_SIZE(::sDataTable); i++) {
            if (MR::isEqualString(pChar, ::sDataTable[i].mObjectName)) {
                return &::sDataTable[i];
            }
        }

        return nullptr;
    }
};  // namespace

OceanWaveFloater::OceanWaveFloater(const char* pName) : MapObjActor(pName), mSpring(), mForce(), mRipplePos(gZeroVec), mSoundDelay(), mCanRipple() {
    lumacore::setClass(this, lumacore::kClassId< OceanWaveFloater >);
}

void OceanWaveFloater::init(const TableIter& rIter) {
    MapObjActor::init(rIter);

    // The floater's motion is set by its object name (P-246: a name not in the table read through null).
    const Param* pParam = ::getParam(mObjectName);
    if (pParam == nullptr) {
        NEBULA_PANIC("OceanWaveFloater %s: an object of this class is named OceanRingFloater or OceanHexagonFloater", mObjectName);
    }
    mForce = new WaveFloatingForce(this, pParam->mStepCount, pParam->mAmplitude);

    MapObjActorInitInfo info = MapObjActorInitInfo();
    info.setupDefaultPos();
    info.setupConnectToScene();
    info.setupEffect(nullptr);
    info.setupSound(4);
    info.setupNoAppearRiddleSE();

    if (::getParam(mObjectName)->mIsUseProjmap) {
        info.setupProjmapMtx(false);
    }

    initialize(rIter, info);

    mRipplePos.set(mPosition);

    MR::setEffectHostSRT(this, "Ripple", &mRipplePos, nullptr, nullptr);

    mSoundDelay = MR::getRandom(::sWaveSeStepsMin, ::sWaveSeStepsMax);

    mSpring = new FloaterFloatingForceTypeSpring(this, mObjectName);
    mSpring->init(rIter);
    mSpring->start();

    MR::onCalcGravity(this);

    if (MR::useStageSwitchReadAppear(this, rIter)) {
        MR::syncStageSwitchAppear(this);
        makeActorAppeared();
    } else {
        appear();
    }
}

void OceanWaveFloater::appear() {
    MapObjActor::appear();
    MR::emitEffect(this, "Ripple");
}

void OceanWaveFloater::initAfterPlacement() {
    MR::calcMapGroundUpper(&mMapGroundUpper, this);
    mOffset = mPosition.distance(mMapGroundUpper);

    if ((mPosition - mMapGroundUpper).dot(mGravity) < 0.0f) {
        mOffset *= -1.0f;
    }

    if (mMatrixSetter != nullptr) {
        Vec3f offset(0.0f, mOffset, 0.0f);
        mMatrixSetter->updateMtxUseBaseMtxWithLocalOffset(Vec3f(0.0f, mOffset, 0.0f));
    }
}

void OceanWaveFloater::startClipped() {
    MR::deleteEffect(this, "Ripple");
    MapObjActor::startClipped();
}

void OceanWaveFloater::endClipped() {
    MapObjActor::endClipped();
    MR::emitEffect(this, "Ripple");
}

void OceanWaveFloater::control() {
    mSpring->movement();
    mSpring->updateHostVelocity(&mVelocity);

    mForce->update();

    controlEffect();
    mSoundDelay--;

    if (mSoundDelay <= 0) {
        MR::startSound(this, "SE_OJ_PIER_FLOATER_WAVE");
        mSoundDelay = MR::getRandom(::sWaveSeStepsMin, ::sWaveSeStepsMax);
    }
}

void OceanWaveFloater::calcAndSetBaseMtx() {
    Pos3f baseMtx;
    baseMtx.identity();
    baseMtx.setEuler(mRotation * (PI / 180.0f));
    baseMtx.setTrans(mPosition - mGravity * mForce->getCurrentValue());
    MR::setBaseTRMtx(this, baseMtx);
}

f32 OceanWaveFloater::getCurrentSinkDepth() const {
    Pos3f baseMtx = getBaseMtx();

    Vec3f trans;
    baseMtx.getTrans(trans);

    Vec3f yDir;
    baseMtx.getYDir(yDir);

    f32 sign = MR::sign(yDir.dot(mRipplePos - trans));
    return sign * mRipplePos.distance(trans);
}

void OceanWaveFloater::controlEffect() {
    f32 paramVal = ::getParam(mObjectName)->mSinkDepth;

    if (paramVal < getCurrentSinkDepth() && !mCanRipple) {
        MR::deleteEffect(this, "Ripple");
        mCanRipple = true;
    } else if (getCurrentSinkDepth() < ::getParam(mObjectName)->mRippleHeight && mCanRipple) {
        MR::emitEffect(this, "Ripple");
        mCanRipple = false;
    }
}
