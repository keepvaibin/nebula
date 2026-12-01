#include "Game/MapObj/HipDropMoveObj.hpp"
#include "Game/LiveActor/HitSensor.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/MapObj/StageEffectDataTable.hpp"
#include "Game/Util.hpp"
#include "Game/System/LumaCore.hpp"

namespace {
    static const char* cMoveJointName = "Move";
    static const char* cSwitchJointName = "Switch";
    static const char* cMoveAnimName = "Move";
};  // namespace

namespace NrvHipDropMoveObj {
    NEW_NERVE(HostTypeWait, HipDropMoveObj, Wait);
    NEW_NERVE(HostTypeMove, HipDropMoveObj, Move);
    NEW_NERVE(HostTypeDone, HipDropMoveObj, Done);
};  // namespace NrvHipDropMoveObj

HipDropMoveObj::HipDropMoveObj(const char* pName) : LiveActor(pName), mModelName() {
    lumacore::setClass(this, lumacore::kClassId< HipDropMoveObj >);
}

void HipDropMoveObj::init(const TableIter& rIter) {
    MR::initDefaultPos(this, rIter);
    MR::getObjectName(&mModelName, rIter);
    mStageEffect = MR::StageEffect::find(mModelName);
    initModelManagerWithAnm(mModelName, nullptr, false);
    MR::connectToSceneMapObj(this);
    initEffectKeeper(0, nullptr);
    initSound(4, false);
    initHitSensor(1);
    HitSensor* pSensor = MR::addHitSensorAtJointMapObj(this, "body", ::cSwitchJointName, 0, 225.0f, Vec3f(0.0f, 0.0f, 0.0f));
    MR::initCollisionParts(this, mModelName, pSensor, MR::getJointMtx(this, ::cMoveJointName));
    MR::setClippingTypeSphereContainsModelBoundingBox(this, 100.0f);
    MR::setGroupClipping(this, rIter, 8);
    MR::useStageSwitchWriteA(this, rIter);
    initNerve(GET_NERVE(HipDropMoveObj, HostTypeWait));
    MR::tryRegisterDemoCast(this, rIter);
    makeActorAppeared();
}

bool HipDropMoveObj::receiveMsgPlayerAttack(u32 msg, HitSensor* /*pSender*/, HitSensor* pReceiver) {
    if (MR::isMsgPlayerHipDropFloor(msg)) {
        if (!isNerve(GET_NERVE(HipDropMoveObj, HostTypeWait))) {
            return false;
        }

        if (pReceiver->getRadius() < MR::calcDistanceToPlayer(pReceiver->mPosition)) {
            return false;
        }

        setNerve(GET_NERVE(HipDropMoveObj, HostTypeMove));

        return true;
    }

    return false;
}

bool HipDropMoveObj::isEndMove() const {
    return MR::isBckStopped(this);
}

void HipDropMoveObj::exeWait() {
}

void HipDropMoveObj::exeMove() {
    if (MR::isFirstStep(this)) {
        MR::startAllAnim(this, ::cMoveAnimName);
        const char* startSe = MR::StageEffect::getStartSe(mStageEffect);

        if (startSe != nullptr) {
            MR::startSound(this, startSe);
        }

        MR::StageEffect::rumblePadStart(this, mStageEffect);
        MR::StageEffect::shakeCameraMoving(this, mStageEffect);
        MR::tryStartDemoRegistered(this, nullptr);
        moveStart();
    }

    s32 stopSeSteps = MR::StageEffect::getStopSeSteps(mStageEffect);
    const char* movingSe = MR::StageEffect::getMovingSe(mStageEffect);

    if (movingSe) {
        if (stopSeSteps >= 0) {
            if (MR::isLessStep(this, stopSeSteps)) {
                MR::startLevelSound(this, movingSe);
            }
        } else {
            MR::startLevelSound(this, movingSe);
        }
    }

    if (stopSeSteps >= 0) {
        if (MR::isStep(this, stopSeSteps)) {
            const char* stopSe = MR::StageEffect::getStopSe(mStageEffect);

            if (stopSe != nullptr) {
                MR::startSound(this, stopSe);
            }

            if (MR::StageEffect::isRiddleSeTypeStop(mStageEffect)) {
                MR::startSystemSE("SE_SY_READ_RIDDLE_S");
            }
        }
    }

    moving();

    if (isEndMove()) {
        if (MR::isValidSwitchA(this)) {
            MR::onSwitchA(this);
        }

        MR::StageEffect::rumblePadStop(this, mStageEffect);
        MR::StageEffect::stopShakingCameraMoving(this, mStageEffect);

        if (stopSeSteps < 0) {
            const char* stopSe = MR::StageEffect::getStopSe(mStageEffect);

            if (stopSe != nullptr) {
                MR::startSound(this, stopSe);
            }
        }

        moveEnd();
        setNerve(GET_NERVE(HipDropMoveObj, HostTypeDone));
    }
}

void HipDropMoveObj::exeDone() {
}

HipDropDemoMoveObj::HipDropDemoMoveObj(const char* pName) : HipDropMoveObj(pName) {
    lumacore::setClass(this, lumacore::kClassId< HipDropDemoMoveObj >);
    mMtx.identity();
}

void HipDropDemoMoveObj::moveStart() {
    MR::startBckPlayer("Wait");
    Mtx34f playerBaseMtx;
    playerBaseMtx.set(MR::getPlayerDemoActor()->getBaseMtx());

    Mtx34f invJointMtx;
    invJointMtx.set(MR::getJointMtx(this, ::cMoveJointName));
    invJointMtx.invert(invJointMtx);
    mMtx.concat(invJointMtx, playerBaseMtx);
}

void HipDropDemoMoveObj::moving() {
    if (MR::isDemoActive()) {
        Pos3f playerMtx;
        playerMtx.set(MR::getJointMtx(this, ::cMoveJointName));
        playerMtx.concat(playerMtx, mMtx);
        playerMtx.getTrans(MR::getPlayerDemoActor()->mPosition);
        MR::setPlayerBaseMtx(playerMtx);
    }
}
