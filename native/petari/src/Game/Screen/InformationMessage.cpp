#include "Game/Screen/InformationMessage.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Screen/IconAButton.hpp"
#include "Game/Util/DemoUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/System/LumaCore.hpp"

namespace NrvInformationMessage {
    NEW_NERVE(InformationMessageNrvAppear, InformationMessage, Appear);
    NEW_NERVE(InformationMessageNrvWait, InformationMessage, Wait);
    NEW_NERVE(InformationMessageNrvDisappear, InformationMessage, Disappear);
};  // namespace NrvInformationMessage

InformationMessage::InformationMessage() : LayoutActor("インフォメーションメッセージ", true), mAButtonIcon(nullptr), mIsCenter(false) {
    lumacore::setClass(this, lumacore::kClassId< InformationMessage >);
}

void InformationMessage::init(const TableIter& /*rIter*/) {
    initLayoutManager("InformationWindow", 2);
    MR::createAndAddPaneCtrl(this, "AButtonPosC", 1);
    MR::createAndAddPaneCtrl(this, "AButtonPosU", 1);
    MR::connectToSceneLayoutDecoration(this);

    mAButtonIcon = new IconAButton(true, false);
    mAButtonIcon->initWithoutIter();

    if (MR::isExistSceneObj(SceneObj_DemoDirector)) {
        MR::registerDemoSimpleCastAll(this);
        MR::registerDemoSimpleCastAll(mAButtonIcon);
    }

    initNerve(GET_NERVE(InformationMessage, InformationMessageNrvAppear));
}

void InformationMessage::appear() {
    if (mIsCenter) {
        MR::hidePaneRecursive(this, "InfoWindowUp");
        MR::showPaneRecursive(this, "InfoWindowCenter");
    } else {
        MR::showPaneRecursive(this, "InfoWindowUp");
        MR::hidePaneRecursive(this, "InfoWindowCenter");
    }

    MR::startAnim(this, "Appear", 0);
    MR::startAnim(this, "Line", 1);
    MR::setAnimFrameAndStopAdjustTextHeight(this, mIsCenter ? "InfConfirmC" : "InfConfirmU", 1);
    setNerve(GET_NERVE(InformationMessage, InformationMessageNrvAppear));
    LayoutActor::appear();
}

void InformationMessage::appearWithButtonLayout() {
    appear();
    mAButtonIcon->setFollowActorPane(this, mIsCenter ? "AButtonPosC" : "AButtonPosU");
    mAButtonIcon->openWithoutMessage();
    MR::requestMovementOn(mAButtonIcon);
}

void InformationMessage::disappear() {
    setNerve(GET_NERVE(InformationMessage, InformationMessageNrvDisappear));
}

void InformationMessage::setMessage(const char* pMessageId) {
    MR::setTextBoxGameMessageRecursive(this, nullptr, pMessageId);
    MR::fitReplacedTextRecursive(this, nullptr);
}

void InformationMessage::setMessage(const TextRuns& rMessage) {
    MR::setTextBoxMessageRecursive(this, nullptr, rMessage);
    MR::fitReplacedTextRecursive(this, nullptr);
}

void InformationMessage::setReplaceString(const TextRuns& rString, s32 argIndex) {
    MR::setTextBoxArgStringRecursive(this, nullptr, rString, argIndex);
    MR::fitReplacedTextRecursive(this, nullptr);
}

void InformationMessage::exeAppear() {
    MR::setNerveAtAnimStopped(this, GET_NERVE(InformationMessage, InformationMessageNrvWait), 0);
}

void InformationMessage::exeWait() {
    MR::startAnimAtFirstStep(this, "Wait", 0);
}

void InformationMessage::exeDisappear() {
    if (MR::isFirstStep(this)) {
        MR::startAnim(this, "End", 0);

        if (!MR::isDead(mAButtonIcon)) {
            mAButtonIcon->term();
        }
    }

    MR::killAtAnimStopped(this, 0);
}
