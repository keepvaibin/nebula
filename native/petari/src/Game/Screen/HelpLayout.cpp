#include "Game/Screen/HelpLayout.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Screen/ActionGuideLayout.hpp"
#include "Game/Screen/BackButton.hpp"
#include "Game/Screen/ButtonPaneController.hpp"
#include "Game/System/MessageHolder.hpp"
#include "Game/Ui/Font.hpp"
#include "Game/Util/FileUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/PlayerInputUtil.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/Util/StarPointerUtil.hpp"
#include "Game/Util/SystemUtil.hpp"

namespace NrvHelpLayout {
    NEW_NERVE(HelpLayoutNrvAppear, HelpLayout, Appear);
    NEW_NERVE(HelpLayoutNrvWait, HelpLayout, Wait);
    NEW_NERVE(HelpLayoutNrvEnd, HelpLayout, End);
};  // namespace NrvHelpLayout

namespace {
    struct HelpPaneBinding {
        const char* mPane;
        const char* mKey;
        bool mIsIcon;
    };

    // Every 1P, 2P, and notice pane in Switch Help.arc/help.brlyt mapped to its ZZZ_Layout_Help* key.
    const HelpPaneBinding cHelpPaneBindings[] = {
        {"1PTxtZL", "ZZZ_Layout_HelpCrouch", false},
        {"1PIconZL", "ZZZ_Layout_HelpZL", true},
        {"1PTxtL", "ZZZ_Layout_HelpReCamera", false},
        {"1PIconL", "ZZZ_Layout_HelpL", true},
        {"1PTxtZR", "ZZZ_Layout_HelpShoot", false},
        {"1PIconZR", "ZZZ_Layout_HelpZR", true},
        {"1PTxtR", "ZZZ_Layout_HelpRePoint", false},
        {"1PIconR", "ZZZ_Layout_HelpR", true},
        {"1PTxtStickL", "ZZZ_Layout_HelpMove_00", false},
        {"1PIconStickL", "ZZZ_Layout_HelpStickL", true},
        {"1PTxtPlus", "ZZZ_Layout_HelpPause", false},
        {"1PIconPlus", "ZZZ_Layout_HelpPlus", true},
        {"1PTxtXY", "ZZZ_Layout_HelpSpin_00", false},
        {"1PIconXY", "ZZZ_Layout_HelpXY", true},
        {"1PTxtAB", "ZZZ_Layout_HelpJumpSwim", false},
        {"1PIconAB", "ZZZ_Layout_HelpAB", true},
        {"1PTxtStickR", "ZZZ_Layout_HelpCam_00", false},
        {"1PIconStickR", "ZZZ_Layout_HelpStickR", true},
        {"1PTxtAim", "ZZZ_Layout_HelpAim_00", false},
        {"1PIconAim", "ZZZ_Layout_HelpAim", true},
        {"1PTxtSpin", "ZZZ_Layout_HelpSpin_01", false},
        {"1PIconSpin", "ZZZ_Layout_HelpSpin", true},
        {"2PRTxtSL", "ZZZ_Layout_HelpCrouch", false},
        {"2PRIconSL", "ZZZ_Layout_HelpSL", true},
        {"2PRTxtStick", "ZZZ_Layout_HelpMove_01", false},
        {"2PRIconStick", "ZZZ_Layout_HelpStick", true},
        {"2PRTxtStckDU", "ZZZ_Layout_HelpCam_01", false},
        {"2PIconStickDU", "ZZZ_Layout_HelpStickDU", true},
        {"2PRTxtStickD", "ZZZ_Layout_HelpRePoint", false},
        {"2PRIconStickD", "ZZZ_Layout_HelpStickD", true},
        {"2PRTxtSR", "ZZZ_Layout_HelpShoot", false},
        {"2PRIconSR", "ZZZ_Layout_HelpSR", true},
        {"2PRTxtDU", "ZZZ_Layout_HelpReCamera", false},
        {"2PRIconDU", "ZZZ_Layout_HelpDU", true},
        {"2PRTxtDRD", "ZZZ_Layout_HelpJumpSwim", false},
        {"2PRIconDRD", "ZZZ_Layout_HelpDRD", true},
        {"2PRTxtDL", "ZZZ_Layout_HelpSpin_00", false},
        {"2PRIconDL", "ZZZ_Layout_HelpDL", true},
        {"2PRTxtAim", "ZZZ_Layout_HelpAim_01", false},
        {"2PRIconAim", "ZZZ_Layout_HelpPoint", true},
        {"2PLTxtStickD", "ZZZ_Layout_HelpRePoint", false},
        {"2PLIconStickD", "ZZZ_Layout_HelpStickD", true},
        {"2PLTxtSR", "ZZZ_Layout_HelpShoot", false},
        {"2PLIconSR", "ZZZ_Layout_HelpSR", true},
        {"2PLTxtAim", "ZZZ_Layout_HelpAim_01", false},
        {"2PLIconAim", "ZZZ_Layout_HelpPoint", true},
        {"2PLTxtDRD", "ZZZ_Layout_HelpStop", false},
        {"2PLIconDRD", "ZZZ_Layout_HelpDRD", true},
        {"2PRTxtPM", "ZZZ_Layout_HelpPause", false},
        {"2PRIconPM", "ZZZ_Layout_HelpPlus", true},
        {"TxtNoti", "ZZZ_Layout_HelpTxtNoti", false},
    };
}  // namespace

