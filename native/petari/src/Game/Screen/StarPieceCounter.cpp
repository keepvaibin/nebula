#include "Game/Screen/StarPieceCounter.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Screen/CountUpPaneRumbler.hpp"
#include "Game/Screen/CounterLayoutAppearer.hpp"
#include "Game/Screen/CounterLayoutController.hpp"
#include "Game/Screen/ScreenCounts.hpp"
#include "Game/Util/EventUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/StarPointerUtil.hpp"
#include "Game/System/LumaCore.hpp"

namespace {
    const f32 cAppearOffsetCenterY = 30.0f;
    const f32 cAppearOffsetRightX = 50.0f;
    const s32 cInvalidCountUpInterval = 3;
    const s32 cHideFrameMin = 3;
    const s32 cDecCounterValueFast = 10;
    const f32 cBaseOffsetEatTicoY = -120.0f;
    const f32 cBaseOffsetTicoFatY = -94.0f;
    const s32 cHideFrameMinTicoEat = 20;
    // The counter's places by the number's width, one digit first: the centre's and the corner's.
    const char* const cCenterPositionNames[] = {"TPosition0001", "TPosition0010", "TPosition0100", "TPosition1000"};
    const char* const cCornerPositionNames[] = {"Position001", "Position010", "Position100"};

    // The counter's place for a number `digits` wide: the layout's pane for that width; past its widest, the widest
    // moved on a digit's step (the two widest panes' difference) for each digit more (P-208).
    void copyCounterPosition(Vec2f* pPos, const LayoutActor* pActor, const char* const* pNames, s32 nameNum, s32 digits) {
        if (digits <= nameNum) {
            MR::copyPaneTrans(pPos, pActor, pNames[digits - 1]);
            return;
        }
        Vec2f widest;
        Vec2f next;
        MR::copyPaneTrans(&widest, pActor, pNames[nameNum - 1]);
        MR::copyPaneTrans(&next, pActor, pNames[nameNum - 2]);
        pPos->x = ScreenCounts::pastWidest(widest.x, next.x, digits - nameNum);
        pPos->y = ScreenCounts::pastWidest(widest.y, next.y, digits - nameNum);
    }
};  // namespace

namespace NrvStarPieceCounter {
    NEW_NERVE(StarPieceCounterNrvHide, StarPieceCounter, Hide);
    NEW_NERVE(StarPieceCounterNrvAppear, StarPieceCounter, Appear);
    NEW_NERVE(StarPieceCounterNrvWait, StarPieceCounter, Wait);
    NEW_NERVE(StarPieceCounterNrvDisappear, StarPieceCounter, Disappear);
};  // namespace NrvStarPieceCounter

StarPieceCounter::StarPieceCounter(const char* pName)
    : LayoutActor(pName, true), mStarPieceNum(0), mStarPieceDisplayNum(0), mInvalidCountUpFrame(0), mLayoutAppearer(nullptr), mPaneRumbler(nullptr),
      mFollowPos(0.0f, 0.0f), mForcedAppear(0), mMode(0) {
    lumacore::setClass(this, lumacore::kClassId< StarPieceCounter >);
}

void StarPieceCounter::init(const TableIter& /*rIter*/) {
    initLayoutManager("StarPieceCounter", 3);
    MR::createAndAddPaneCtrl(this, "TSPieceCounter", 1);
    MR::setFollowPos(&mFollowPos, this, "TSPieceCounter");

    mPaneRumbler = new CountUpPaneRumbler(this, "TCounter");
    mLayoutAppearer = new CounterLayoutAppearer(this, Vec2f(0.0f, 30.0f));

    if (!MR::isStageAstroLocation()) {
        MR::createAndAddPaneCtrl(this, "StarPieceCounter", 1);
        MR::setFollowPos(&mFollowPos, this, "StarPieceCounter");
        mPaneRumbler->connectPane(this, "Counter");
    }

    initEffectKeeper(0, nullptr, nullptr);

    mStarPieceNum = MR::getStarPieceNum();
    mStarPieceDisplayNum = mStarPieceNum;

    initNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvHide));
    MR::connectToSceneLayout(this);
    appear();
}

void StarPieceCounter::appear() {
    mLayoutAppearer->reset();
    mPaneRumbler->reset();

    mInvalidCountUpFrame = 0;
    mForcedAppear = 0;

    MR::hideLayout(this);
    forceSync();
    setNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvHide));
    LayoutActor::appear();
    MR::requestMovementOn(this);
}

void StarPieceCounter::forceAppear(bool param1) {
    if (param1 || !isWait()) {
        appear();
        setNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvAppear));
    }

    s32 v5 = 1;

    if (param1) {
        v5 = 2;
    }

    mForcedAppear = v5;
}

void StarPieceCounter::disappear(bool param1) {
    if (param1 || !isValidAppearSituation()) {
        setNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvDisappear));
    }

    if (!param1) {
        mForcedAppear = 0;
    }
}

bool StarPieceCounter::isWait() const {
    return !MR::isDead(this) && isNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvWait));
}

void StarPieceCounter::forceSync() {
    mInvalidCountUpFrame = 0;
    mStarPieceNum = MR::getStarPieceNum();
    mStarPieceDisplayNum = mStarPieceNum;
}

bool StarPieceCounter::tryOnModeTicoEat(bool param1) {
    int mode = 1;

    if (param1) {
        mode = 2;
    }

    return tryChangeModeTicoEat(mode);
}

bool StarPieceCounter::tryOffModeTicoEat() {
    return tryChangeModeTicoEat(0);
}

