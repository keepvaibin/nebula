#include "Game/Screen/SoundtrackMenu.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Screen/BackButton.hpp"
#include "Game/Screen/ButtonPaneController.hpp"
#include "Game/Screen/LayoutCoreUtil.hpp"
#include "Game/Screen/SoundtrackTable.hpp"
#include "Game/Sound/OstStreamPlayer.hpp"
#include "Game/Ui/Pane.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/NerveUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/PlayerInputUtil.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/Util/StarPointerUtil.hpp"

namespace {
    const f32 cRowHeight = 25.0f;
    const f32 cDefaultContainerY = -25.0f;
    const f32 cDefaultScrollTrackHeight = 200.0f;
    const f32 cDefaultScrollBarHeight = 150.0f;

    NEW_NERVE(SoundtrackMenuNrvHidden, SoundtrackMenu, Hidden);
    NEW_NERVE(SoundtrackMenuNrvAppear, SoundtrackMenu, Appear);
    NEW_NERVE(SoundtrackMenuNrvWait, SoundtrackMenu, Wait);
    NEW_NERVE(SoundtrackMenuNrvEnd, SoundtrackMenu, End);
}  // namespace

namespace SoundtrackMenuSub {
    class ItemActor : public LayoutActor {
    public:
        explicit ItemActor(const char* pName)
            : LayoutActor(pName, true), mButtonCtrl(nullptr), mDisplayedTrack(-1), mIsPlayingVisual(false) {
            MR::connectToSceneLayoutDecoration(this);
        }

        virtual void init(const TableIter& /*rIter*/) override {
            initLayoutManager("SoundtrackItem", 2);
            mButtonCtrl = new ButtonPaneController(this, "SoundtrackItem", "BoxButton", 0, false);
            mButtonCtrl->mAppearAnimName = "buttonappear";
            mButtonCtrl->mWaitAnimName = "buttonwait";
            mButtonCtrl->mDecideAnimName = "buttondecide";
            mButtonCtrl->mPointingAnimName = "buttonselectin";
            mButtonCtrl->mNotPointingAnimName = "buttonselectout";
            mButtonCtrl->mDisappearAnimName = "buttonend";
            mButtonCtrl->mDisappearsAfterDecide = false;
            mButtonCtrl->mIsPointingExternal = true;
            mButtonCtrl->mIsNebulaFocusable = false;

            MR::createAndAddPaneCtrl(this, "PicSelected", 2);
            MR::hidePaneRecursive(this, "Decided");
            kill();
        }

        virtual void appear() override {
            mDisplayedTrack = -1;
            mIsPlayingVisual = false;
            LayoutActor::appear();
            mButtonCtrl->appear();
        }

        void disappear() {
            if (!MR::isDead(this)) {
                mButtonCtrl->disappear();
            }
        }

        virtual void control() override {
            if (mButtonCtrl->isDecidedWait()) {
                mButtonCtrl->forceToWait();
            }
            if (mButtonCtrl->isHidden() && !mButtonCtrl->isAppearing()) {
                kill();
            }
            mButtonCtrl->update();
        }

        void setTrack(s32 trackIndex, bool isPlaying) {
            if (trackIndex != mDisplayedTrack) {
                mDisplayedTrack = trackIndex;
                MR::setTextBoxFormatRecursive(this, "TxtNum", u"%02d", trackIndex + 1);
                char msgKey[48];
                if (SoundtrackTable::formatMessageKey(trackIndex, msgKey, sizeof(msgKey))) {
                    MR::setTextBoxLayoutMessageRecursive(this, "TxtName", msgKey);
                    MR::fitReplacedTextRecursive(this, "TxtName");
                }
            }
            if (isPlaying != mIsPlayingVisual) {
                mIsPlayingVisual = isPlaying;
                if (isPlaying) {
                    MR::showPaneRecursive(this, "Decided");
                    MR::startPaneAnim(this, "PicSelected", "buttonon", 1);
                } else {
                    MR::stopPaneAnim(this, "PicSelected", 1);
                    MR::hidePaneRecursive(this, "Decided");
                }
            }
        }

        bool updateInteraction(bool usePointer, bool isCursorRow, bool* pPointerHovered) {
            const bool pointerHit = mButtonCtrl->isPointingPaneDirect();
            if (pPointerHovered != nullptr) {
                *pPointerHovered = pointerHit;
            }
            const bool highlighted = usePointer ? pointerHit : isCursorRow;
            if (highlighted) {
                mButtonCtrl->onPointing();
                if (mButtonCtrl->isPointingTrigger()) {
                    MR::startSystemSE("SE_SY_BUTTON_CURSOR_ON");
                }
                if ((mButtonCtrl->isWait() || mButtonCtrl->isPointing()) && MR::testPointerMenuPadDecideTrigger()) {
                    mButtonCtrl->decide();
                    return true;
                }
            } else {
                mButtonCtrl->mIsPointing = false;
            }
            return false;
        }

