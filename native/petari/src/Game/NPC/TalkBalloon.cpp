#include "Game/NPC/TalkBalloon.hpp"
#include <nebula_game_api.h>
#include "Game/AudioLib/AudSystemVolumeController.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/NPC/DialogueFit.hpp"
#include "Game/NPC/SpeakerName.hpp"
#include "Game/NPC/TalkMessageCtrl.hpp"
#include "Game/NPC/TalkMessageInfo.hpp"
#include "Game/NPC/TalkNodeCtrl.hpp"
#include "Game/NPC/TalkState.hpp"
#include "Game/NPC/TalkTextFormer.hpp"
#include "Game/Screen/IconAButton.hpp"
#include "Game/Util/Array.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/DemoUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/SoundUtil.hpp"
#include <nebula_geometry.hpp>

#include "Game/System/NebulaFrameClock.hpp"
#include "Game/System/NebulaMods.hpp"
#include "Game/System/PlayOptions.hpp"
#include "Game/Screen/HudFrame.hpp"
#include "Game/Screen/LayoutCoreUtil.hpp"
#include "Game/Screen/LayoutManager.hpp"
#include "Game/Ui/DrawInfo.hpp"
#include "Game/Ui/Pane.hpp"
#include "Game/System/LumaCore.hpp"

namespace NrvTalkBalloonShort {
    NEW_NERVE(TalkBalloonShortNrvOpen, TalkBalloonShort, Open);
    NEW_NERVE(TalkBalloonShortNrvTalk, TalkBalloonShort, Talk);
    NEW_NERVE(TalkBalloonShortNrvClose, TalkBalloonShort, Close);
};  // namespace NrvTalkBalloonShort

namespace NrvTalkBalloonEvent {
    NEW_NERVE(TalkBalloonEventNrvWait, TalkBalloonEvent, Wait);
    NEW_NERVE(TalkBalloonEventNrvOpen, TalkBalloonEvent, Open);
    NEW_NERVE(TalkBalloonEventNrvTalk, TalkBalloonEvent, Talk);
    NEW_NERVE(TalkBalloonEventNrvClose, TalkBalloonEvent, Close);
};  // namespace NrvTalkBalloonEvent

TalkBalloon::TalkBalloon(const char* pName) : LayoutActor(pName, true), mMessageCtrl(), mTextFormer(), mHasBeak(), mIsBeakMoving() {
    lumacore::setClass(this, lumacore::kClassId< TalkBalloon >);
}

void TalkBalloon::create(const char* pLayoutName, bool hasBeak, bool isTalkLayout) {
    mHasBeak = hasBeak;

    if (isTalkLayout) {
        MR::connectToSceneTalkLayout(this);
    } else {
        MR::connectToSceneLayout(this);
    }

    if (pLayoutName != nullptr) {
        initLayoutManager(pLayoutName, 2);

        if (mHasBeak) {
            MR::createAndAddPaneCtrl(this, "Balloon", 1);
        }

        mTextFormer = new TalkTextFormer(this, "Text00");
        MR::hideScreen(this);
    }
}

void TalkBalloon::nameSpeaker(const TalkMessageCtrl* pCtrl, bool ownLine) {
    const char* const pId = pCtrl->mNodeCtrl != nullptr ? SpeakerName::textId(pCtrl->mNodeCtrl->mFlowName) : nullptr;
    mTextFormer->setSpeaker(pId, ownLine ? TalkTextFormer::SpeakerPlace_Line : TalkTextFormer::SpeakerPlace_Inline);
}

void TalkBalloon::init(const TableIter& rIter) {
    kill();
}

void TalkBalloon::kill() {
    LayoutActor::kill();
    mMessageCtrl = nullptr;
}

void TalkBalloon::open(TalkMessageCtrl* pCtrl) {
    mMessageCtrl = pCtrl;
    MR::startAnim(this, "Appear", 0);
    if (mHasBeak) {
        MR::startPaneAnim(this, "Balloon", "Beak", 0);
    }
}

void TalkBalloon::close() {
    MR::startAnim(this, "End", 0);
}

namespace {
    f32 smaller(f32 a, f32 b) {
        return b >= a ? a : b;
    }

