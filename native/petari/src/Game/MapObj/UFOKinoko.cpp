#include "Game/MapObj/UFOKinoko.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/MapObj/MapObjActorInitInfo.hpp"
#include "Game/MapObj/StageEffectDataTable.hpp"
#include "Game/Util.hpp"
#include "Game/System/LumaCore.hpp"

namespace NrvUFOKinoko {
    NEW_NERVE(HostTypeWait, UFOKinoko, Wait)
    NEW_NERVE(HostTypeMove, UFOKinoko, Move)
    NEW_NERVE(HostTypeStop, UFOKinoko, Stop)
};  // namespace NrvUFOKinoko

UFOKinoko::UFOKinoko(const char* pName) : MapObjActor(pName) {
    lumacore::setClass(this, lumacore::kClassId< UFOKinoko >);
}

void UFOKinoko::init(const TableIter& rIter) {
    MapObjActor::init(rIter);
    s32 argShadowType = -1;
    MR::getMapPartsArgShadowType(&argShadowType, rIter);
    bool hasShadow = !MR::isMapPartsShadowTypeNone(argShadowType);
    MapObjActorInitInfo info;
    info.setupDefaultPos();
    info.setupConnectToScene();
    info.setupEffect(nullptr);
    info.setupSound(4);
    info.setupGroupClipping(64);
    info.setupSeAppear();
    info.setupRailMover();
    info.setupRotator();
    info.setupBaseMtxFollowTarget();
    info.setupNerve(GET_NERVE(UFOKinoko, HostTypeWait));

    if (hasShadow) {
        info.setupShadow(nullptr);
    }

    MapObjActorUtil::setupInitInfoColorChangeArg0(&info, rIter);

    bool noUseLod = true;
    MR::getPlacementArg7NoInit(rIter, &noUseLod);

    if (noUseLod) {
        info.setupNoUseLodCtrl();
    }

    initialize(rIter, info);
    MapObjActorUtil::startRotator(this);

    if (MR::isDemoCast(this, nullptr)) {
        MR::tryRegisterDemoActionFunctor(this, MR::Functor(this, &UFOKinoko::startMove), "ＵＦＯキノコ登場");
    }
}

void UFOKinoko::control() {
    MapObjActor::control();
    MR::StageEffect::tryStageEffectMoving(this, stageEffect());
}

void UFOKinoko::initCaseUseSwitchB(const MapObjActorInitInfo&) {
    MR::listenStageSwitchOnB(this, MR::Functor(this, &UFOKinoko::startMove));
}

void UFOKinoko::initCaseNoUseSwitchB(const MapObjActorInitInfo&) {
}

void UFOKinoko::startMove() {
    if (mRailMover != nullptr) {
        MapObjActorUtil::startRailMover(this);
    }

    setNerve(GET_NERVE(UFOKinoko, HostTypeMove));
}

void UFOKinoko::exeWait() {
}

void UFOKinoko::exeMove() {
    if (MR::isFirstStep(this)) {
        MR::StageEffect::tryStageEffectStart(this, stageEffect());
        MR::startSound(this, "SE_OJ_UFO_KINOKO_MOVE_ST");
    }

    MR::startLevelSound(this, "SE_OJ_LV_UFO_KINOKO_MOVE");

    if (mRailMover != nullptr && !MapObjActorUtil::isRailMoverWorking(this)) {
        setNerve(GET_NERVE(UFOKinoko, HostTypeStop));
    }
}

void UFOKinoko::exeStop() {
    if (MR::isFirstStep(this)) {
        MR::startSound(this, "SE_OJ_UFO_KINOKO_MOVE_ED");
        MR::StageEffect::tryStageEffectStop(this, stageEffect());
    }
}