    private:
        ButtonPaneController* mButtonCtrl;
        s32 mDisplayedTrack;
        bool mIsPlayingVisual;
    };
}  // namespace SoundtrackMenuSub

SoundtrackMenu::SoundtrackMenu(const char* pName)
    : LayoutActor(pName, true), mBackButton(nullptr), mItems{}, mTopIndex(0), mCursorIndex(0), mPlayingIndex(-1),
      mUsePointer(false), mFocusRepeat{} {
    MR::connectToSceneLayoutDecoration(this);
}

void SoundtrackMenu::init(const TableIter& /*rIter*/) {
    initLayoutManager("SoundtrackMenu", 1);
    initNerve(GET_NERVE_ANON(SoundtrackMenuNrvHidden));

    MR::setTextBoxLayoutMessageRecursive(this, "TxtTitle", "ZZZ_Layout_SoundtrackMenuTitle");
    MR::fitReplacedTextRecursive(this, "TxtTitle");

    mBackButton = new BackButton("BackButton", true);
    mBackButton->initWithoutIter();
    mBackButton->kill();

    for (s32 i = 0; i < cVisibleItemCount; ++i) {
        mItems[i] = new SoundtrackMenuSub::ItemActor("SoundtrackItem");
        mItems[i]->initWithoutIter();
    }

    kill();
}

void SoundtrackMenu::appear() {
    mTopIndex = 0;
    mCursorIndex = 0;
    mPlayingIndex = -1;
    mUsePointer = false;
    mFocusRepeat = NebulaMenuFocus::Repeat{};

    LayoutActor::appear();
    setNerve(GET_NERVE_ANON(SoundtrackMenuNrvAppear));

    mBackButton->appear();
    if (mBackButton->mPaneCtrl != nullptr) {
        mBackButton->mPaneCtrl->mIsNebulaFocusable = false;
    }

    for (s32 i = 0; i < cVisibleItemCount; ++i) {
        mItems[i]->appear();
    }
    syncItemPositions();
    syncItems();
    syncScrollbar();
}

void SoundtrackMenu::control() {
    OstStreamPlayer::updateFade();
    syncItemPositions();
}

void SoundtrackMenu::exeHidden() {
}

void SoundtrackMenu::exeAppear() {
    if (MR::isFirstStep(this)) {
        MR::startAnim(this, "appear", 0);
    }
    MR::setNerveAtAnimStopped(this, GET_NERVE_ANON(SoundtrackMenuNrvWait), 0);
}

void SoundtrackMenu::exeWait() {
    if (MR::isFirstStep(this)) {
        MR::startAnim(this, "wait", 0);
    }

    if (mPlayingIndex >= 0 && !OstStreamPlayer::isPlaying()) {
        startTrack(SoundtrackTable::nextTrackIndex(mPlayingIndex));
    }

    if (mBackButton->isSelected()) {
        closeMenu();
        return;
    }
    if (MR::isPressedFire(PLAYER_1)) {
        MR::startSystemSE("SE_SY_GALAXY_DECIDE_CANCEL");
        closeMenu();
        return;
    }

    const Vec2f* pDelta = MR::getStarPointerScreenDelta(0);
    if (pDelta != nullptr && (pDelta->x != 0.0f || pDelta->y != 0.0f)) {
        mUsePointer = true;
    }

    const NebulaMenuFocus::Direction dir = NebulaMenuFocus::readPress(&mFocusRepeat);
    if (dir == NebulaMenuFocus::Direction_Up) {
        mUsePointer = false;
        if (mCursorIndex > 0) {
            --mCursorIndex;
            if (mCursorIndex < mTopIndex) {
                mTopIndex = mCursorIndex;
            }
        }
    } else if (dir == NebulaMenuFocus::Direction_Down) {
        mUsePointer = false;
        if (mCursorIndex + 1 < SoundtrackTable::cTrackCount) {
            ++mCursorIndex;
            if (mCursorIndex >= mTopIndex + cVisibleItemCount) {
                mTopIndex = mCursorIndex - cVisibleItemCount + 1;
            }
        }
    } else if (dir == NebulaMenuFocus::Direction_Left) {
        mUsePointer = false;
        mCursorIndex -= cVisibleItemCount;
        if (mCursorIndex < 0) {
            mCursorIndex = 0;
        }
        if (mCursorIndex < mTopIndex) {
            mTopIndex = mCursorIndex;
        }
    } else if (dir == NebulaMenuFocus::Direction_Right) {
        mUsePointer = false;
        mCursorIndex += cVisibleItemCount;
        if (mCursorIndex >= SoundtrackTable::cTrackCount) {
            mCursorIndex = SoundtrackTable::cTrackCount - 1;
        }
        if (mCursorIndex >= mTopIndex + cVisibleItemCount) {
            mTopIndex = mCursorIndex - cVisibleItemCount + 1;
        }
    }

    const s32 maxTop = SoundtrackTable::cTrackCount - cVisibleItemCount;
    if (mTopIndex < 0) {
        mTopIndex = 0;
    } else if (mTopIndex > maxTop) {
        mTopIndex = maxTop;
    }

    syncItems();
    syncScrollbar();

    for (s32 i = 0; i < cVisibleItemCount; ++i) {
        const s32 trackIndex = mTopIndex + i;
        bool hovered = false;
        if (mItems[i]->updateInteraction(mUsePointer, mCursorIndex == trackIndex, &hovered)) {
            if (mUsePointer) {
                mCursorIndex = trackIndex;
            }
            toggleOrStartTrack(trackIndex);
            syncItems();
        } else if (mUsePointer && hovered) {
            mCursorIndex = trackIndex;
        }
    }
}