    f32 larger(f32 a, f32 b) {
        return b >= a ? b : a;
    }

    // Short balloons made at the start, reused in turn; more when every one shows.
    const s32 sBalloonShortNum = 4;

    TalkBalloonShort* makeBalloonShort() {
        TalkBalloonShort* pBalloon = new TalkBalloonShort("会話吹き出し[簡易会話]");
        pBalloon->initWithoutIter();
        pBalloon->kill();
        return pBalloon;
    }
}  // namespace

void TalkBalloon::updateBalloon() {
    mMessageCtrl->updateBalloonPos();
    if (mHasBeak) {
        Vec2f paneTrans;
        MR::copyPaneTrans(&paneTrans, this, "PicBeak");

        Vec2f v2(mMessageCtrl->mBalloonPos.x - paneTrans.x, mMessageCtrl->mBalloonPos.y - paneTrans.y);
        Vec2f v3(0.0f, 1.0f);

        MR::normalizeOrZero(&v2);

        f32 cosine = MR::acos(v2.x * v3.x + v2.y * v3.y) * _180_PI;

        f32 paneAnimFrameMax = MR::getPaneAnimFrameMax(this, "Balloon", 0);
        f32 paneAnimFrame = MR::getPaneAnimFrame(this, "Balloon", 0);

        if (v2.x * v3.y - v2.y * v3.x > 0.0f) {
            f32 halfMax = paneAnimFrameMax;
            halfMax *= 0.5f;
            paneAnimFrameMax = smaller(paneAnimFrameMax, halfMax + cosine);
        } else {
            f32 half = 0.5f;
            paneAnimFrameMax = larger(0.0f, paneAnimFrameMax * half - cosine);
        }

        if (!mIsBeakMoving) {
            if (MR::fabs(paneAnimFrame - paneAnimFrameMax) < 10.0f) {
                return;
            }

            mIsBeakMoving = true;
        }

        if (paneAnimFrame > paneAnimFrameMax) {
            paneAnimFrameMax += 1.0f;
        } else {
            paneAnimFrameMax -= 1.0f;
        }

        if (MR::abs(paneAnimFrame - paneAnimFrameMax) < 2.0f) {
            mIsBeakMoving = false;
        }

        MR::setPaneAnimFrameAndStop(this, "Balloon", paneAnimFrameMax, 0);
    }
}

void TalkBalloon::updateTalking() {
    updateBalloon();
    mTextFormer->updateTalkingAtTextSpeed();
}

bool TalkBalloon::isTextAppearedAll() {
    return mTextFormer->isTextAppearedAll();
}

bool TalkBalloon::turnPage() {
    return false;
}

bool TalkBalloon::hasNextPage() {
    return mTextFormer->hasNextPage();
}

void TalkBalloon::skipMessage() {
}

void TalkBalloon::pauseOff() {
    MR::requestMovementOn(this);
}

TalkBalloonShort::TalkBalloonShort(const char* pName) : TalkBalloon(pName), mInterval(), mBodyPlaces(), mBodyPlacesRead(false) {
    lumacore::setClass(this, lumacore::kClassId< TalkBalloonShort >);
    initNerve(GET_NERVE(TalkBalloonShort, TalkBalloonShortNrvOpen));
}

void TalkBalloonShort::init(const TableIter& rIter) {
    TalkBalloon::create("TalkBalloonStretch", true, false);
}

void TalkBalloonShort::open(TalkMessageCtrl* pCtrl) {
    TalkBalloon::open(pCtrl);
    MR::showScreen(this);
    LayoutActor::appear();
    TalkTextFormer* tempFormer = mTextFormer;

    const TextRuns message = TalkFunction::isComposeTalk(pCtrl) ? TalkFunction::getSubMessage(pCtrl) : TalkFunction::getMessage(pCtrl);

    nameSpeaker(pCtrl, false);
    tempFormer->formMessage(message, TalkTextForm_Talk);
    tempFormer->setArg(pCtrl->mTagArg, 0);

    s32 numLine = MR::countMessageLine(message);

    switch (numLine) {
    case 1:
        MR::startAnim(this, "OneLine", 1);
        break;

    case 2:
        MR::startAnim(this, "TwoLine", 1);
        break;

    default:
        MR::startAnim(this, "TwoLine", 1);
        break;
    }

    MR::setAnimFrameAndStopAdjustTextWidth(this, "TxtText", 1);
    LayoutActor::setNerve(GET_NERVE(TalkBalloonShort, TalkBalloonShortNrvOpen));
}