HelpLayout::HelpLayout()
    : LayoutActor("HelpLayout", true),
      mActionGuide(nullptr),
      mBackButton(nullptr),
      mCurrentTab(0),
      mWasPointingPrev(false),
      mWasPointingNext(false) {}

bool HelpLayout::isAvailable() {
    return MR::isFileExist("/LayoutData/Help.arc", false) && MR::isFileExist("/LayoutData/ActionGuide.arc", false) &&
           MR::isFileExist("/LayoutData/ActionGuideItem.arc", false);
}

void HelpLayout::init(const TableIter& /*rIter*/) {
    initLayoutManager("Help", 1);
    MR::connectToSceneLayoutOnPause(this);

    mActionGuide = new ActionGuideLayout();
    mActionGuide->initWithoutIter();

    mBackButton = new BackButton("ヘルプの戻るボタン", false);
    mBackButton->initWithoutIter();
    MR::connectToSceneLayoutOnPause(mBackButton);
    if (mBackButton->mPaneCtrl != nullptr) {
        mBackButton->mPaneCtrl->mIsNebulaFocusable = false;
    }

    bindHelpTexts();

    initNerve(GET_NERVE(HelpLayout, HelpLayoutNrvAppear));
    kill();
}

void HelpLayout::bindHelpTexts() {
    Ui::Font* const pPictureFont = MR::getPictureFont();
    const bool hasSwitchIcons =
        pPictureFont != nullptr && pPictureFont->HasGlyph(u'0' + 62) && pPictureFont->HasGlyph(u'0' + 250);

    for (u32 i = 0; i < sizeof(cHelpPaneBindings) / sizeof(cHelpPaneBindings[0]); ++i) {
        const HelpPaneBinding& binding = cHelpPaneBindings[i];
        if (MR::getPane(this, binding.mPane) == nullptr) {
            continue;
        }
        TextRuns runs = TextRuns::none();
        if (!binding.mIsIcon || hasSwitchIcons) {
            runs = MR::getGameMessageDirect(binding.mKey);
        }
        if (runs.isNone()) {
            runs = SwitchMessages::findFallbackWithZzz(binding.mKey);
        }
        if (!runs.isNone()) {
            MR::setTextBoxMessageRecursive(this, binding.mPane, runs);
        }
    }
}

void HelpLayout::appear() {
    LayoutActor::appear();
    mWasPointingPrev = false;
    mWasPointingNext = false;
    bindHelpTexts();
    setTab(0);
    MR::startAnim(this, "Appear", 0);
    if (mBackButton != nullptr) {
        mBackButton->appear();
    }
    setNerve(GET_NERVE(HelpLayout, HelpLayoutNrvAppear));
}

void HelpLayout::kill() {
    if (mActionGuide != nullptr && !MR::isDead(mActionGuide)) {
        mActionGuide->kill();
    }
    if (mBackButton != nullptr && !MR::isDead(mBackButton)) {
        mBackButton->kill();
    }
    LayoutActor::kill();
}

void HelpLayout::setTab(s32 tabIndex) {
    mCurrentTab = wrapTabIndex(tabIndex);
    applyTab(mCurrentTab);
}