void SoundtrackMenu::exeEnd() {
    if (MR::isFirstStep(this)) {
        MR::startAnim(this, "end", 0);
    }
    if (MR::isAnimStopped(this, 0)) {
        mBackButton->kill();
        for (s32 i = 0; i < cVisibleItemCount; ++i) {
            mItems[i]->kill();
        }
        setNerve(GET_NERVE_ANON(SoundtrackMenuNrvHidden));
        kill();
    }
}

void SoundtrackMenu::startTrack(s32 index) {
    char virtualPath[96];
    if (!SoundtrackTable::formatVirtualPath(index, virtualPath, sizeof(virtualPath))) {
        mPlayingIndex = -1;
        return;
    }
    if (OstStreamPlayer::startStream(virtualPath, 1.0f, 0)) {
        mPlayingIndex = index;
    } else {
        mPlayingIndex = -1;
    }
}

void SoundtrackMenu::toggleOrStartTrack(s32 index) {
    if (mPlayingIndex == index && OstStreamPlayer::isPlaying()) {
        OstStreamPlayer::stopStream(SoundtrackTable::cToggleFadeFrames);
        mPlayingIndex = -1;
        MR::startSystemSE("SE_SY_GALAXY_DECIDE_CANCEL");
    } else {
        MR::startSystemSE("SE_SY_GALAXY_SELECTED");
        startTrack(index);
    }
}

void SoundtrackMenu::closeMenu() {
    OstStreamPlayer::stopStream(SoundtrackTable::cExitFadeFrames);
    mPlayingIndex = -1;
    mBackButton->disappear();
    for (s32 i = 0; i < cVisibleItemCount; ++i) {
        mItems[i]->disappear();
    }
    setNerve(GET_NERVE_ANON(SoundtrackMenuNrvEnd));
}

void SoundtrackMenu::syncItems() {
    for (s32 i = 0; i < cVisibleItemCount; ++i) {
        const s32 trackIndex = mTopIndex + i;
        mItems[i]->setTrack(trackIndex, mPlayingIndex == trackIndex);
    }
}

void SoundtrackMenu::syncScrollbar() {
    Ui::Pane* pTrack = MR::getPane(this, "Scrolltrack");
    Ui::Pane* pBar = MR::getPane(this, "Scrollbar");
    if (pBar == nullptr) {
        return;
    }
    const f32 trackH = pTrack != nullptr ? pTrack->mSize.height : cDefaultScrollTrackHeight;
    const f32 barH = pBar->mSize.height > 0.0f ? pBar->mSize.height : cDefaultScrollBarHeight;
    const f32 travel = trackH > barH ? (trackH - barH) : 0.0f;
    const s32 maxTop = SoundtrackTable::cTrackCount - cVisibleItemCount;
    const f32 ratio = maxTop > 0 ? (static_cast< f32 >(mTopIndex) / static_cast< f32 >(maxTop)) : 0.0f;
    pBar->mTranslate.y = travel * (0.5f - ratio);
}

void SoundtrackMenu::syncItemPositions() {
    f32 canvasX = 0.0f;
    f32 canvasY = cDefaultContainerY;
    if (const Ui::Pane* pContainer = MR::getPane(this, "ItemContainer")) {
        canvasX = pContainer->mGlbMtx.mMtx[0][3];
        canvasY = pContainer->mGlbMtx.mMtx[1][3];
    }
    for (s32 i = 0; i < cVisibleItemCount; ++i) {
        const f32 yOffset = (3.5f - static_cast< f32 >(i)) * cRowHeight;
        Vec2f screenPos;
        MR::convertLayoutPosToScreenPos(&screenPos, Vec2f(canvasX, canvasY + yOffset));
        mItems[i]->setTrans(screenPos);
    }
}
