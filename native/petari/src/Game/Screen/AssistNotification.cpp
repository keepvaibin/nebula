#include "Game/Screen/AssistNotification.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Player/MarioHolder.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/System/PlayOptions.hpp"
#include "Game/Util/DemoUtil.hpp"
#include "Game/Util/EventUtil.hpp"
#include "Game/Util/FileUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/PlayerUtil.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/StringUtil.hpp"

namespace NrvAssistNotification {
    NEW_NERVE(AssistNotificationNrvWatch, AssistNotification, Watch);
    NEW_NERVE(AssistNotificationNrvAppear, AssistNotification, Appear);
    NEW_NERVE(AssistNotificationNrvStay, AssistNotification, Stay);
    NEW_NERVE(AssistNotificationNrvEnd, AssistNotification, End);
};  // namespace NrvAssistNotification

AssistNotification::AssistNotification()
    : LayoutActor("AssistNotification", true), mHasLayout(false), mShownThisStage(false) {
}

void AssistNotification::init(const TableIter& /*rIter*/) {
    if (!MR::isExistLayoutArchive("AssistNotification")) {
        mHasLayout = false;
        kill();
        return;
    }

    mHasLayout = true;
    initLayoutManager("AssistNotification", 1);
    MR::connectToSceneLayout(this);
    if (MR::isExistSceneObj(SceneObj_DemoDirector)) {
        MR::registerDemoSimpleCastAll(this);
    }

    if (MR::isExistGameMessage("ZZZ_Layout_AssistNotificationTxtAm")) {
        MR::setTextBoxGameMessageRecursive(this, "TxtAm", "ZZZ_Layout_AssistNotificationTxtAm");
    }

    initNerve(GET_NERVE(AssistNotification, AssistNotificationNrvWatch));
    MR::hideLayout(this);
}

void AssistNotification::appear() {
    if (!mHasLayout) {
        return;
    }

    LayoutActor::appear();
    MR::showLayout(this);
    setNerve(GET_NERVE(AssistNotification, AssistNotificationNrvAppear));
}

void AssistNotification::exeWatch() {
    if (!mHasLayout || mShownThisStage || !PlayOptionsOf::now().mAssistMode ||
        MR::isGalaxyDarkCometAppearInCurrentStage()) {
        return;
    }

    if (!MR::isExistSceneObj(SceneObj_MarioHolder) || MR::getMarioHolder()->getMarioActor() == nullptr) {
        return;
    }

    const char* pAnimName = MR::getPlayerCurrentBckName();
    if (pAnimName != nullptr && MR::isEqualString(pAnimName, "StageStartGround")) {
        mShownThisStage = true;
        appear();
    }
}

void AssistNotification::exeAppear() {
    if (MR::isFirstStep(this)) {
        MR::startAnim(this, "Appear", 0);
    }

    if (MR::isAnimStopped(this, 0)) {
        setNerve(GET_NERVE(AssistNotification, AssistNotificationNrvStay));
    }
}

void AssistNotification::exeStay() {
    if (MR::isFirstStep(this)) {
        MR::startAnim(this, "Wait", 0);
    }

    if (MR::isStep(this, 180) || MR::isAnimStopped(this, 0)) {
        setNerve(GET_NERVE(AssistNotification, AssistNotificationNrvEnd));
    }
}

void AssistNotification::exeEnd() {
    if (MR::isFirstStep(this)) {
        MR::startAnim(this, "End", 0);
    }

    if (MR::isAnimStopped(this, 0)) {
        MR::hideLayout(this);
        kill();
    }
}