void TalkBalloonShort::close() {
    TalkBalloon::close();
    setNerve(GET_NERVE(TalkBalloonShort, TalkBalloonShortNrvClose));
}

void TalkBalloonShort::updateBalloon() {
    TalkBalloon::updateBalloon();
    if (mMessageCtrl->mBalloonPos.z > 0.0f) {
        MR::hideScreen(this);
    } else {
        MR::showScreen(this);
    }

    setTrans(Vec2f(mMessageCtrl->mBalloonPos.x, mMessageCtrl->mBalloonPos.y));
    scaleBalloon();
    keepHeightOnScreen();
    keepBodyOnScreen();
}

namespace {
    // A short balloon's body (its window and the window's shadow) and its text (and the text's shadow), as the
    // balloon layouts name them (TalkBalloonStretch, TalkBalloonLetter).
    const char* const cBodyPanes[] = {"WinBalloon", "ShaBalloon", "TxtText", "ShaText"};
    const s32 cBodyWindows = 2;

    // A pane's place along one axis of its layout's root pane (0 across, 1 up) and the scale its parents give it.
    void placeInRoot(const Ui::Pane* pPane, const Ui::Pane* pRoot, f32* pPlace, f32* pParentScale, u32 axis = 0) {
        const auto at = [axis](const auto& rVec) { return axis == 0 ? rVec.x : rVec.y; };
        f32 place = at(pPane->mTranslate);
        f32 scale = 1.0f;
        for (const Ui::Pane* parent = pPane->GetParent(); parent != nullptr && parent != pRoot; parent = parent->GetParent()) {
            place = at(parent->mTranslate) + at(parent->mScale) * place;
            scale *= at(parent->mScale);
        }
        *pPlace = place;
        *pParentScale = scale;
    }

    // The window (and its shadow) from its lower to its higher edge up the root.
    void heightInRoot(const Ui::Pane* const (&rPanes)[4], const Ui::Pane* pRoot, f32* pLow, f32* pHigh) {
        for (s32 i = 0; i < cBodyWindows; i++) {
            f32 y;
            f32 parentScale;
            placeInRoot(rPanes[i], pRoot, &y, &parentScale, 1);
            const f32 height = rPanes[i]->GetDrawSize().height * rPanes[i]->mScale.y * parentScale;
            const s32 vertical = rPanes[i]->mBasePosition / 3;  // top, centre, bottom
            const f32 low = vertical == 0 ? y - height : vertical == 1 ? y - height * 0.5f : y;
            *pLow = i == 0 || low < *pLow ? low : *pLow;
            *pHigh = i == 0 || low + height > *pHigh ? low + height : *pHigh;
        }
    }
}  // namespace

// DIALOGUE SIZE: the balloon drawn larger or smaller about its speaker's place, never wider than the screen inside its
// margins. No animation moves or sizes the pane under the root (it only fades).
void TalkBalloonShort::scaleBalloon() {
    const LayoutManager* manager = getLayoutManager();
    Ui::Pane* const root = MR::getRootPane(this);
    const Ui::Pane* const body = manager->findPaneByName(cBodyPanes[0]);
    if (root == nullptr || body == nullptr || !(root->GetChildList().begin() != root->GetChildList().end())) {
        return;
    }
    Ui::Pane* const whole = *root->GetChildList().begin();
    whole->mScale = Vec2f(1.0f, 1.0f);
    const f32 wish = PlayOptionsOf::now().mDialogueScale;
    if (wish == 1.0f) {
        return;
    }
    f32 place;
    f32 parentScale;
    placeInRoot(body, root, &place, &parentScale);
    const PlayOptions& rOptions = PlayOptionsOf::now();
    const f32 screen = MR::getLayoutCanvasWidth() * Ui::cSquareToAuthored;
    const f32 margin = static_cast< f32 >(MR::getScreenMargin()) / static_cast< f32 >(MR::getScreenWidth());
    const f32 room = screen * (1.0f - 2.0f * margin - rOptions.mSafeLeft - rOptions.mSafeRight);
    const f32 scale = DialogueFit::balloonScale(wish, body->GetDrawSize().width * body->mScale.x * parentScale, room);
    whole->mScale = Vec2f(scale, scale);
}

