#include "Game/Screen/ActionGuideLayout.hpp"
#include "Game/System/Language.hpp"
#include "Game/Ui/Pane.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/PlayerInputUtil.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/Util/StarPointerUtil.hpp"
#include <nebula_format.h>

namespace {
    const s32 cHoldRepeatDelay = 12;
    const s32 cHoldRepeatStep = 5;
    const f32 cDefaultContainerHeight = 277.0f;
};  // namespace

ActionGuideItem::ActionGuideItem() : LayoutActor("ActionGuideItem", true), mEntryIndex(1) {}

void ActionGuideItem::init(const TableIter& /*rIter*/) {
    initLayoutManager("ActionGuideItem", 1);
    MR::connectToSceneLayoutOnPause(this);
    MR::hidePane(this, "LineSelected");
    refreshText();
    kill();
}

void ActionGuideItem::appear() {
    LayoutActor::appear();
    MR::hidePane(this, "LineSelected");
    MR::startAnim(this, "ButtonWait", 0);
    refreshText();
}

void ActionGuideItem::control() {
    if (MR::isStarPointerPointingPane(this, "BoxButton", PLAYER_1, true, nullptr)) {
        MR::showPane(this, "LineSelected");
    } else {
        MR::hidePane(this, "LineSelected");
    }
}

void ActionGuideItem::setEntryIndex(s32 entryIndex) {
    mEntryIndex = entryIndex;
    refreshText();
}

void ActionGuideItem::refreshText() {
    if (getLayoutManager() == nullptr) {
        return;
    }

    const char* pLang = MR::getCurrentLanguagePrefix();
    const char* pActionPane = ActionGuideLayout::selectActionPane(pLang);
    const char* pInstructionPane = ActionGuideLayout::selectInstructionPane(pLang);

    char actionKey[64];
    ActionGuideLayout::formatActionKey(actionKey, sizeof(actionKey), mEntryIndex);
    TextRuns actionText = MR::getGameMessageDirect(actionKey);
    if (!actionText.isNone() && MR::getPane(this, pActionPane) != nullptr) {
        MR::setTextBoxMessageRecursive(this, pActionPane, actionText);
    }

    char instructionKey[64];
    ActionGuideLayout::formatInstructionKey(instructionKey, sizeof(instructionKey), mEntryIndex);
    TextRuns instructionText = MR::getGameMessageDirect(instructionKey);
    if (!instructionText.isNone() && MR::getPane(this, pInstructionPane) != nullptr) {
        MR::setTextBoxMessageRecursive(this, pInstructionPane, instructionText);
    }
}

ActionGuideLayout::ActionGuideLayout()
    : LayoutActor("ActionGuideLayout", true), mHelpLayout(nullptr), mScrollOffset(0), mHoldRepeatTimer(0) {
    for (s32 i = 0; i < cVisibleRowCount; ++i) {
        mItems[i] = nullptr;
    }
}

void ActionGuideLayout::init(const TableIter& /*rIter*/) {
    for (s32 i = 0; i < cVisibleRowCount; ++i) {
        mItems[i] = new ActionGuideItem();
        mItems[i]->initWithoutIter();
    }
    MR::connectToSceneLayoutOnPauseMovementCalcAnim(this);
    kill();
}

