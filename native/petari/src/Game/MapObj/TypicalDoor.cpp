#include "Game/MapObj/TypicalDoor.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/MapObj/MapObjActorInitInfo.hpp"
#include "Game/MapObj/StageEffectDataTable.hpp"
#include "Game/Util/ActorSensorUtil.hpp"
#include "Game/Util/ActorSwitchUtil.hpp"
#include "Game/Util/DemoUtil.hpp"
#include "Game/Util/PlacementUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/ModelUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/System/LumaCore.hpp"

namespace {
    static const s32 sCollisionChangeTimeOpen = NebulaFrameClock::stepsOfMilliseconds(500);
};  // namespace

namespace NrvTypicalDoor {
    NEW_NERVE(HostTypeClose, TypicalDoor, Close);
    NEW_NERVE(HostTypeCloseForDemo, TypicalDoor, Close);
    NEW_NERVE(HostTypeOpen, TypicalDoor, Open);
};  // namespace NrvTypicalDoor

TypicalDoor::TypicalDoor(const char* pName) : MapObjActor(pName), mCloseCollision(), mOpenCollision() {
    lumacore::setClass(this, lumacore::kClassId< TypicalDoor >);
}

void TypicalDoor::init(const TableIter& rIter) {
    MapObjActor::init(rIter);
    MapObjActorInitInfo info;
    info.setupDefaultPos();
    info.setupConnectToScene();
    info.setupSound(4);
    info.setupEffect(nullptr);
    info.setupNerve(GET_NERVE(TypicalDoor, HostTypeClose));
    MapObjActor::initialize(rIter, info);

    if (!info.mHasSensors) {
        initHitSensor(1);
        MR::addBodyMessageSensorMapObj(this);
    }

    if (MR::isExistCollisionResource(this, "Close")) {
        mCloseCollision = MR::createCollisionPartsFromLiveActor(this, "Close", getSensor("body"), MR::CollisionScaleType_Default);
        MR::invalidateCollisionParts(mCloseCollision);
    }

    if (MR::isExistCollisionResource(this, "Open")) {
        mOpenCollision = MR::createCollisionPartsFromLiveActor(this, "Open", getSensor("body"), MR::CollisionScaleType_Default);
        MR::invalidateCollisionParts(mOpenCollision);
    }

    if (MR::isDemoPartExist(this, "扉開く")) {
        MR::registerDemoActionNerve(this, GET_NERVE(TypicalDoor, HostTypeOpen), "扉開く");
        setNerve(GET_NERVE(TypicalDoor, HostTypeCloseForDemo));
    }

    makeActorAppeared();
}

void TypicalDoor::initCaseUseSwitchB(const MapObjActorInitInfo& /*rInfo*/) {
    MR::listenStageSwitchOnB(this, MR::Functor(this, &TypicalDoor::open));
}

void TypicalDoor::open() {
    setNerve(GET_NERVE(TypicalDoor, HostTypeOpen));
}

void TypicalDoor::close() {
    setNerve(GET_NERVE(TypicalDoor, HostTypeClose));
}

void TypicalDoor::exeClose() {
    if (MR::isFirstStep(this)) {
        MR::tryStartAllAnim(this, "Close");

        if (MR::StageEffect::isExistStageEffectSeData(stageEffect())) {
            const char* stopSe = MR::StageEffect::getStopSe(stageEffect());

            if (stopSe != nullptr) {
                MR::startSound(this, stopSe);
            }
        }
    }

    if (MR::isStep(this, 0)) {
        if (mOpenCollision != nullptr) {
            MR::invalidateCollisionParts(mOpenCollision);
        }

        if (mCloseCollision != nullptr) {
            MR::validateCollisionParts(mCloseCollision);
        }
    }
}

void TypicalDoor::exeOpen() {
    if (MR::isFirstStep(this)) {
        MR::tryStartAllAnim(this, "Open");

        if (MR::StageEffect::isExistStageEffectSeData(stageEffect())) {
            const char* startSe = MR::StageEffect::getStartSe(stageEffect());

            if (startSe != nullptr) {
                MR::startSound(this, startSe);
            }
        }
    }

    if (MR::isStep(this, ::sCollisionChangeTimeOpen)) {
        if (mCloseCollision != nullptr) {
            MR::invalidateCollisionParts(mCloseCollision);
        }

        if (mOpenCollision != nullptr) {
            MR::validateCollisionParts(mOpenCollision);
        }
    }
}

void TypicalDoorOpen::init(const TableIter& rIter) {
    TypicalDoor::init(rIter);
    open();
}

void TypicalDoorOpen::initCaseUseSwitchB(const MapObjActorInitInfo& /*rInfo*/) {
    MR::listenStageSwitchOnB(this, MR::Functor< TypicalDoor >(this, &TypicalDoor::close));
}

DarknessRoomDoor::DarknessRoomDoor(const char* pName) : TypicalDoor(pName), mIsNormalDraw() {
    lumacore::setClass(this, lumacore::kClassId< DarknessRoomDoor >);
}

void DarknessRoomDoor::init(const TableIter& rIter) {
    s32 normalDraw = -1;
    MR::getPlacementArg0NoInit(rIter, &normalDraw);
    mIsNormalDraw = normalDraw != -1;
    TypicalDoor::init(rIter);
    MR::useStageSwitchReadA(this, rIter);
}

void DarknessRoomDoor::control() {
    MapObjActor::control();
    if (!mIsNormalDraw && MR::isValidSwitchA(this)) {
        if (MR::isOnSwitchA(this)) {
            validateCollision();
        } else {
            invalidateCollision();
        }
    }
}

void DarknessRoomDoor::connectToScene(const MapObjActorInitInfo& rIter) {
    if (mIsNormalDraw) {
        MapObjActor::connectToScene(rIter);
    } else {
        MR::connectToClippedMapParts(this);
    }
}

void DarknessRoomDoor::validateCollision() {
    if (!MR::isValidCollisionParts(this)) {
        MR::validateCollisionParts(this);
    }

    if (isNerve(GET_NERVE(TypicalDoor, HostTypeClose))) {
        if (mCloseCollision != nullptr) {
            MR::validateCollisionParts(mCloseCollision);
        }
    }

    if (isNerve(GET_NERVE(TypicalDoor, HostTypeOpen))) {
        if (mOpenCollision != nullptr) {
            MR::validateCollisionParts(mOpenCollision);
        }
    }
}

void DarknessRoomDoor::invalidateCollision() {
    if (MR::isValidCollisionParts(this)) {
        MR::invalidateCollisionParts(this);
    }

    if (isNerve(GET_NERVE(TypicalDoor, HostTypeClose))) {
        if (mCloseCollision != nullptr) {
            MR::invalidateCollisionParts(mCloseCollision);
        }
    }

    if (isNerve(GET_NERVE(TypicalDoor, HostTypeOpen))) {
        if (mOpenCollision != nullptr) {
            MR::invalidateCollisionParts(mOpenCollision);
        }
    }
}