void HelpLayout::applyTab(s32 tabIndex) {
    for (s32 i = 0; i < cTabCount; ++i) {
        const char* pPane = tabPaneName(i);
        if (MR::getPane(this, pPane) != nullptr) {
            if (i == tabIndex) {
                MR::showPane(this, pPane);
            } else {
                MR::hidePane(this, pPane);
            }
        }
    }

    if (MR::getPane(this, "TxtTitle") != nullptr) {
        TextRuns title = MR::getGameMessageDirect(tabTitleKey(tabIndex));
        if (!title.isNone()) {
            MR::setTextBoxMessageRecursive(this, "TxtTitle", title);
        }
    }

    if (MR::getPane(this, "TxtPage") != nullptr) {
        MR::setTextBoxFormatRecursive(this, "TxtPage", u"%d/%d", tabIndex + 1, cTabCount);
    }

    calcAnim();

    if (mActionGuide != nullptr) {
        if (tabIndex == 2) {
            mActionGuide->syncToHelp(this);
            mActionGuide->appear();
        } else if (!MR::isDead(mActionGuide)) {
            mActionGuide->kill();
        }
    }
}

void HelpLayout::beginClose() {
    MR::startSystemSE("SE_SY_GALAXY_DECIDE_CANCEL");
    MR::startAnim(this, "End", 0);
    if (mBackButton != nullptr && !mBackButton->isHidden()) {
        mBackButton->disappear();
    }
    if (mActionGuide != nullptr && !MR::isDead(mActionGuide)) {
        mActionGuide->kill();
    }
    setNerve(GET_NERVE(HelpLayout, HelpLayoutNrvEnd));
}

void HelpLayout::exeAppear() {
    if (MR::isAnimStopped(this, 0)) {
        MR::startAnim(this, "Wait", 0);
        setNerve(GET_NERVE(HelpLayout, HelpLayoutNrvWait));
    }
}

void HelpLayout::exeWait() {
    if ((mBackButton != nullptr && mBackButton->mIsSelected) || MR::testSystemTriggerB() || MR::isPressedPause(0)) {
        beginClose();
        return;
    }

    const bool pointingPrev =
        MR::getPane(this, "ButtonArrow00") != nullptr && MR::isStarPointerPointingPane(this, "ButtonArrow00", PLAYER_1, true, nullptr);
    const bool pointingNext =
        MR::getPane(this, "ButtonArrow01") != nullptr && MR::isStarPointerPointingPane(this, "ButtonArrow01", PLAYER_1, true, nullptr);

    if (pointingPrev && !mWasPointingPrev) {
        MR::startSystemSE("SE_SY_BUTTON_CURSOR_ON");
        MR::startAnim(this, "PrevPageOver", 0);
    }
    if (pointingNext && !mWasPointingNext) {
        MR::startSystemSE("SE_SY_BUTTON_CURSOR_ON");
        MR::startAnim(this, "NextPageOver", 0);
    }
    mWasPointingPrev = pointingPrev;
    mWasPointingNext = pointingNext;

    const bool decide = MR::testSystemPadTriggerDecide() || MR::testSystemTriggerA();
    const bool goPrev = MR::isPressedLeft(PLAYER_1) || MR::isMoveStickPressedLeft(PLAYER_1) || (pointingPrev && decide);
    const bool goNext = MR::isPressedRight(PLAYER_1) || MR::isMoveStickPressedRight(PLAYER_1) || (pointingNext && decide);

    if (goPrev) {
        setTab(mCurrentTab - 1);
        MR::startSystemSE("SE_SY_SELECT_PAUSE_ITEM");
        MR::startAnim(this, "PrevPage", 0);
    } else if (goNext) {
        setTab(mCurrentTab + 1);
        MR::startSystemSE("SE_SY_SELECT_PAUSE_ITEM");
        MR::startAnim(this, "NextPage", 0);
    } else if (MR::isAnimStopped(this, 0)) {
        MR::startAnim(this, "Wait", 0);
    }
}

void HelpLayout::exeEnd() {
    const bool backDone = (mBackButton == nullptr) || mBackButton->isHidden() || MR::isGreaterStep(this, 20);
    if (MR::isAnimStopped(this, 0) && backDone) {
        kill();
    }
}
