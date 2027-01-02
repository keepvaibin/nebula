#include "Game/Screen/NebulaPauseSettingsButton.hpp"
#include "Game/Screen/ButtonPaneController.hpp"
#include "Game/Screen/HelpLayout.hpp"
#include "Game/Screen/LayoutManager.hpp"
#include "Game/Screen/NebulaUi.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/Ui/Pane.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include <cstring>

namespace {
    // The layout's two buttons, each so many steps above the column's middle.
    void placeInColumn(LayoutActor* pLayout, const NebulaPauseSettingsButton::ColumnGeometry& geom) {
        Ui::Pane* pGroup = MR::getPane(pLayout, "BackButton");
        Ui::Pane* pUpper = MR::getPane(pLayout, "BackUp");
        Ui::Pane* pLower = MR::getPane(pLayout, "BackDown");
        if (pGroup == nullptr || pUpper == nullptr || pLower == nullptr) {
            return;
        }
        pGroup->mScale = Vec2f(geom.scale, geom.scale);
        pGroup->mTranslate.y = geom.middle;
        pUpper->mTranslate.y = geom.upperSteps * geom.step / geom.scale;
        pLower->mTranslate.y = geom.lowerSteps * geom.step / geom.scale;
    }
};  // namespace

NebulaPauseSettingsButton::NebulaPauseSettingsButton()
    : LayoutActor("NebulaPauseSettings", true), mButton(nullptr), mHelpButton(nullptr) {
    lumacore::setClass(this, lumacore::kClassId< NebulaPauseSettingsButton >);
}

void NebulaPauseSettingsButton::init(const TableIter& /*rIter*/) {
    initLayoutManager("PauseMenu", 1);

    // Its own name for the canvas rules (LayoutAspect): it stays in the middle at every width.
    LayoutManager* pManager = getLayoutManager();
    static const char cLayoutName[] = "NebulaPauseSettings";
    delete[] pManager->mLayoutName;
    pManager->mLayoutName = new char[sizeof(cLayoutName)];
    memcpy(pManager->mLayoutName, cLayoutName, sizeof(cLayoutName));

    const bool hasHelp = HelpLayout::isAvailable();

    // Show BackButton subtree; hide NBackUp only in 3-button mode (4-button mode uses NBackUp=Settings, NBackDown=Help).
    Ui::Pane* pRoot = pManager->mLayout->mpRootPane;
    for (Ui::Pane* pChild : pRoot->GetChildList()) {
        pChild->SetVisible(MR::isEqualString(pChild->mName, "BackButton"));
    }

    ::placeInColumn(this, columnGeometry(hasHelp, false));

    MR::Text16 settingsLabel;
    NebulaUi::getText(settingsLabel, "SettingsTitle");

    if (hasHelp) {
        MR::setTextBoxMessageRecursive(this, "NBackUp", settingsLabel.c_str());
        mButton = new ButtonPaneController(this, "NBackUp", "BoxButton1", 0, true);
        mButton->mDisappearsAfterDecide = false;

        TextRuns helpLabel = MR::getGameMessageDirect("ZZZ_Layout_ButtonSetting_Help");
        if (!helpLabel.isNone()) {
            MR::setTextBoxMessageRecursive(this, "NBackDown", helpLabel);
        }
        mHelpButton = new ButtonPaneController(this, "NBackDown", "BoxButton2", 0, true);
        mHelpButton->mDisappearsAfterDecide = false;
    } else {
        MR::hidePane(this, "NBackUp");
        MR::setTextBoxMessageRecursive(this, "NBackDown", settingsLabel.c_str());
        mButton = new ButtonPaneController(this, "NBackDown", "BoxButton2", 0, true);
        mButton->mDisappearsAfterDecide = false;
    }

    // PauseMenu::draw draws it with the menu's own layout: under the windows that open over the menu (its questions,
    // the save's) and under Luigi's letter, as the menu's own buttons are.
    MR::connectToSceneLayoutOnPauseMovementCalcAnim(this);
    kill();
}

void NebulaPauseSettingsButton::makeRoom(LayoutActor* pPauseMenu) {
    ::placeInColumn(pPauseMenu, columnGeometry(HelpLayout::isAvailable(), true));
}

void NebulaPauseSettingsButton::control() {
    mButton->update();
    mButton->addStanding();
    if (mHelpButton != nullptr) {
        mHelpButton->update();
        mHelpButton->addStanding();
    }
}

void NebulaPauseSettingsButton::show() {
    LayoutActor::appear();
    mButton->appear();
    if (mHelpButton != nullptr) {
        mHelpButton->appear();
    }
}

void NebulaPauseSettingsButton::hide() {
    if (!mButton->isHidden()) {
        mButton->disappear();
    }
    if (mHelpButton != nullptr && !mHelpButton->isHidden()) {
        mHelpButton->disappear();
    }
}