void StarPieceCounter::control() {
    updateCounter();
    mLayoutAppearer->update();
    mPaneRumbler->update();
}

void StarPieceCounter::updateCounter() {
    mStarPieceNum = MR::getStarPieceNum();

    updateCounterValue();

    const s32 digits = ScreenCounts::countDigits(mStarPieceDisplayNum);
    if (isDispCenter()) {
        MR::setTextBoxNumberRecursive(this, "TCounter", mStarPieceDisplayNum);
        copyCounterPosition(&mFollowPos, this, ::cCenterPositionNames, ARRAY_SIZE(::cCenterPositionNames), digits);
    } else {
        MR::setTextBoxNumberRecursive(this, "Counter", mStarPieceDisplayNum);
        copyCounterPosition(&mFollowPos, this, ::cCornerPositionNames, ARRAY_SIZE(::cCornerPositionNames), digits);
    }
}

void StarPieceCounter::updateCounterValue() {
    if (isNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvDisappear))) {
        return;
    }

    if (mInvalidCountUpFrame > 0) {
        mInvalidCountUpFrame--;
    } else if (mStarPieceDisplayNum != mStarPieceNum) {
        if (isNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvWait))) {
            if (mStarPieceDisplayNum < mStarPieceNum) {
                mStarPieceDisplayNum++;

                MR::startAnim(this, "Flash", 0);
                MR::emitEffect(this, MR::isStageAstroLocation() ? "TStarPieceCounterLight" : "StarPieceCounterLight");
            } else if (mMode == 1) {
                if (mStarPieceDisplayNum - mStarPieceNum > 10) {
                    mStarPieceDisplayNum -= ::cDecCounterValueFast;
                } else {
                    mStarPieceDisplayNum = mStarPieceNum;
                }
            } else {
                mStarPieceDisplayNum--;
            }

            mInvalidCountUpFrame = ::cInvalidCountUpInterval;

            mPaneRumbler->start();
        }

        if (!isNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvAppear))) {
            if (!isNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvWait))) {
                setNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvAppear));
            } else {
                setNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvWait));
            }
        }
    }
}

bool StarPieceCounter::isValidAppearSituation() const {
    if (mMode != 0) {
        return !MR::isExistStarPointerGuidanceFrame1P();
    }

    return MR::isStarPointerInScreenAnyPort(0) && !CounterLayoutController::isInvalidSystemStateShowCounter();
}

bool StarPieceCounter::isDispCenter() const {
    return MR::isStageAstroLocation() || mMode != 0 || mForcedAppear == 2;
}

bool StarPieceCounter::tryChangeModeTicoEat(int mode) {
    if (isNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvAppear)) || isNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvDisappear))) {
        return false;
    }

    if (isNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvWait))) {
        setNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvDisappear));

        return false;
    }

    if (isNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvHide))) {
        setNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvHide));
    }

    forceSync();

    mMode = mode;

    return true;
}

void StarPieceCounter::exeHide() {
    if (MR::isFirstStep(this)) {
        mInvalidCountUpFrame = 0;

        MR::hideLayout(this);
    }

    s32 step = mMode != 0 ? ::cHideFrameMinTicoEat : ::cHideFrameMin;

    if (MR::isGreaterStep(this, step) && isValidAppearSituation()) {
        setNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvAppear));
    }
}

void StarPieceCounter::exeAppear() {
    if (MR::isFirstStep(this)) {
        MR::showLayout(this);
        MR::startAnim(this, "Wait", 1);

        if (isDispCenter()) {
            MR::showPaneRecursive(this, "TSPieceCounter");
            MR::hidePaneRecursive(this, "StarPieceCounter");
            mLayoutAppearer->setAppearOffset(Vec2f(0.0f, ::cAppearOffsetCenterY));

            if (MR::isStageAstroLocation()) {
                MR::showPaneRecursive(this, "PicTStarPiece");
                MR::hidePaneRecursive(this, "PicNStarPiece");
            } else {
                MR::showPaneRecursive(this, "PicNStarPiece");
                MR::hidePaneRecursive(this, "PicTStarPiece");
            }
        } else {
            MR::showPaneRecursive(this, "StarPieceCounter");
            MR::hidePaneRecursive(this, "TSPieceCounter");
            mLayoutAppearer->setAppearOffset(Vec2f(::cAppearOffsetRightX, 0.0f));
        }

        f32 y = 0.0f;

        if (mMode != 0) {
            y = ::cBaseOffsetTicoFatY;
        } else if (mForcedAppear == 2) {
            y = ::cBaseOffsetEatTicoY;
        }

        mLayoutAppearer->appear(Vec2f(0.0f, y));
    }

    if (mLayoutAppearer->isAppeared()) {
        setNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvWait));
    }
}

void StarPieceCounter::exeWait() {
    if (isValidAppearSituation()) {
        return;
    }

    if (mMode != 0 || (mForcedAppear == 0 && mStarPieceDisplayNum == mStarPieceNum && CounterLayoutController::isWaitToDisappearCounter(this))) {
        setNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvDisappear));
    }
}

void StarPieceCounter::exeDisappear() {
    if (MR::isFirstStep(this)) {
        mLayoutAppearer->disappear();
    }

    if (mLayoutAppearer->isDisappeared()) {
        if (mForcedAppear == 2) {
            mForcedAppear = 0;
        }

        setNerve(GET_NERVE(StarPieceCounter, StarPieceCounterNrvHide));
    }
}
