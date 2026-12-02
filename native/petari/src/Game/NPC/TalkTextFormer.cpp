#include "Game/NPC/TalkTextFormer.hpp"
#include <nebula_game_api.h>
#include "Game/NPC/TalkMessageCtrl.hpp"
#include "Game/System/NebulaCutsceneSkip.hpp"
#include "Game/System/NebulaText.hpp"
#include "Game/Screen/CustomTagProcessor.hpp"
#include "Game/System/Language.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/TextRunBuffer.hpp"
#include <Game/Ui/TextBox.hpp>
#include "Game/System/NebulaHost.hpp"

namespace {
    Ui::TextBox* getTextBoxPane(LayoutActor* pActor, const char* pPaneName) {
        Ui::TextBox* pTextBox = Ui::PaneCast< Ui::TextBox >(MR::getPane(pActor, pPaneName));

        return pTextBox;
    }

    // The first text box at or under the pane (a balloon's Text00 holds its text and the text's shadow).
    Ui::TextBox* findTextBox(LayoutActor* pActor, const char* pPaneName) {
        Ui::TextBox* pTextBox = getTextBoxPane(pActor, pPaneName);
        Ui::Pane* pPane = MR::getPane(pActor, pPaneName);
        if (pTextBox != nullptr || pPane == nullptr) {
            return pTextBox;
        }
        for (Ui::Pane* pChild : pPane->GetChildList()) {
            pTextBox = findTextBox(pActor, pChild->mName);
            if (pTextBox != nullptr) {
                return pTextBox;
            }
        }
        return nullptr;
    }

    // Whether the draw shows the box: its layout is drawn (LayoutActor::draw) and the box and every pane above it are
    // visible (Ui::Layout::DrawRange skips a hidden pane with all below it).
    bool isTextBoxDrawn(const LayoutActor* pActor, const Ui::TextBox* pTextBox) {
        if (!MR::isExecuteDrawLayout(pActor)) {
            return false;
        }
        for (const Ui::Pane* pPane = pTextBox; pPane != nullptr; pPane = pPane->GetParent()) {
            if (!pPane->IsVisible()) {
                return false;
            }
        }
        return true;
    }
};  // namespace

namespace MR {
    inline f32 getLanguageRate() {
        return getLanguage() == LanguageId_JpJapanese ? 1.0f : 1.25f;
    }

    void initTagProcessorRecursive(LayoutActor* pActor, const char* pPaneName, s32 mode) {
        Ui::TextBox* pTextBox = ::getTextBoxPane(pActor, pPaneName);
        if (pTextBox != nullptr) {
            CustomTagProcessor* pProcessor = static_cast< CustomTagProcessor* >(pTextBox->mpTagProcessor);
            f32 rate = getLanguageRate();

            switch (mode) {
            case TalkTextForm_Whole:
                pProcessor->initAlpha(0.0f, 0.0f, 0, 0);
                break;
            case TalkTextForm_Talk:
                pProcessor->initAlpha(0.8f * rate, 0.9f, 0, 0);
                break;
            case TalkTextForm_Event:
                pProcessor->initAlpha(0.35f * rate, 0.9f, 0, 0);
                break;
            }
        }

        Ui::Pane* pPane = getPane(pActor, pPaneName);
        if (pPane == nullptr) {
            return;  // a balloon's layout without the pane (P-251)
        }
        for (Ui::Pane* pChild : pPane->GetChildList()) {
            initTagProcessorRecursive(pActor, pChild->mName, mode);
        }
    }

    void nextStepTagProcessorRecursive(LayoutActor* pActor, const char* pPaneName) {
        Ui::TextBox* pTextBox = ::getTextBoxPane(pActor, pPaneName);
        if (pTextBox != nullptr) {
            CustomTagProcessor* pProcessor = static_cast< CustomTagProcessor* >(pTextBox->mpTagProcessor);
            pProcessor->mColorIndex = 0;
            pProcessor->mSoundIndex = 0;
            pProcessor->mAlphaCtrl.update();
            // The text's sound tags whose characters have begun to show start now, in the step, where the draw would
            // print them (P-214): the text walked as it is drawn, for a box the draw will show.
            if (::isTextBoxDrawn(pActor, pTextBox)) {
                pProcessor->mIsSoundPass = true;
                pTextBox->PrintSilent();
                pProcessor->mIsSoundPass = false;
            }
        }

        Ui::Pane* pPane = getPane(pActor, pPaneName);
        if (pPane == nullptr) {
            return;  // a balloon's layout without the pane (P-251)
        }
        for (Ui::Pane* pChild : pPane->GetChildList()) {
            nextStepTagProcessorRecursive(pActor, pChild->mName);
        }
    }