// A speaker near the top or the bottom of the screen put part of the body past it. The whole balloon moves up or down, its
// beak with it, until the body is inside the game's margin and the display's safe area.
void TalkBalloonShort::keepHeightOnScreen() {
    const LayoutManager* manager = getLayoutManager();
    const Ui::Pane* panes[4] = {};
    for (s32 i = 0; i < cBodyWindows; i++) {
        panes[i] = manager->findPaneByName(cBodyPanes[i]);
        if (panes[i] == nullptr) {
            return;
        }
    }
    f32 low = 0.0f;
    f32 high = 0.0f;
    heightInRoot(panes, MR::getRootPane(this), &low, &high);

    const PlayOptions& rOptions = PlayOptionsOf::now();
    const f32 screen = static_cast< f32 >(MR::getScreenHeight());
    const f32 margin = static_cast< f32 >(MR::getScreenMargin());
    const Vec2f place(mMessageCtrl->mBalloonPos.x, mMessageCtrl->mBalloonPos.y);
    Vec2f top;
    Vec2f bottom;
    Vec2f speaker;
    MR::convertScreenPosToLayoutPos(&top, Vec2f(0.0f, margin + rOptions.mSafeTop * screen));
    MR::convertScreenPosToLayoutPos(&bottom, Vec2f(0.0f, screen - margin - rOptions.mSafeBottom * screen));
    MR::convertScreenPosToLayoutPos(&speaker, place);
    const f32 shift = HudFrame::shiftInside(speaker.y + low, speaker.y + high, bottom.y, top.y);
    if (shift == 0.0f) {
        return;
    }
    Vec2f moved;
    MR::convertLayoutPosToScreenPos(&moved, Vec2f(speaker.x, speaker.y + shift));
    setTrans(Vec2f(place.x, moved.y));
}

// The balloon stands on its speaker's place on the screen; a speaker near an edge put half the body past it and cut
// the text (N-1022). The body and its text move along the line, inside the screen's margin, and the beak stays on the
// speaker: the body never moves so far that the beak leaves it. The layout's animations size the body and place the
// text's parent; none moves these panes along the line.
void TalkBalloonShort::keepBodyOnScreen() {
    LayoutManager* manager = getLayoutManager();
    Ui::Pane* panes[4];
    for (s32 i = 0; i < 4; i++) {
        panes[i] = manager->findPaneByName(cBodyPanes[i]);
        if (panes[i] == nullptr) {
            return;
        }
    }
    if (!mBodyPlacesRead) {
        for (s32 i = 0; i < 4; i++) {
            mBodyPlaces[i] = panes[i]->mTranslate.x;
        }
        mBodyPlacesRead = true;
    }
    for (s32 i = 0; i < 4; i++) {
        panes[i]->mTranslate.x = mBodyPlaces[i];
    }

    // The body's extent across the root, in layout units, at the size the animations gave it this frame.
    const Ui::Pane* root = MR::getRootPane(this);
    f32 left = 0.0f;
    f32 right = 0.0f;
    for (s32 i = 0; i < cBodyWindows; i++) {
        f32 x;
        f32 parentScale;
        placeInRoot(panes[i], root, &x, &parentScale);
        const f32 width = panes[i]->GetDrawSize().width * panes[i]->mScale.x * parentScale;
        const s32 horizontal = panes[i]->mBasePosition % 3;  // left, centre, right
        const f32 low = horizontal == 0 ? x : horizontal == 1 ? x - width * 0.5f : x - width;
        left = i == 0 ? low : (low < left ? low : left);
        right = i == 0 ? low + width : (low + width > right ? low + width : right);
    }

    // The screen inside the game's margin, in the same units; the root stands on the speaker.
    const f32 margin = static_cast< f32 >(MR::getScreenMargin());
    const f32 screen = static_cast< f32 >(MR::getScreenWidth());
    const PlayOptions& rOptions = PlayOptionsOf::now();
    Vec2f low;
    Vec2f high;
    Vec2f speaker;
    MR::convertScreenPosToLayoutPos(&low, Vec2f(margin + rOptions.mSafeLeft * screen, 0.0f));
    MR::convertScreenPosToLayoutPos(&high, Vec2f(screen - margin - rOptions.mSafeRight * screen, 0.0f));
    MR::convertScreenPosToLayoutPos(&speaker, Vec2f(mMessageCtrl->mBalloonPos.x, mMessageCtrl->mBalloonPos.y));
    // In the root's units, the layout's authored ones.
    low.x *= Ui::cSquareToAuthored;
    high.x *= Ui::cSquareToAuthored;
    speaker.x *= Ui::cSquareToAuthored;

    f32 shift = HudFrame::shiftInside(speaker.x + left, speaker.x + right, low.x, high.x);

    // The beak (at the root's line) keeps a beak's width of body on each side of it.
    if (const Ui::Pane* beak = manager->findPaneByName("PicBeak")) {
        f32 x;
        f32 parentScale;
        placeInRoot(beak, root, &x, &parentScale);
        const f32 inset = beak->GetDrawSize().width * beak->mScale.x * parentScale;
        const f32 most_left = x + inset - right;
        const f32 most_right = x - inset - left;
        shift = most_left > most_right ? 0.0f : (shift < most_left ? most_left : (shift > most_right ? most_right : shift));
    }
    if (shift == 0.0f) {
        return;
    }
    for (s32 i = 0; i < 4; i++) {
        f32 x;
        f32 parentScale;
        placeInRoot(panes[i], root, &x, &parentScale);
        panes[i]->mTranslate.x = mBodyPlaces[i] + shift / parentScale;
    }
}