void ActionGuideLayout::syncToHelp(LayoutActor* pHelpLayout) {
    if (pHelpLayout == nullptr) {
        return;
    }
    mHelpLayout = pHelpLayout;

    Ui::Pane* const pContainer = MR::getPane(pHelpLayout, "ItemContainer");
    const f32 containerHeight = pContainer != nullptr ? pContainer->mSize.height : cDefaultContainerHeight;

    bool updatedAnySlot = false;
    for (s32 i = 0; i < cVisibleRowCount; ++i) {
        char paneName[32];
        nebula_snprintf(paneName, sizeof(paneName), "ActionGuideIte%02d", i);
        Ui::Pane* const pSlot = MR::getPane(pHelpLayout, paneName);
        if (pSlot != nullptr) {
            pSlot->mTranslate.x = 0.0f;
            pSlot->mTranslate.y = rowOffsetY(i, containerHeight);
            pSlot->mTranslate.z = 0.0f;
            updatedAnySlot = true;
        }
    }

    if (updatedAnySlot) {
        pHelpLayout->calcAnim();
    }

    for (s32 i = 0; i < cVisibleRowCount; ++i) {
        if (mItems[i] == nullptr) {
            continue;
        }
        char paneName[32];
        nebula_snprintf(paneName, sizeof(paneName), "ActionGuideIte%02d", i);
        if (MR::getPane(pHelpLayout, paneName) != nullptr) {
            MR::setLayoutPosAtPaneTrans(mItems[i], pHelpLayout, paneName);
        } else if (pContainer != nullptr) {
            Vec2f containerPos;
            MR::copyPaneTrans(&containerPos, pHelpLayout, "ItemContainer");
            mItems[i]->setTrans(Vec2f(containerPos.x, containerPos.y + rowOffsetY(i, containerHeight)));
        }
    }
}

void ActionGuideLayout::appear() {
    LayoutActor::appear();
    mScrollOffset = 0;
    mHoldRepeatTimer = 0;
    for (s32 i = 0; i < cVisibleRowCount; ++i) {
        if (mItems[i] != nullptr) {
            mItems[i]->appear();
        }
    }
    refreshRows();
    if (mHelpLayout != nullptr) {
        syncToHelp(mHelpLayout);
    }
}

void ActionGuideLayout::kill() {
    LayoutActor::kill();
    for (s32 i = 0; i < cVisibleRowCount; ++i) {
        if (mItems[i] != nullptr && !MR::isDead(mItems[i])) {
            mItems[i]->kill();
        }
    }
}

void ActionGuideLayout::control() {
    if (mHelpLayout != nullptr) {
        syncToHelp(mHelpLayout);
    }

    s32 delta = 0;
    if (MR::isPressedUp(PLAYER_1) || MR::isMoveStickPressedUp(PLAYER_1)) {
        delta = -1;
        mHoldRepeatTimer = cHoldRepeatDelay;
    } else if (MR::isPressedDown(PLAYER_1) || MR::isMoveStickPressedDown(PLAYER_1)) {
        delta = 1;
        mHoldRepeatTimer = cHoldRepeatDelay;
    } else if (MR::isHeldUp(PLAYER_1) || MR::getMoveStickY(PLAYER_1) > 0.5f) {
        if (mHoldRepeatTimer > 0) {
            --mHoldRepeatTimer;
        } else {
            delta = -1;
            mHoldRepeatTimer = cHoldRepeatStep;
        }
    } else if (MR::isHeldDown(PLAYER_1) || MR::getMoveStickY(PLAYER_1) < -0.5f) {
        if (mHoldRepeatTimer > 0) {
            --mHoldRepeatTimer;
        } else {
            delta = 1;
            mHoldRepeatTimer = cHoldRepeatStep;
        }
    } else {
        mHoldRepeatTimer = 0;
    }

    if (delta != 0) {
        const s32 prev = mScrollOffset;
        setScrollOffset(mScrollOffset + delta);
        if (mScrollOffset != prev) {
            MR::startSystemSE("SE_SY_SELECT_PAUSE_ITEM");
        }
    }
}

void ActionGuideLayout::setScrollOffset(s32 offset) {
    const s32 clamped = clampScrollOffset(offset);
    if (clamped != mScrollOffset) {
        mScrollOffset = clamped;
        refreshRows();
    }
}

void ActionGuideLayout::refreshRows() {
    for (s32 i = 0; i < cVisibleRowCount; ++i) {
        if (mItems[i] != nullptr) {
            mItems[i]->setEntryIndex(mScrollOffset + i + 1);
        }
    }
}
