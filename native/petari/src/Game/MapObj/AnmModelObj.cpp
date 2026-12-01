#include "Game/MapObj/AnmModelObj.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/MapObj/MapObjActorInitInfo.hpp"
#include "Game/MapObj/StageEffectDataTable.hpp"
#include "Game/Util/ActorCameraUtil.hpp"
#include "Game/Util/ActorSensorUtil.hpp"
#include "Game/Util/ActorSwitchUtil.hpp"
#include "Game/Util/DemoUtil.hpp"
#include "Game/Util/EffectUtil.hpp"
#include "Game/Util/JointUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/ModelUtil.hpp"
#include "Game/Util/PlayerUtil.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/System/LumaCore.hpp"

namespace {
    const char* const cFollowJointName = "Move";
    const char* const cAnimFileName = "Move";
    const char* const cEndLoopEffectName = "EndLoop";
};  // namespace

namespace NrvAnmModelObj {
    NEW_NERVE(HostTypeWait, AnmModelObj, Wait);
    NEW_NERVE(HostTypeMove, AnmModelObj, Move);
    NEW_NERVE(HostTypeDone, AnmModelObj, Done);
};  // namespace NrvAnmModelObj

AnmModelObj::AnmModelObj(const char* pName) : MapObjActor(pName), mJointPos(0.0f, 0.0f, 0.0f), mDoneLevelSe(nullptr) {
    lumacore::setClass(this, lumacore::kClassId< AnmModelObj >);
}

void AnmModelObj::init(const TableIter& rIter) {
    MapObjActor::init(rIter);
    MapObjActorInitInfo info;
    MapObjActorUtil::setupInitInfoSimpleMapObj(&info);
    info.setupNerve(GET_NERVE(AnmModelObj, HostTypeWait));
    MapObjActorUtil::setupInitInfoTypical(&info, mObjectName);
    initialize(rIter, info);

    if (MR::isExistJoint(this, ::cFollowJointName)) {
        MR::copyJointPos(this, ::cFollowJointName, &mJointPos);
    } else {
        mJointPos.set(mPosition);
    }

    f32 boundRadius;
    MR::calcModelBoundingRadius(&boundRadius, this);
    MR::setClippingTypeSphere(this, boundRadius, &mJointPos);

    if (MR::isEqualString(mObjectName, "HeavenlyBeachUnderRock")) {
        mDoneLevelSe = MR::StageEffect::getMovingSe(stageEffect());
    }
}

bool AnmModelObj::isDone() const {
    return MR::isBckOneTimeAndStopped(this);
}

void AnmModelObj::exeWait() {
    if (isOnStartAnmTrigger()) {
        setNerve(GET_NERVE(AnmModelObj, HostTypeMove));
    }
}

void AnmModelObj::exeMove() {
    if (MR::isFirstStep(this)) {
        MR::tryStartAllAnim(this, ::cAnimFileName);
        MR::StageEffect::tryStageEffectStart(this, stageEffect());
        MR::StageEffect::shakeCameraMoving(this, stageEffect());
        startInner();
    }

    s32 steps = MR::StageEffect::getStopSeSteps(stageEffect());
    const char* movingSE = MR::StageEffect::getMovingSe(stageEffect());

    if (movingSE != nullptr) {
        if (steps > 0) {
            if (MR::isLessStep(this, steps)) {
                MR::startLevelSound(this, movingSE);
            }
        } else {
            MR::startLevelSound(this, movingSE);
        }
    }

    const char* stopSE = MR::StageEffect::getStopSe(stageEffect());

    if (stopSE != nullptr) {
        if (steps >= 0) {
            if (MR::isStep(this, steps)) {
                MR::startSound(this, stopSE);

                if (MR::StageEffect::isRiddleSeTypeStop(stageEffect())) {
                    MR::startSystemSE("SE_SY_READ_RIDDLE_S");
                }
            }
        }
    }

    MR::StageEffect::rumblePadMoving(this, stageEffect());
    moveInner();

    if (MR::isExistJoint(this, ::cFollowJointName)) {
        MR::copyJointPos(this, ::cFollowJointName, &mJointPos);
    } else {
        mJointPos.set(mPosition);
    }

    if (isDone()) {
        MR::StageEffect::rumblePadStop(this, stageEffect());
        MR::StageEffect::shakeStopCamera(this, stageEffect());
        MR::StageEffect::stopShakingCameraMoving(this, stageEffect());
        stopInner();

        if (isKilledAtMoveDone()) {
            kill();
        } else if (isRepeat()) {
            setNerve(GET_NERVE(AnmModelObj, HostTypeWait));
        } else {
            setNerve(GET_NERVE(AnmModelObj, HostTypeDone));
        }
    }
}

