#include "Game/MapObj/HeavensDoorDemoObj.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/MapObj/MapObjActorInitInfo.hpp"
#include "Game/MapObj/StageEffectDataTable.hpp"
#include "Game/Util.hpp"
#include "Game/Util/DemoUtil.hpp"
#include "Game/Util/EffectUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/System/LumaCore.hpp"

namespace NrvHeavensDoorDemoObj {
    NEW_NERVE(HeavensDoorDemoObjNrvAppear, HeavensDoorDemoObj, Appear);
    NEW_NERVE(HeavensDoorDemoObjNrvWait, HeavensDoorDemoObj, Wait);
    NEW_NERVE(HeavensDoorDemoObjNrvVanish, HeavensDoorDemoObj, Vanish);
};  // namespace NrvHeavensDoorDemoObj

HeavensDoorDemoObj::HeavensDoorDemoObj(const char* pName) : MapObjActor(pName) {
    lumacore::setClass(this, lumacore::kClassId< HeavensDoorDemoObj >);
    mIsInsideCageDemo = false;
}

void HeavensDoorDemoObj::init(const TableIter& rIter) {
    MapObjActor::init(rIter);
    MapObjActorInitInfo info;
    MapObjActorUtil::setupInitInfoSimpleMapObj(&info);
    if (MapObjActor::isObjectName("HeavensDoorInsideCage") || MapObjActor::isObjectName("HeavensDoorAppearStepA")) {
        info.setupProjmapMtx(false);
    }
    if (MapObjActor::isObjectName("HeavensDoorAppearStepA")) {
        info.setupNerve(GET_NERVE(HeavensDoorDemoObj, HeavensDoorDemoObjNrvAppear));
    } else {
        info.setupNerve(GET_NERVE(HeavensDoorDemoObj, HeavensDoorDemoObjNrvWait));
    }
    MapObjActorUtil::setupInitInfoTypical(&info, mObjectName);
    MapObjActor::initialize(rIter, info);
    if (MapObjActor::isObjectName("HeavensDoorInsidePlanetPartsA")) {
        MR::registerDemoSimpleCastAll(this);
    }
    if (MR::isDemoCast(this, nullptr)) {
        MR::tryRegisterDemoActionNerve(this, GET_NERVE(HeavensDoorDemoObj, HeavensDoorDemoObjNrvVanish), nullptr);
        if (MapObjActor::isObjectName("HeavensDoorInsideCage")) {
            MR::tryRegisterDemoActionFunctor(this, MR::Functor(this, &HeavensDoorDemoObj::startInsideCageDemo), "ミニ太陽消失");
        }
    }
}

void HeavensDoorDemoObj::exeAppear() {
    if (MR::isFirstStep(this)) {
        MR::startAllAnim(this, "Appear");
        MR::StageEffect::tryStageEffectStart(this, stageEffect());
        MR::StageEffect::shakeCameraMoving(this, stageEffect());
        if (MapObjActor::isObjectName("HeavensDoorAppearStepA")) {
            MR::startStageBGM("MBGM_GALAXY_24", false);
            MR::startSubBGM("BGM_APPEAR_HD_TOWER", false);
        }
    }
    MR::StageEffect::tryStageEffectMoving(this, stageEffect());
    if (MR::isBtkStopped(this)) {
        MR::StageEffect::tryStageEffectStop(this, stageEffect());
        MR::StageEffect::stopShakingCameraMoving(this, stageEffect());
        setNerve(GET_NERVE(HeavensDoorDemoObj, HeavensDoorDemoObjNrvWait));
    }
}

void HeavensDoorDemoObj::exeWait() {
    if (MapObjActor::isObjectName("HeavensDoorInsidePlanetPartsA")) {
        MR::startLevelSound(this, "SE_OJ_LV_HD_INSIDE_SUN_WORK");
    }
}

void HeavensDoorDemoObj::exeVanish() {
    if (MR::isFirstStep(this)) {
        MR::startAllAnim(this, "Move");
        if (MapObjActor::isObjectName("HeavensDoorInsideCage")) {
            MR::emitEffect(this, "Break");
        }
        MR::StageEffect::tryStageEffectStart(this, stageEffect());
        if (MapObjActor::isObjectName("HeavensDoorInsidePlanetPartsA")) {
            MR::stopStageBGM(75);
        }
    }
    MR::StageEffect::tryStageEffectMoving(this, stageEffect());
    if (MR::isBtkStopped(this)) {
        if (MapObjActor::isObjectName("HeavensDoorInsidePlanetPartsA")) {
            MR::startStageBGM("STM_STAR_EXIST_2", false);
        }
        MR::StageEffect::tryStageEffectStop(this, stageEffect());
        MR::StageEffect::stopShakingCameraMoving(this, stageEffect());
        kill();
    }
}

void HeavensDoorDemoObj::kill() {
    mIsInsideCageDemo = false;
    MapObjActor::kill();
}

void HeavensDoorDemoObj::control() {
    if (mIsInsideCageDemo) {
        MR::tryRumblePadWeak(this, PLAYER_1);
    }
}

void HeavensDoorDemoObj::connectToScene(const MapObjActorInitInfo& info) {
    if (MapObjActor::isObjectName("HeavensDoorInsideCage")) {
        MR::connectToSceneIndirectMapObj(this);
    } else {
        MapObjActor::connectToScene(info);
    }
}

void HeavensDoorDemoObj::startInsideCageDemo() {
    MR::StageEffect::shakeCameraMoving(this, stageEffect());
    mIsInsideCageDemo = true;
}
