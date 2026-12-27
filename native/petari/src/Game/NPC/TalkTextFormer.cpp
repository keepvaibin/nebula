#include "Game/NPC/TalkTextFormer.hpp"
#include <nebula_game_api.h>
#include "Game/NPC/DialogueFit.hpp"
#include "Game/NPC/TalkMessageCtrl.hpp"
#include "Game/Screen/LayoutCoreUtil.hpp"
#include "Game/System/PlayOptions.hpp"
#include "Game/Util/MessageTag.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/System/NebulaCutsceneSkip.hpp"
#include "Game/System/NebulaText.hpp"
#include "Game/System/NebulaTextReplace.hpp"
#include "Game/Screen/CustomTagProcessor.hpp"
#include "Game/Screen/NebulaUi.hpp"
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

    // Chinese and Japanese lines join without a space between them.
    bool isJoinedWhole(u32 code) {
        return (code >= 0x2E80 && code < 0x3130) || (code >= 0x3190 && code < 0xAC00) || (code >= 0xF900 && code < 0xFB00) ||
               (code >= 0xFF00 && code < 0xFFF0);
    }

    // The name in its colour (the game's blue, CustomTagProcessor), on a line of its own or with a colon before the text.
    void addSpeaker(TextRunBuffer* pPage, const char* pTextId, bool ownLine) {
        const u16 cNameColor = 3 << 8;
        const u16 cPlainColor = 0;
        MR::Text16 name;
        NebulaUi::getText(name, pTextId);
        if (name.c_str()[0] == 0) {
            return;
        }
        pPage->addTag(MessageTagGroup_System, 0, &cNameColor, 1);
        pPage->addUnits(name.c_str());
        if (!ownLine) {
            pPage->addUnits(u": ");
        }
        pPage->addTag(MessageTagGroup_System, 0, &cPlainColor, 1);
        if (ownLine) {
            pPage->addCode(U'\n');
        }
    }

    // The text with its line breaks after the first `kept` taken out, for the writer to break it.
    void joinLines(TextRunBuffer* pOut, const TextRuns& rText, u32 kept) {
        TextRunReader reader(rText, TextRunReader::end(rText));
        u32 code = 0;
        u32 previous = 0;
        const MessageTagRecord* pTag = nullptr;
        for (TextRunReader::Item item = reader.Next(&code, &pTag); item != TextRunReader::Item_End; item = reader.Next(&code, &pTag)) {
            if (item == TextRunReader::Item_Tag) {
                pOut->addRecord(rText, *pTag);
                continue;
            }
            if (code != U'\n' || kept > 0) {
                kept -= code == U'\n' ? 1 : 0;
                pOut->addCode(static_cast< char32_t >(code));
                previous = code;
                continue;
            }
            if (!isJoinedWhole(previous) && previous != U' ' && previous != 0) {
                pOut->addCode(U' ');
                previous = U' ';
            }
        }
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
    const TextRunPos end = MR::findRunsPageEnd(mText, mPage);
    if (mSpeaker != nullptr && PlayOptionsOf::now().mSpeakerNames) {
        ::addSpeaker(&page, mSpeaker, mSpeakerPlace == SpeakerPlace_Line);
    }
    const u32 ownLine = mSpeakerPlace == SpeakerPlace_Line ? 1 : 0;
    const bool named = page.view().mRunNum != 0;
    page.addRuns(mText, mPage, end);
    if (mScale > 0.0f) {
        scaleBoxes();
    }
    // A mod's replacement can be longer than the word the line was broken for.
    const bool replaced = NebulaTextReplace::isActive();
    if (replaced && mBoxNum == 0) {
        collectBoxes(mPaneName);
    }
    if (mScale > 1.0f || replaced) {
        if (isTooWide(page.view())) {
            // The message's lines were broken for the boxes' own letters: larger letters and longer words are broken
            // again by the writer, at the boxes' width.
            TextRunBuffer joined;
            ::joinLines(&joined, page.view(), named ? ownLine : 0);
            page.assign(joined);
        }
    }
    MR::setTextBoxMessageRecursive(mHostActor, mPaneName, page.view());
    mGrown = 0.0f;
    // A page at the game's own size without a name keeps the game's own boxes.
    if (mScale > 0.0f && (mScale != 1.0f || named)) {
        fitBoxes();
    }
    MR::initTagProcessorRecursive(mHostActor, mPaneName, mFormMode);
}

void TalkTextFormer::setLetterScale(f32 scale) {
    if (mBoxNum == 0) {
        collectBoxes(mPaneName);
    }
    mScale = scale;
}

void TalkTextFormer::collectBoxes(const char* pPaneName) {
    Ui::Pane* const pPane = MR::getPane(mHostActor, pPaneName);
    if (pPane == nullptr) {
        return;
    }
    Ui::TextBox* const pBox = Ui::PaneCast< Ui::TextBox >(pPane);
    if (pBox != nullptr && mBoxNum < cBoxes) {
        mBoxes[mBoxNum++] = Box{pBox, pBox->mFontSize.width, pBox->mFontSize.height, pBox->mCharSpace, pBox->mLineSpace, pBox->mSize.height};
    }
    for (Ui::Pane* pChild : pPane->GetChildList()) {
        collectBoxes(pChild->mName);
    }
}

void TalkTextFormer::scaleBoxes() {
    for (u32 i = 0; i < mBoxNum; i++) {
        const Box& rBox = mBoxes[i];
        rBox.mBox->SetFontSize(Ui::Size(rBox.mFontWidth * mScale, rBox.mFontHeight * mScale));
        rBox.mBox->mCharSpace = rBox.mCharSpace * mScale;
        rBox.mBox->mLineSpace = rBox.mLineSpace * mScale;
        rBox.mBox->mSize.height = rBox.mHeight;
        // The sizes the tags go back to, and a ruby's.
        if (CustomTagProcessor* const pProcessor = static_cast< CustomTagProcessor* >(rBox.mBox->mpTagProcessor)) {
            pProcessor->mFontWidth = rBox.mFontWidth * mScale;
            pProcessor->mFontHeight = rBox.mFontHeight * mScale;
            pProcessor->mRubyFontWidth = rBox.mFontWidth * mScale * 0.5f;
            pProcessor->mRubyFontHeight = rBox.mFontHeight * mScale * 0.5f;
        }
    }
}

// Whether a line of the text is wider than the boxes.
bool TalkTextFormer::isTooWide(const TextRuns& rText) const {
    for (u32 i = 0; i < mBoxNum; i++) {
        Ui::TextBox* const pBox = mBoxes[i].mBox;
        LayoutCoreUtil::setTextBoxMessage(pBox, rText);
        const f32 width = pBox->mSize.width;
        pBox->mSize.width = 4000.0f;
        const Ui::Rect rect = pBox->GetTextDrawRect();
        pBox->mSize.width = width;
        if (rect.right - rect.left > width) {
            return true;
        }
    }
    return false;
}

void TalkTextFormer::fitBoxes() {
    for (u32 i = 0; i < mBoxNum; i++) {
        const Ui::Rect rect = mBoxes[i].mBox->GetTextDrawRect();
        const f32 grown = DialogueFit::grown(rect.bottom - rect.top, mBoxes[i].mHeight);
        mGrown = grown > mGrown ? grown : mGrown;
    }
    for (u32 i = 0; i < mBoxNum; i++) {
        mBoxes[i].mBox->mSize.height = mBoxes[i].mHeight + mGrown;
    }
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