void TalkBalloonShort::initInterval() {
    mInterval = 120;
}

void TalkBalloonShort::exeTalk() {
    updateTalking();
    if (mInterval != 0) {
        if (MR::isStep(this, mInterval)) {
            MR::startAnim(this, "End", 0);
        } else if (MR::isGreaterStep(this, mInterval + 30)) {
            open(mMessageCtrl);
        }
    }
}

void TalkBalloonShort::exeClose() {
    updateBalloon();
    if (MR::isAnimStopped(this, 0)) {
        kill();
    }
}

void TalkBalloonShort::exeOpen() {
    updateTalking();
    if (MR::isAnimStopped(this, 0)) {
        setNerve(GET_NERVE(TalkBalloonShort, TalkBalloonShortNrvTalk));
    }
}

TalkBalloonEvent::TalkBalloonEvent(const char* pName)
    : TalkBalloon(pName), mFormMode(TalkTextForm_Event), mAButton(), mGrownPanes(), mGrownHeights(), mLoweredPanes(), mLoweredPlaces(), mBodyRead(false) {
    lumacore::setClass(this, lumacore::kClassId< TalkBalloonEvent >);
    initNerve(GET_NERVE(TalkBalloonEvent, TalkBalloonEventNrvWait));
}

void TalkBalloonEvent::init(const TableIter& rIter) {
    create("TalkBalloonEvent", 1, 1);
    MR::createAndAddPaneCtrl(this, "AButtonPosition", 1);
}

void TalkBalloonEvent::open(TalkMessageCtrl* pCtrl) {
    mMessageCtrl = pCtrl;
    LayoutActor::appear();
    TalkMessageInfo* info = TalkFunction::getMessageInfo(pCtrl);
    nameSpeaker(pCtrl, true);
    mTextFormer->setLetterScale(PlayOptionsOf::now().mDialogueScale);
    mTextFormer->formMessage(info->mText, mFormMode);
    mTextFormer->setArg(pCtrl->mTagArg, 0);
    fitBody();
    mAButton->kill();
    mAButton->setFollowActorPane(this, "AButtonPosition");
    updateBalloon();
    LayoutActor::setNerve(GET_NERVE(TalkBalloonEvent, TalkBalloonEventNrvWait));
}