void AnmModelObj::exeDone() {
    if (MR::isFirstStep(this) && MR::isRegisteredEffect(this, ::cEndLoopEffectName)) {
        MR::emitEffect(this, ::cEndLoopEffectName);
    }

    if (mDoneLevelSe != nullptr) {
        MR::startLevelSound(this, mDoneLevelSe);
    }
}

AnmModelSwitchMove::AnmModelSwitchMove(const char* pName) : AnmModelObj(pName) {
    lumacore::setClass(this, lumacore::kClassId< AnmModelSwitchMove >);
}

void AnmModelSwitchMove::init(const TableIter& rIter) {
    AnmModelObj::init(rIter);

    if (MR::isDemoCast(this, nullptr)) {
        if (MR::tryRegisterDemoActionNerve(this, GET_NERVE(AnmModelObj, HostTypeMove), nullptr)) {
            setNerve(GET_NERVE(AnmModelObj, HostTypeWait));
        }
    }
}

bool AnmModelSwitchMove::isOnStartAnmTrigger() const {
    if (MR::isDemoCast(this, nullptr) && MR::isRegisteredDemoActionNerve(this)) {
        return false;
    }

    if (!MR::isValidSwitchA(this)) {
        return true;
    }

    return MR::isOnSwitchA(this);
}

AnmModelGroundOnMove::AnmModelGroundOnMove(const char* pName) : AnmModelObj(pName) {
    lumacore::setClass(this, lumacore::kClassId< AnmModelGroundOnMove >);
}

void AnmModelGroundOnMove::init(const TableIter& rIter) {
    AnmModelObj::init(rIter);
    MR::useStageSwitchWriteB(this, rIter);
}

void AnmModelGroundOnMove::control() {
    if (MR::isValidSwitchB(this) && isNerve(GET_NERVE(AnmModelObj, HostTypeMove)) && MR::isFirstStep(this) && !MR::isOnSwitchB(this)) {
        MR::onSwitchB(this);
    }
}

bool AnmModelGroundOnMove::isOnStartAnmTrigger() const {
    return MR::isOnPlayer(getSensor("body"));
}

AnmModelBindMove::AnmModelBindMove(const char* pName) : AnmModelObj(pName) {
    lumacore::setClass(this, lumacore::kClassId< AnmModelBindMove >);
}

void AnmModelBindMove::init(const TableIter& rIter) {
    AnmModelObj::init(rIter);
    MR::useStageSwitchWriteB(this, rIter);
}

void AnmModelBindMove::control() {
    if (MR::isValidSwitchB(this) && isNerve(GET_NERVE(AnmModelObj, HostTypeMove)) && MR::isFirstStep(this) && !MR::isOnSwitchB(this)) {
        MR::onSwitchB(this);
    }
}

bool AnmModelBindMove::receiveOtherMsg(u32 msg, HitSensor* /*pSender*/, HitSensor* /*pReceiver*/) {
    return msg == ACTMES_IS_REFLECTION_G_CAPTURE;
}

bool AnmModelBindMove::isOnStartAnmTrigger() const {
    LiveActor* rushActor = MR::getCurrentRushActor();

    if (rushActor != nullptr) {
        return MR::isBinded(rushActor, getSensor("body"));
    }

    return false;
}

AnmModelSwitchMoveEventCamera::AnmModelSwitchMoveEventCamera(const char* pName) : AnmModelSwitchMove(pName), mCameraInfo() {
    lumacore::setClass(this, lumacore::kClassId< AnmModelSwitchMoveEventCamera >);
}

void AnmModelSwitchMoveEventCamera::init(const TableIter& rIter) {
    AnmModelObj::init(rIter);

    if (MR::isDemoCast(this, nullptr) && MR::tryRegisterDemoActionNerve(this, GET_NERVE(AnmModelObj, HostTypeMove), nullptr)) {
        setNerve(GET_NERVE(AnmModelObj, HostTypeWait));
    }

    MR::initActorCamera(this, rIter, &mCameraInfo);
}

bool AnmModelSwitchMoveEventCamera::isDone() const {
    ActorCameraInfo* info = mCameraInfo;

    if (info == nullptr) {
        return AnmModelObj::isDone();
    }

    s32 frames = MR::getActorCameraFrames(this, info);

    if (frames <= 0) {
        return AnmModelObj::isDone();
    } else {
        return MR::isGreaterEqualStep(this, frames);
    }
}

void AnmModelSwitchMoveEventCamera::startInner() {
    if (mCameraInfo != nullptr) {
        MR::startActorCameraNoTarget(this, mCameraInfo);
    }
}

void AnmModelSwitchMoveEventCamera::stopInner() {
    MR::endActorCamera(this, mCameraInfo, false);
}
