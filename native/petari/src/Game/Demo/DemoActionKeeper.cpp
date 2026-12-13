#include "Game/Demo/DemoActionKeeper.hpp"
#include "Game/Util/MotionSignal.hpp"
#include "Game/Demo/DemoExecutor.hpp"
#include "Game/Demo/DemoFunction.hpp"
#include "Game/Demo/DemoTalkAnimCtrl.hpp"
#include "Game/LiveActor/LiveActor.hpp"
#include "Game/NPC/TalkMessageCtrl.hpp"
#include "Game/Util/ActorSwitchUtil.hpp"
#include "Game/Util/DemoUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/Util/TalkUtil.hpp"

namespace {
    TalkMessageCtrl* findTalkMessageCtrl(LiveActor* pActor) {
        DemoExecutor* executor = DemoFunction::findDemoExecutorActive(pActor);
        if (executor != nullptr) {
            return executor->findTalkMessageCtrl(pActor);
        }

        return nullptr;
    }

    void setTalkAnimCtrlInterpole(LiveActor* pActor, s32 interpole) {
        DemoExecutor* executor = DemoFunction::findDemoExecutorActive(pActor);
        // No active demo for the actor: nothing to set.
        if (executor == nullptr) {
            return;
        }
        for (s32 i = 0; i < executor->mTalkAnimCtrl.size(); i++) {
            executor->mTalkAnimCtrl[i]->mInterpole = interpole;
        }
    }
};  // namespace

DemoActionInfo::DemoActionInfo() {
    mPartName = nullptr;
    mCastName = nullptr;
    mCastID = -1;
    mActionType = 0;
    mPosName = nullptr;
    mAnimName = nullptr;
    mCastCapacity = 128;
    mCastCount = 0;
    mCastList = new LiveActor*[mCastCapacity];
    mFunctors = new MR::FunctorBase*[mCastCapacity];
    mNerves = new const Nerve*[mCastCapacity];
    for (s32 i = 0; i < mCastCapacity; i++) {
        mCastList[i] = nullptr;
        mFunctors[i] = nullptr;
        mNerves[i] = nullptr;
    }
}

void DemoActionInfo::registerCast(LiveActor* pActor) {
    if (mCastCount == mCastCapacity) {
        mCastList = MR::growArray(mCastList, mCastCapacity);
        mFunctors = MR::growArray(mFunctors, mCastCapacity);
        mNerves = MR::growArray(mNerves, mCastCapacity);
        for (s32 i = mCastCapacity; i < mCastCapacity * 2; i++) {
            mFunctors[i] = nullptr;
            mNerves[i] = nullptr;
        }
        mCastCapacity *= 2;
    }

    mCastList[mCastCount] = pActor;
    mCastCount++;
}

void DemoActionInfo::registerFunctor(const LiveActor* pActor, const MR::FunctorBase& rFunctor) {
    for (s32 i = 0; i < mCastCount; i++) {
        if (mCastList[i] == pActor) {
            mFunctors[i] = rFunctor.clone(nullptr);
            return;
        }
    }
}

void DemoActionInfo::registerNerve(const LiveActor* pActor, const Nerve* pNerve) {
    for (s32 i = 0; i < mCastCount; i++) {
        if (mCastList[i] == pActor) {
            mNerves[i] = pNerve;
            return;
        }
    }
}

void DemoActionInfo::executeActionFirst() const {
    if (mCastCount > 0) {
        ::setTalkAnimCtrlInterpole(mCastList[0], 0);
    }

    LiveActor* actor;
    for (s32 i = 0; i < mCastCount; i++) {
        actor = mCastList[i];
        // Each cast of a function or nerve action has its own (P-259: one with none was called through null).
        if (mActionType == 2) {
            if (mFunctors[i] == nullptr) {
                NEBULA_PANIC("a cutscene's function action: its cast %s has no function", actor->mName);
            }
            mFunctors[i]->operator()();
        } else if (mActionType == 3) {
            if (mNerves[i] == nullptr) {
                NEBULA_PANIC("a cutscene's nerve action: its cast %s has no nerve", actor->mName);
            }
            actor->setNerve(mNerves[i]);
        } else if (mActionType == 0) {
            actor->appear();
        } else if (mActionType == 1) {
            actor->kill();
        } else if (mActionType == 4) {
            MR::onSwitchA(actor);
        } else if (mActionType == 5) {
            MR::onSwitchB(actor);
        } else if (mActionType == 6) {
            MR::showModel(actor);
        } else if (mActionType == 7) {
            MR::hideModel(actor);
        } else if (mActionType == 8) {
            MR::tryTalkTimeKeepDemoMarioPuppetable(::findTalkMessageCtrl(actor));
        } else if (mActionType == 9) {
            MR::tryTalkTimeKeepDemoWithoutPauseMarioPuppetable(::findTalkMessageCtrl(actor));
        } else if (mActionType == 10) {
            MR::tryTalkTimeKeepDemoWithoutPauseMarioPuppetable(::findTalkMessageCtrl(actor));
        } else if (mActionType == 11) {
            // noop
        } else if (mActionType == 12) {
            MR::offSwitchA(actor);
        } else if (mActionType == 13) {
            MR::offSwitchB(actor);
        }

        if (!MR::isNullOrEmptyString(mAnimName)) {
            MR::startAction(actor, mAnimName);
        }

        if (!MR::isNullOrEmptyString(mPosName)) {
            MR::findNamePos(mPosName, &actor->mPosition, &actor->mRotation);
            // C1: the cast is put on its mark (position and turn) for the part: a new life, not a slide and a turn
            // across the in-between pictures.
            MotionSignal::newLife(actor);
        }
    }
}