void TalkBalloonEvent::close() {
    MR::startAnim(this, "End", 0);

    if (!TalkFunction::isSelectTalk(mMessageCtrl)) {
        MR::startSystemSE("SE_SY_TALK_OK");
    }

    if (!MR::isDead(mAButton)) {
        mAButton->term();
    }

    MR::recoverSoundVolumeSetting(30);
    MR::moveVolumeStageBGM(1.0f, 60);
    MR::moveVolumeSubBGM(1.0f, 60);
    LayoutActor::setNerve(GET_NERVE(TalkBalloonEvent, TalkBalloonEventNrvClose));
}


void TalkBalloonEvent::updateBeak() {
    if (!mHasBeak) {
        return;
    }

    mMessageCtrl->updateBalloonPos();
    TalkMessageCtrl* messageCtrl = mMessageCtrl;
    Vec2f v1(messageCtrl->mBalloonPos.x, messageCtrl->mBalloonPos.y);

    // The beak shows for a speaker on screen below the balloon's band at the top: 120 units of the layouts' canvas, which
    // a picture narrower than 16:9 makes taller than the screen's lines (its vertical fit).
    if (0.0f <= v1.x && v1.x < MR::getScreenWidth() && 120.0f / MR::getDisplay().vertical_fit <= v1.y &&
        v1.y < static_cast< s32 >(NebulaFrameClock::cScreenLines)) {
        MR::showPane(this, "ShaBeak");
        MR::showPane(this, "PicBeak");
    } else {
        MR::hidePane(this, "ShaBeak");
        MR::hidePane(this, "PicBeak");
    }
}

void TalkBalloonEvent::fitBody() {
    // The event balloon's panes and the sign board's: what is as tall as the body, what stands at its foot, and the pane
    // that holds it all. Their animations move only the pane between.
    static const char* const cGrownNames[cGrown] = {"WinBalloon", "ShaBalloon", "PicSignboard", "ShaPaper", "PicPaper", nullptr, nullptr};
    static const char* const cSides[4] = {"ShaPaperL", "ShaPaperR", "PicPaperL", "PicPaperR"};
    static const char* const cLoweredNames[cLowered] = {"PicBeak", "ShaBeak", "AButtonPosition", nullptr};
    const LayoutManager* const manager = getLayoutManager();
    if (!mBodyRead) {
        mBodyRead = true;
        s32 num = 0;
        for (const char* const name : cGrownNames) {
            Ui::Pane* const pane = name != nullptr ? manager->findPaneByName(name) : nullptr;
            if (pane != nullptr && num < cGrown) {
                mGrownPanes[num++] = pane;
            }
        }
        for (const char* const name : cSides) {
            Ui::Pane* const pane = manager->findPaneByName(name);
            if (pane != nullptr && num < cGrown) {
                mGrownPanes[num++] = pane;
            }
        }
        for (s32 i = 0; i < num; i++) {
            mGrownHeights[i] = mGrownPanes[i]->mSize.height;
        }
        for (s32 i = 0; i < cLowered; i++) {
            mLoweredPanes[i] = cLoweredNames[i] != nullptr ? manager->findPaneByName(cLoweredNames[i]) : nullptr;
        }
        Ui::Pane* const root = MR::getRootPane(this);
        if (root != nullptr && root->GetChildList().begin() != root->GetChildList().end()) {
            mLoweredPanes[cLowered - 1] = *root->GetChildList().begin();
        }
        for (s32 i = 0; i < cLowered; i++) {
            mLoweredPlaces[i] = mLoweredPanes[i] != nullptr ? mLoweredPanes[i]->mTranslate.y : 0.0f;
        }
    }
    const f32 grown = mTextFormer->getGrown();
    for (s32 i = 0; i < cGrown; i++) {
        if (mGrownPanes[i] != nullptr) {
            mGrownPanes[i]->mSize.height = mGrownHeights[i] + grown;
        }
    }
    for (s32 i = 0; i < cLowered; i++) {
        if (mLoweredPanes[i] != nullptr) {
            mLoweredPanes[i]->mTranslate.y = mLoweredPlaces[i] - grown * 0.5f;
        }
    }
}

bool TalkBalloonEvent::turnPage() {
    if (mTextFormer->nextPage()) {
        mTextFormer->setArg(mMessageCtrl->mTagArg, 0);
        fitBody();
        MR::startSystemSE("SE_SY_TALK_FOCUS_ITEM");
        mAButton->term();

        return true;
    }

    return false;
}

