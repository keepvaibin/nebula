#include "Game/Map/Sky.hpp"
#include "Game/LiveActor/MaterialCtrl.hpp"
#include "Game/LiveActor/MirrorReflectionModel.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Map/SpaceInner.hpp"
#include "Game/Render/Model.hpp"
#include "Game/Util/ModelUtil.hpp"
#include "Game/Util/ActorSwitchUtil.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/DemoUtil.hpp"
#include "Game/Util/PlacementUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/System/LumaCore.hpp"

namespace {
    const char* cChangeAnimName = "Change";
};  // namespace

namespace NrvSky {
    NEW_NERVE(HostTypeWait, Sky, Wait);
    NEW_NERVE(HostTypeChange, Sky, Change);
};  // namespace NrvSky

Sky::Sky(const char* pName) : LiveActor(pName), mSpaceInner(), mReflectionModel() {
    lumacore::setClass(this, lumacore::kClassId< Sky >);
}

void Sky::init(const TableIter& rIter) {
    MR::initDefaultPos(this, rIter);

    const char* objName = nullptr;
    MR::getObjectName(&objName, rIter);

    initModel(objName);
    MR::connectToSceneSky(this);
    MR::useStageSwitchReadA(this, rIter);
    MR::useStageSwitchReadB(this, rIter);
    MR::useStageSwitchReadAppear(this, rIter);

    if (MR::isEqualString(objName, "SummerSky")) {
        mSpaceInner = new SpaceInner("内側宇宙");
        mSpaceInner->initWithoutIter();

        if (MR::isValidSwitchB(this)) {
            MR::listenStageSwitchOnOffB(this, MR::Functor(this, &Sky::appearSpaceInner), MR::Functor(this, &Sky::disappearSpaceInner));
        }
    }

    // 0: also drawn in the mirror.
    s32 mirrorType = -1;
    MR::getPlacementArg0NoInit(rIter, &mirrorType);

    if (mirrorType == 0) {
        mReflectionModel = new MirrorReflectionModel(this, "鏡内モデル", objName, getBaseMtx());
        mReflectionModel->initWithoutIter();
        MR::getModel(mReflectionModel)->onFlag(ModelFlag_AtCamera);
    }

    MR::tryStartAllAnim(this, objName);

    if (mReflectionModel) {
        MR::tryStartAllAnim(mReflectionModel, objName);
    }

    MR::invalidateClipping(this);
    MR::registerDemoSimpleCastAll(this);
    initNerve(GET_NERVE(Sky, HostTypeWait));

    if (MR::isValidSwitchAppear(this)) {
        MR::syncStageSwitchAppear(this);
        makeActorDead();
    } else {
        makeActorAppeared();
    }
}

void Sky::calcAnim() {
    mPosition.set(MR::getCamPos());
    LiveActor::calcAnim();
}

void Sky::initModel(const char* pModelName) {
    initModelManagerWithAnm(pModelName, nullptr, false);
    MR::getModel(this)->onFlag(ModelFlag_AtCamera);
}

void Sky::control() {
    if (mSpaceInner != nullptr && MR::isValidSwitchB(this)) {
        if (MR::isDead(mSpaceInner)) {
            MR::showModelIfHidden(this);
        } else if (mSpaceInner->isAppeared()) {
            MR::hideModelIfShown(this);
        } else {
            MR::showModelIfHidden(this);
        }
    }
}

void Sky::appearSpaceInner() {
    if (mSpaceInner != nullptr && MR::isValidSwitchB(this)) {
        mSpaceInner->appear();
    }
}

void Sky::disappearSpaceInner() {
    if (mSpaceInner != nullptr && MR::isValidSwitchB(this)) {
        mSpaceInner->disappear();
    }
}

void Sky::exeWait() {
    if (MR::isValidSwitchA(this) && MR::isOnSwitchA(this)) {
        setNerve(GET_NERVE(Sky, HostTypeChange));
    }
}

void Sky::exeChange() {
    if (MR::isFirstStep(this)) {
        MR::startAllAnim(this, ::cChangeAnimName);
    }
}

ProjectionMapSky::ProjectionMapSky(const char* pSkyName) : Sky(pSkyName), mProjmapEffectMtxSetter() {
    lumacore::setClass(this, lumacore::kClassId< ProjectionMapSky >);
}

void ProjectionMapSky::calcAndSetBaseMtx() {
    LiveActor::calcAndSetBaseMtx();

    if (mProjmapEffectMtxSetter != nullptr) {
        mProjmapEffectMtxSetter->updateMtxUseBaseMtx();
    }
}

void ProjectionMapSky::initModel(const char* pName) {
    initModelManagerWithAnm(pName, 0, true);

    mProjmapEffectMtxSetter = MR::initMaterialProjmapEffectMtxSetter(this);
    MR::prepareMaterials(this);
    mProjmapEffectMtxSetter->updateMtxUseBaseMtx();
}