    bool isEndStepTagProcessorRecursive(const LayoutActor* pActor, const char* pPaneName, bool isEnd) {
        Ui::Pane* pTargetPane = getPane(pActor, pPaneName);
        Ui::TextBox* pTextBox = Ui::PaneCast< Ui::TextBox >(pTargetPane);
        if (pTextBox != nullptr) {
            CustomTagProcessor* pProcessor = static_cast< CustomTagProcessor* >(pTextBox->mpTagProcessor);
            isEnd &= pProcessor->mAlphaCtrl.isEnd();
        }

        Ui::Pane* pPane = getPane(pActor, pPaneName);
        if (pPane == nullptr) {
            return isEnd;  // a balloon's layout without the pane (P-251)
        }
        for (Ui::Pane* pChild : pPane->GetChildList()) {
            isEnd &= isEndStepTagProcessorRecursive(pActor, pChild->mName, true);
        }

        return isEnd;
    }
};  // namespace MR

TalkTextFormer::TalkTextFormer(LayoutActor* pActor, const char* pPaneName)
    : mHostActor(pActor), mText(TextRuns::none()), mPage(TextRunReader::begin()), mFormMode(), mPaneName(pPaneName) {
}

void TalkTextFormer::formMessage(const TextRuns& rText, s32 mode) {
    mText = rText;
    mPage = TextRunReader::begin();
    mFormMode = mode;
    if (NebulaText::isTalk(mText)) {
        NebulaText::fitTalk(&mText, ::findTextBox(mHostActor, mPaneName));
    }
    formPage();
}

// The page from mPage to its end, set as the game sets a message.
void TalkTextFormer::formPage() {
    TextRunBuffer page;
    page.addRuns(mText, mPage, MR::findRunsPageEnd(mText, mPage));
    MR::setTextBoxMessageRecursive(mHostActor, mPaneName, page.view());
    MR::initTagProcessorRecursive(mHostActor, mPaneName, mFormMode);
}

void TalkTextFormer::setArg(const CustomTagArg& rTag, s32 argIndex) {
    if (rTag.mArgType == CustomTagArg::Type_Int) {
        MR::setTextBoxArgNumberRecursive(mHostActor, mPaneName, rTag.mIntArg, argIndex);
    } else if (rTag.mArgType == CustomTagArg::Type_Char) {
        MR::setTextBoxArgStringRecursive(mHostActor, mPaneName, rTag.mText, argIndex);
    }

    MR::initTagProcessorRecursive(mHostActor, mPaneName, mFormMode);
}

bool TalkTextFormer::nextPage() {
    TextRunPos next;
    if (mText.isNone() || !MR::findRunsNextPage(mText, mPage, &next)) {
        return false;
    }
    mPage = next;
    formPage();
    return true;
}

bool TalkTextFormer::hasNextPage() const {
    TextRunPos next;
    return !mText.isNone() && MR::findRunsNextPage(mText, mPage, &next);
}

void TalkTextFormer::updateTalking() {
    MR::nextStepTagProcessorRecursive(mHostActor, mPaneName);
}

// Nebula's text speed (NEBULA_OPTION_TEXT_SPEED): 1 to 3 steps a frame, 4 the whole page at once, its pauses included.
// A skipped cutscene's pages come whole.
void TalkTextFormer::updateTalkingAtTextSpeed() {
    updateTalking();
    const u32 speed = NebulaCutsceneSkip::isSkipping() ? 4 : NebulaHost::option(NEBULA_OPTION_TEXT_SPEED);
    for (u32 extra = speed >= 4 ? 0x2000 : speed - 1; extra != 0 && !isTextAppearedAll(); extra--) {
        updateTalking();
    }
}

bool TalkTextFormer::isTextAppearedAll() const {
    if (mFormMode == TalkTextForm_Whole) {
        return true;
    }

    return MR::isEndStepTagProcessorRecursive(mHostActor, mPaneName, true);
}