void TalkBalloonEvent::skipMessage() {
    if (LayoutActor::isNerve(GET_NERVE(TalkBalloonEvent, TalkBalloonEventNrvTalk))) {
        mTextFormer->updateTalking();
    }
}

bool TalkBalloonEvent::isTextAppearedAll() {
    return mTextFormer->isTextAppearedAll() && LayoutActor::isNerve(GET_NERVE(TalkBalloonEvent, TalkBalloonEventNrvTalk));
}

void TalkBalloonEvent::exeWait() {
    if (MR::isTimeKeepDemoActive()) {
        LayoutActor::setNerve(GET_NERVE(TalkBalloonEvent, TalkBalloonEventNrvOpen));
    } else if (!MR::isFirstStep(this) && MR::isCameraInterpolatingNearlyEnd()) {
        LayoutActor::setNerve(GET_NERVE(TalkBalloonEvent, TalkBalloonEventNrvOpen));
    }
}

void TalkBalloonEvent::exeOpen() {
    if (MR::isFirstStep(this)) {
        updateBeak();
        MR::showScreen(this);
        TalkBalloon::open(mMessageCtrl);
        MR::startSystemSE("SE_SM_TALKBLN_OPEN");
        MR::setSoundVolumeSetting(AudSystemVolumeController::VolumeSet_Talk, 30);

        if (!MR::isPlayingStageBgmName("STM_KINOPIO_TANKEN_B")) {
            MR::moveVolumeStageBGM(0.5f, 30);
            MR::moveVolumeSubBGM(0.5f, 30);
        }
    }

    updateBalloon();

    if (MR::isAnimStopped(this, 0)) {
        MR::startAnim(this, "Wait", 0);
        LayoutActor::setNerve(GET_NERVE(TalkBalloonEvent, TalkBalloonEventNrvTalk));
    }
}

void TalkBalloonEvent::exeTalk() {
    updateTalking();
    if (mTextFormer->isTextAppearedAll() && MR::isDead(mAButton) && !TalkFunction::getMessageInfo(mMessageCtrl)->isBalloonFix()) {
        if (!TalkFunction::isSelectTalk(mMessageCtrl) || hasNextPage()) {
            mAButton->openWithoutMessage();
        }
    }
}

void TalkBalloonEvent::exeClose() {
    if (MR::isAnimStopped(this, 0)) {
        kill();
    }
}

TalkBalloonSign::TalkBalloonSign(const char* pName) : TalkBalloonEvent(pName) {
    lumacore::setClass(this, lumacore::kClassId< TalkBalloonSign >);
    mFormMode = TalkTextForm_Whole;
}

void TalkBalloonSign::init(const TableIter& rIter) {
    TalkBalloon::create("SignBoardBalloon", false, true);
    MR::createAndAddPaneCtrl(this, "AButtonPosition", 1);
}

TalkBalloonInfo::TalkBalloonInfo(const char* pName) : TalkBalloon(pName) {
    lumacore::setClass(this, lumacore::kClassId< TalkBalloonInfo >);
}

void TalkBalloonInfo::open(TalkMessageCtrl* pCtrl) {
    TalkMessageInfo* info = TalkFunction::getMessageInfo(pCtrl);
    MR::appearInformationMessage(info->mText, true);
}

void TalkBalloonInfo::close() {
    MR::startSystemSE("SE_SY_TALK_OK");
    MR::disappearInformationMessage();
}

TalkBalloonIcon::TalkBalloonIcon(const char* pName) : TalkBalloonShort(pName) {
    lumacore::setClass(this, lumacore::kClassId< TalkBalloonIcon >);
}

void TalkBalloonIcon::init(const TableIter& rIter) {
    TalkBalloon::create("TalkBalloonLetter", false, false);
}

void TalkBalloonIcon::open(TalkMessageCtrl* pCtrl) {
    TalkBalloon::open(pCtrl);
    MR::showScreen(this);
    LayoutActor::appear();

    const TextRuns message = TalkFunction::getMessage(pCtrl);
    TalkTextFormer* former = mTextFormer;

    former->formMessage(message, TalkTextForm_Whole);
    former->setArg(pCtrl->mTagArg, 0);
    LayoutActor::setNerve(GET_NERVE(TalkBalloonShort, TalkBalloonShortNrvOpen));
}

