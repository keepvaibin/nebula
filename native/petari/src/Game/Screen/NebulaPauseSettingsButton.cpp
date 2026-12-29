#include "Game/Screen/NebulaPauseSettingsButton.hpp"

#include "Game/Screen/ButtonPaneController.hpp"
#include "Game/Screen/LayoutManager.hpp"
#include "Game/Screen/NebulaUi.hpp"
#include "Game/System/NebulaText.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include <cstring>
#include <Game/Ui/Layout.hpp>
#include <Game/Ui/Pane.hpp>
#include "Game/System/LumaCore.hpp"

namespace {
    // The column between the menu's bands (their edges are at 77 and -123): its middle, a little above theirs for the
    // buttons' shadows, and the step from one button to the next.
    const f32 cColumnMiddle = -22.0f;
    const f32 cColumnStep = 64.0f;
    // A button is 77 high in the layout and grows by 15 % while it is pointed at: at this size three stay clear of each
    // other and of the bands.
    const f32 cScale = 0.68f;

    // The layout's two buttons, each so many steps above the column's middle.
    void placeInColumn(LayoutActor* pLayout, f32 upper, f32 lower) {
        Ui::Pane* pGroup = MR::getPane(pLayout, "BackButton");
        Ui::Pane* pUpper = MR::getPane(pLayout, "BackUp");
        Ui::Pane* pLower = MR::getPane(pLayout, "BackDown");
        if (pGroup == nullptr || pUpper == nullptr || pLower == nullptr) {
            return;
        }
        pGroup->mScale = Vec2f(cScale, cScale);
        pGroup->mTranslate.y = cColumnMiddle;
        pUpper->mTranslate.y = upper * cColumnStep / cScale;
        pLower->mTranslate.y = lower * cColumnStep / cScale;
    }
};  // namespace

NebulaPauseSettingsButton::NebulaPauseSettingsButton() : LayoutActor("NebulaPauseSettings", true), mButton(nullptr) {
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

    // The menu's lower button alone, in the middle of the column.
    Ui::Pane* pRoot = pManager->mLayout->mpRootPane;
    for (Ui::Pane* pChild : pRoot->GetChildList()) {
        pChild->SetVisible(MR::isEqualString(pChild->mName, "BackButton"));
    }
    MR::hidePane(this, "NBackUp");
    ::placeInColumn(this, 0.0f, 0.0f);
    MR::Text16 label;
    NebulaUi::getText(label, "SettingsTitle");
    MR::setTextBoxMessageRecursive(this, "NBackDown", label.c_str());

    mButton = new ButtonPaneController(this, "NBackDown", "BoxButton2", 0, true);
    mButton->mDisappearsAfterDecide = false;
    // PauseMenu::draw draws it with the menu's own layout: under the windows that open over the menu (its questions,
    // the save's) and under Luigi's letter, as the menu's own buttons are.
    MR::connectToSceneLayoutOnPauseMovementCalcAnim(this);
    kill();
}

void NebulaPauseSettingsButton::makeRoom(LayoutActor* pPauseMenu) {
    ::placeInColumn(pPauseMenu, 1.0f, -1.0f);
}

void NebulaPauseSettingsButton::control() {
    mButton->update();
    mButton->addStanding();
}

void NebulaPauseSettingsButton::show() {
    LayoutActor::appear();
    mButton->appear();
}

void NebulaPauseSettingsButton::hide() {
    if (!mButton->isHidden()) {
        mButton->disappear();
    }
}