void DemoActionInfo::executeActionLast() const {
    if (mCastCount > 0) {
        ::setTalkAnimCtrlInterpole(mCastList[0], 0);
    }

    for (s32 i = 0; i < mCastCount; i++) {
        LiveActor* const actor = mCastList[i];
        if (mActionType == 9) {
            ::setTalkAnimCtrlInterpole(actor, -1);
        }
    }
}

void DemoActionKeeper::initCast(LiveActor* pActor, const TableIter& rIter) {
    if (mNumInfos <= 0) {
        return;
    }

    for (s32 i = 0; i < mNumInfos; i++) {
        DemoActionInfo* info = mInfoArray[i];
        if (DemoFunction::isTargetDemoCast(pActor, rIter, info->mCastName, info->mCastID)) {
            mInfoArray[i]->registerCast(pActor);
        }
    }
}

void DemoActionKeeper::registerFunctor(const LiveActor* pActor, const MR::FunctorBase& rFunctor, const char* pPartName) {
    for (s32 i = 0; i < mNumInfos; i++) {
        DemoActionInfo* info = mInfoArray[i];

        if (info && (pPartName == nullptr || MR::isEqualString(info->mPartName, pPartName))) {
            for (s32 j = 0; j < info->mCastCount; j++) {
                if (MR::isSame(info->mCastList[j], pActor)) {
                    info->registerFunctor(pActor, rFunctor);
                }
            }
        }
    }
}

void DemoActionKeeper::registerNerve(const LiveActor* pActor, const Nerve* pNerve, const char* pPartName) {
    for (s32 i = 0; i < mNumInfos; i++) {
        DemoActionInfo* info = mInfoArray[i];

        if (info && (pPartName == nullptr || MR::isEqualString(info->mPartName, pPartName))) {
            for (s32 j = 0; j < info->mCastCount; j++) {
                if (MR::isSame(info->mCastList[j], pActor)) {
                    info->registerNerve(pActor, pNerve);
                }
            }
        }
    }
}

void DemoActionKeeper::update() {
    DemoActionInfo* info;
    if (mNumInfos > 0) {
        for (s32 i = 0; i < mNumInfos; i++) {
            info = mInfoArray[i];
            if (MR::isDemoPartFirstStep(info->mPartName)) {
                mInfoArray[i]->executeActionFirst();
            } else if (MR::isDemoPartLastStep(info->mPartName)) {
                mInfoArray[i]->executeActionLast();
            }
        }
    }
}

bool DemoActionKeeper::isRegisteredDemoActionAppear(const LiveActor* pActor) const {
    return isRegisteredDemoAction(pActor, 0);
}

bool DemoActionKeeper::isRegisteredDemoActionFunctor(const LiveActor* pActor) const {
    return isRegisteredDemoAction(pActor, 2);
}

bool DemoActionKeeper::isRegisteredDemoActionNerve(const LiveActor* pActor) const {
    return isRegisteredDemoAction(pActor, 3);
}

bool DemoActionKeeper::isRegisteredDemoAction(const LiveActor* pActor, s32 actionType) const {
    DemoActionInfo* info;
    const s32 count = mNumInfos;
    for (s32 i = 0; i < count; i++) {
        info = mInfoArray[i];
        for (s32 j = 0; j < info->mCastCount; j++) {
            if (pActor == info->mCastList[j] && info->mActionType == actionType) {
                return true;
            }
        }
    }

    return false;
}

DemoActionKeeper::DemoActionKeeper(const DemoExecutor* pExector) {
    mDemoExecutor = pExector;
    mNumInfos = 0;
    mInfoArray = nullptr;
    Table* table = nullptr;
    mNumInfos = DemoFunction::createSheetParser(mDemoExecutor, "Action", &table);
    mInfoArray = new DemoActionInfo*[mNumInfos];

    for (s32 i = 0; i < mNumInfos; i++) {
        mInfoArray[i] = new DemoActionInfo();
        DemoActionInfo* info = mInfoArray[i];
        table->getValue< const char* >(i, "PartName", &info->mPartName);
        table->getValue< const char* >(i, "CastName", &info->mCastName);
        table->getValue< s32 >(i, "CastID", &info->mCastID);
        table->getValue< s32 >(i, "ActionType", &info->mActionType);
        table->getValue< const char* >(i, "PosName", &info->mPosName);
        table->getValue< const char* >(i, "AnimName", &info->mAnimName);
    }
}