TalkBalloonHolder::TalkBalloonHolder() : mShortNum(::sBalloonShortNum), mShortRoom(::sBalloonShortNum), mShortIndex() {
    mBalloonShortArray = new TalkBalloonShort*[::sBalloonShortNum];

    for (s32 i = 0; i < ::sBalloonShortNum; i++) {
        mBalloonShortArray[i] = ::makeBalloonShort();
    }

    mBalloonEvent = new TalkBalloonEvent("会話吹き出し[イベント]");
    mBalloonEvent->initWithoutIter();
    mBalloonEvent->kill();
    mBalloonInfo = new TalkBalloonInfo("会話吹き出し[インフォメーション]");
    mBalloonInfo->initWithoutIter();
    mBalloonInfo->kill();
    mBalloonSign = new TalkBalloonSign("会話吹き出し[看板]");
    mBalloonSign->initWithoutIter();
    mBalloonSign->kill();
    mBalloonIcon = new TalkBalloonIcon("会話吹き出し[アイコン]");
    mBalloonIcon->initWithoutIter();
    mBalloonIcon->kill();

    mAButton = new IconAButton(true, false);
    mAButton->initWithoutIter();

    mBalloonEvent->mAButton = mAButton;
    mBalloonSign->mAButton = mAButton;
}

TalkBalloon* TalkBalloonHolder::getBalloon(const TalkMessageCtrl* pArg) {
    TalkBalloon* balloon;
    const TalkMessageInfo* info = TalkFunction::getMessageInfo(pArg);

    if (info->isNormalTalk()) {
        balloon = mBalloonEvent;
    } else if (info->isShortTalk()) {
        balloon = takeBalloonShort();
        mBalloonShortArray[mShortIndex]->mInterval = 0;
    } else if (info->isEventTalk()) {
        balloon = mBalloonEvent;
    } else if (info->isComposeTalk()) {
        mBalloonShortArray[mShortIndex]->mInterval = 0;
        balloon = mBalloonEvent;
    } else {
        balloon = nullptr;
    }

    if (info->isBalloonInfo()) {
        balloon = mBalloonInfo;
    } else if (info->isBalloonSign()) {
        balloon = mBalloonSign;
    } else if (info->isBalloonFix()) {
        balloon = mBalloonEvent;
    } else if (info->isBalloonCall()) {
        balloon = takeBalloonShort();
        mBalloonShortArray[mShortIndex]->mInterval = 120;
    } else if (info->isBalloonIcon()) {
        balloon = mBalloonIcon;
    }

    if (balloon == mBalloonShortArray[mShortIndex]) {
        mShortIndex = (mShortIndex + 1) % mShortNum;
    }

    return balloon;
}

void TalkBalloonHolder::pauseOff() {
    mBalloonEvent->pauseOff();
    mBalloonInfo->pauseOff();
    mBalloonSign->pauseOff();
    mBalloonIcon->pauseOff();

    for (s32 i = 0; i < mShortNum; i++) {
        mBalloonShortArray[i]->pauseOff();
    }

    MR::requestMovementOn(mAButton);
}

TalkBalloonShort* TalkBalloonHolder::takeBalloonShort() {
    for (s32 n = 0; n < mShortNum; n++) {
        const s32 i = (mShortIndex + n) % mShortNum;
        if (MR::isDead(mBalloonShortArray[i])) {
            mShortIndex = i;
            return mBalloonShortArray[i];
        }
    }

    if (mShortNum == mShortRoom) {
        mBalloonShortArray = MR::growArray(mBalloonShortArray, mShortRoom);
        mShortRoom *= 2;
    }
    mBalloonShortArray[mShortNum] = ::makeBalloonShort();
    mShortIndex = mShortNum;
    mShortNum++;
    return mBalloonShortArray[mShortIndex];
}

void TalkBalloonHolder::balloonOff() {
    mAButton->kill();
}

void TalkBalloonHolder::update() {
}

bool TalkBalloonHolder::isActiveBalloonShort() const {
    for (s32 i = 0; i < mShortNum; i++) {
        if (!MR::isDead(mBalloonShortArray[i])) {
            return true;
        }
    }

    return false;
}
