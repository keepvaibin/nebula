#include "Game/Screen/ErrorMessageWindow.hpp"
#include "Game/Screen/NebulaUi.hpp"
#include "Game/System/NebulaText.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/SystemUtil.hpp"
#include "Game/Util/TextRunBuffer.hpp"
#include "Game/System/LumaCore.hpp"

namespace {
    NEW_NERVE(ErrorMessageWindowHide, ErrorMessageWindow, Hide);
    NEW_NERVE(ErrorMessageWindowAppear, ErrorMessageWindow, Appear);
    NEW_NERVE(ErrorMessageWindowDisplay, ErrorMessageWindow, Display);
    NEW_NERVE(ErrorMessageWindowDisappear, ErrorMessageWindow, Disappear);
    NEW_NERVE(ErrorMessageWindowDisappearBeforeAppear, ErrorMessageWindow, DisappearBeforeAppear);
};  // namespace

ErrorMessageWindow::ErrorMessageWindow() : LayoutActor("エラーメッセージ表示", false), mMessageId(nullptr), mTexture(nullptr) {
    lumacore::setClass(this, lumacore::kClassId< ErrorMessageWindow >);
}

void ErrorMessageWindow::init(const TableIter& /*rIter*/) {
    initLayoutManagerNoConvertFilename("ErrorMessageWindow", 1);
    initNerve(GET_NERVE_ANON(ErrorMessageWindowHide));
    kill();
}

void ErrorMessageWindow::appear() {
    LayoutActor::appear();
    MR::hideLayout(this);
}

bool ErrorMessageWindow::isAnimEnd() const {
    return isNerve(GET_NERVE_ANON(ErrorMessageWindowDisplay)) || isNerve(GET_NERVE_ANON(ErrorMessageWindowHide));
}

void ErrorMessageWindow::appearWithMessage(const char* pMessageId, MessageType messageType, const Ui::TexMap* pTexture) {
    mMessageType = messageType;
    mMessageId = pMessageId;
    mTexture = pTexture;

    MR::setTextBoxFontRecursive(this, "ErrorTextHalf", MR::getFontOnCurrentLanguage());
    MR::setTextBoxFontRecursive(this, "ErrorMessage", MR::getFontOnCurrentLanguage());

    if (MR::isDead(this)) {
        appear();
        setNerve(GET_NERVE_ANON(ErrorMessageWindowAppear));
    } else {
        setNerve(GET_NERVE_ANON(ErrorMessageWindowDisappearBeforeAppear));
    }
}

void ErrorMessageWindow::disappear() {
    setNerve(GET_NERVE_ANON(ErrorMessageWindowDisappear));
}

void ErrorMessageWindow::exeHide() {
    if (MR::isFirstStep(this)) {
        kill();
    }
}

void ErrorMessageWindow::exeAppear() {
    if (MR::isFirstStep(this)) {
        TextRuns message = TextRuns::none();
        TextRunBuffer nebulaText;

        switch (mMessageType) {
        case MessageType_System:
            message = MR::getSystemMessageDirect(mMessageId);
            break;
        case MessageType_Game:
            message = MR::getGameMessageDirect(mMessageId);
            break;
        case MessageType_Nebula: {
            static MR::GrowBuffer< char16_t > sText{nullptr, 0, 1};
            NebulaUi::getText(sText, mMessageId);
            nebulaText.addUnits(sText.mItems);
            message = nebulaText.view();
            break;
        }
        }

        if (mTexture != nullptr) {
            MR::showPane(this, "PicDummy");
            MR::showPane(this, "ErrorTextHalf");
            MR::hidePane(this, "ErrorMessage");
            MR::replacePaneTexture(this, "PicDummy", mTexture, 0);
            MR::setTextBoxMessageRecursive(this, "ErrorTextHalf", message);
        } else {
            MR::hidePane(this, "PicDummy");
            MR::hidePane(this, "ErrorTextHalf");
            MR::showPane(this, "ErrorMessage");
            MR::setTextBoxHorizontalPositionCenterRecursive(this, "ErrorMessage");
            MR::setTextBoxVerticalPositionCenterRecursive(this, "ErrorMessage");
            MR::setTextBoxMessageRecursive(this, "ErrorMessage", message);
        }

        MR::showLayout(this);
        MR::startAnim(this, "Appear", 0);
    }

    MR::setNerveAtAnimStopped(this, GET_NERVE_ANON(ErrorMessageWindowDisplay), 0);
}

void ErrorMessageWindow::exeDisplay() {
    if (MR::isFirstStep(this)) {
        MR::startAnim(this, "Wait", 0);
    }
}

void ErrorMessageWindow::exeDisappear() {
    if (MR::isFirstStep(this)) {
        MR::startAnim(this, "End", 0);
    }

    MR::setNerveAtAnimStopped(this, GET_NERVE_ANON(ErrorMessageWindowHide), 0);
}

void ErrorMessageWindow::exeDisappearBeforeAppear() {
    if (MR::isFirstStep(this)) {
        MR::startAnim(this, "End", 0);
    }

    MR::setNerveAtAnimStopped(this, GET_NERVE_ANON(ErrorMessageWindowAppear), 0);
}
