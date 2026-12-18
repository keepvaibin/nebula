#include "Game/Screen/StaffRoll.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Scene/GameSceneFunction.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Screen/InformationMessage.hpp"
#include "Game/System/GameSequenceFunction.hpp"
#include "Game/System/GameSystemFunction.hpp"
#include "Game/System/Language.hpp"
#include "Game/Util/DemoUtil.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/EventUtil.hpp"
#include "Game/Util/PlayerInputUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/PlayerUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/Util/Array.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/Util/TextRunBuffer.hpp"
#include <cstdio>
#include "Game/System/LumaCore.hpp"


namespace {
    struct StaffRollParam {
        f32 mPaneScale;
        f32 mScrollSpeed;
        f32 mLineLeading;
        f32 mEmptyLineLeading;
    };

    struct PictureTiming {
        s32 mAppearStep;
        s32 mReplaceTextureId;
        s32 mPaneId;
        s32 mAnimId;
    };

    static const StaffRollParam sStaffRollParamTable[] = {
        // Jp, Us, Eu, Kr
        {0.8f, 0.5f, 27.5f, 36.0f},  {0.8f, 0.5f, 24.5f, 29.5f}, {0.8f, 0.5f, 23.5f, 30.5f}, {0.8f, 0.5f, 24.0f, 30.5f},
    };
    static const PictureTiming sPictureTimingTable[] = {
        {1100, 0, 2, 0},   {1900, 0, 2, 1},   {2000, 1, 1, 0},   {2800, 1, 1, 1},   {2900, 2, 0, 0},   {3700, 2, 0, 1},   {3800, 3, 3, 0},
        {4600, 3, 3, 1},   {4700, 4, 2, 0},   {5500, 4, 2, 1},   {6100, 5, 0, 2},   {6600, 5, 0, 3},   {6100, 6, 3, 2},   {6600, 6, 3, 3},
        {6700, 7, 1, 2},   {7200, 7, 1, 3},   {6700, 8, 2, 2},   {7200, 8, 2, 3},   {7300, 9, 0, 2},   {7800, 9, 0, 3},   {7300, 10, 3, 2},
        {7800, 10, 3, 3},  {7900, 11, 1, 2},  {8300, 11, 1, 3},  {7900, 12, 2, 2},  {8300, 12, 2, 3},  {8500, 13, 0, 2},  {8900, 13, 0, 3},
        {8500, 14, 3, 2},  {8900, 14, 3, 3},  {9400, 15, 3, 0},  {10200, 15, 3, 1}, {10300, 16, 2, 0}, {11100, 16, 2, 1}, {11200, 17, 1, 0},
        {12000, 17, 1, 1}, {12090, 18, 0, 0}, {12890, 18, 0, 1}, {12990, 19, 3, 0}, {13390, 19, 3, 1},
    };
    // The line layouts made at the start: more are made when the list shows more lines at once.
    const s32 cLineLayoutNumAtStart = 64;

    // The pictures the timing table names (P-208).
    s32 getPictureTextureNum() {
        s32 num = 0;
        for (u32 i = 0; i < ARRAY_SIZE(::sPictureTimingTable); i++) {
            if (::sPictureTimingTable[i].mReplaceTextureId >= num) {
                num = ::sPictureTimingTable[i].mReplaceTextureId + 1;
            }
        }
        return num;
    }

    const char* cStaffRollDemoName = "StaffRoll";
    const char* cSaveAfterStaffRollDemoName = "SaveAfterStaffRoll";
    const char* cReplaceTextureArcName = "StaffRollTexture";
    const char* cReplaceTexturePrefixHalf = "MStaffRollTexture";
    const char* cReplaceTexturePrefixComp = "LStaffRollTexture";
    const char* cStaffRollMsgId = "StaffList000";
    const char* cPaneNameText = "Text00";
    const char* cPaneNameTitleLogo = "TitleLogo";
    const char* cPaneNameTheEnd = "TheEnd";
    const char* cPaneNameTable[] = {
        "PictureLU",
        "PictureRU",
        "PictureLD",
        "PictureRD",
    };
    const char* cAnimNameTable[] = {
        "FadeIn",
        "FadeOut",
        "FrameIn",
        "FrameOut",
    };
    // static const s32 sStepForStartMargin = _;
    const s32 sStepForPrepareInfo = 100;
    static const s32 sStepForTitleLogoAppear = NebulaFrameClock::stepsOfSeconds(1);
    // static const s32 sStepToEndLogoStop = _;
    const s32 sStepToThankYouVoice = 190;
    // static const _ sTitleLogoHeight = _;
    const f32 sDoubleInterval = 60.0f;
    const f32 sTripleInterval = 200.0f;
    const f32 sEndLogoPosY = 220.0f;
};  // namespace

namespace {
    const StaffRollParam* getStaffRollParam() {
        const char* pRegionPrefix = MR::getCurrentRegionPrefix();

        if (MR::isEqualString(pRegionPrefix, "Jp")) {
            return &::sStaffRollParamTable[0];
        }

        if (MR::isEqualString(pRegionPrefix, "Us")) {
            return &::sStaffRollParamTable[1];
        }

        if (MR::isEqualString(pRegionPrefix, "Eu")) {
            return &::sStaffRollParamTable[2];
        }

        if (MR::isEqualString(pRegionPrefix, "Kr")) {
            return &::sStaffRollParamTable[3];
        }

        // A region the table lacks rolls as the US one (every caller reads the answer).
        return &::sStaffRollParamTable[1];
    }
};  // namespace

namespace NrvStaffRollLine {
    NEW_NERVE(StaffRollLineNrvScroll, StaffRollLine, Scroll);
};  // namespace NrvStaffRollLine

StaffRollLine::StaffRollLine(const char* pName) : LayoutActor(pName, true), mPosition(0.0f, 0.0f) {
    lumacore::setClass(this, lumacore::kClassId< StaffRollLine >);
}

void StaffRollLine::init(const TableIter& /*rIter*/) {
    initLayoutManager("StaffRoll", 1);
    MR::createAndAddPaneCtrl(this, ::cPaneNameText, 1);
    MR::setFollowPos(&mPosition, this, ::cPaneNameText);
    MR::setPaneScale(this, ::getStaffRollParam()->mPaneScale, ::getStaffRollParam()->mPaneScale, ::cPaneNameText);
    initNerve(GET_NERVE(StaffRollLine, StaffRollLineNrvScroll));
    kill();
}

void StaffRollLine::appear() {
    LayoutActor::appear();
    setNerve(GET_NERVE(StaffRollLine, StaffRollLineNrvScroll));
}

void StaffRollLine::exeScroll() {
    if (MR::isFirstStep(this)) {
        mPosition.y = MR::getScreenHeight();
    }

    mPosition.y -= ::getStaffRollParam()->mScrollSpeed;

    if (mPosition.y < -::getStaffRollParam()->mLineLeading) {
        kill();
    }
}

namespace NrvStaffRollPicture {
    NEW_NERVE(StaffRollPictureNrvWork, StaffRollPicture, Work);
};  // namespace NrvStaffRollPicture

void StaffRollMusic::start() {
    mPlace = 0;
    mPlayed = MR::getStageBgmPlayedSteps();
}

s32 StaffRollMusic::step() {
    const s32 played = MR::getStageBgmPlayedSteps();
    if (played < 0) {
        mPlace++;
    } else if (mPlayed >= 0) {
        mPlace += played - mPlayed;
    }
    mPlayed = played;
    return mPlace;
}

StaffRollPicture::StaffRollPicture(const char* pName)
    : LayoutActor(pName, true), mReplaceTexture(), mMusic(), mMusicTaken(-1) {
    lumacore::setClass(this, lumacore::kClassId< StaffRollPicture >);
}

void StaffRollPicture::init(const TableIter& /*rIter*/) {
    initLayoutManager("StaffRollPicture", 1);
    MR::createAndAddPaneCtrl(this, "PictureLU", 1);
    MR::createAndAddPaneCtrl(this, "PictureLD", 1);
    MR::createAndAddPaneCtrl(this, "PictureRU", 1);
    MR::createAndAddPaneCtrl(this, "PictureRD", 1);
    disappearAllPane();
    initReplaceTexture();
    initNerve(GET_NERVE(StaffRollPicture, StaffRollPictureNrvWork));
    kill();
}

// The pictures placed from the music (P-206): a timing is the music's steps from the first step the pictures work.
void StaffRollPicture::exeWork() {
    if (MR::isFirstStep(this)) {
        mMusic.start();
        mMusicTaken = -1;
    }
    const s32 now = MR::isFirstStep(this) ? 0 : mMusic.step();
    if (now <= mMusicTaken) {
        return;
    }
    const s32 from = mMusicTaken;
    mMusicTaken = now;
    for (u32 i = 0; i < ARRAY_SIZE(::sPictureTimingTable); i++) {
        const PictureTiming* pPictureTiming = &::sPictureTimingTable[i];

        if (from < pPictureTiming->mAppearStep && pPictureTiming->mAppearStep <= now) {
            startPictureAction(pPictureTiming->mReplaceTextureId, ::cPaneNameTable[pPictureTiming->mPaneId],
                               ::cAnimNameTable[pPictureTiming->mAnimId]);
        }
    }
}

void StaffRollPicture::initReplaceTexture() {
    MR::FormattedName replaceTextureName;
    const char* pReplaceTexturePrefix;

    const s32 textureNum = ::getPictureTextureNum();
    mReplaceTexture = new Ui::TexMap*[textureNum];

    if (MR::isStarCompleteAllGalaxy()) {
        pReplaceTexturePrefix = ::cReplaceTexturePrefixComp;
    } else {
        pReplaceTexturePrefix = ::cReplaceTexturePrefixHalf;
    }

    for (s32 i = 0; i < textureNum; i++) {
        replaceTextureName.format("%s%03d.bti", pReplaceTexturePrefix, i);
        mReplaceTexture[i] = MR::createLytTexMap(::cReplaceTextureArcName, replaceTextureName.c_str());
    }
}

void StaffRollPicture::startPictureAction(s32 replaceTextureId, const char* pPaneName, const char* pAnimName) {
    if (replaceTextureId >= 0) {
        const char* pChildPaneName = nullptr;

        if (MR::isEqualString(pPaneName, "PictureLU")) {
            pChildPaneName = "PicLU";
        } else if (MR::isEqualString(pPaneName, "PictureLD")) {
            pChildPaneName = "PicLD";
        } else if (MR::isEqualString(pPaneName, "PictureRU")) {
            pChildPaneName = "PicRU";
        } else if (MR::isEqualString(pPaneName, "PictureRD")) {
            pChildPaneName = "PicRD";
        }

        MR::replacePaneTexture(this, pChildPaneName, mReplaceTexture[replaceTextureId], 0);
    }

    MR::startPaneAnim(this, pPaneName, pAnimName, 0);
}

void StaffRollPicture::disappearAllPane() {
    MR::startPaneAnim(this, "PictureLU", "FadeIn", 0);
    MR::startPaneAnim(this, "PictureLD", "FadeIn", 0);
    MR::startPaneAnim(this, "PictureRU", "FadeIn", 0);
    MR::startPaneAnim(this, "PictureRD", "FadeIn", 0);
    MR::setPaneAnimFrameAndStop(this, "PictureLU", 0.0f, 0);
    MR::setPaneAnimFrameAndStop(this, "PictureLD", 0.0f, 0);
    MR::setPaneAnimFrameAndStop(this, "PictureRU", 0.0f, 0);
    MR::setPaneAnimFrameAndStop(this, "PictureRD", 0.0f, 0);
}

namespace NrvStaffRoll {
    NEW_NERVE(StaffRollNrvPrepareDemo, StaffRoll, PrepareDemo);
    NEW_NERVE(StaffRollNrvPrepareBgm, StaffRoll, PrepareBgm);
    NEW_NERVE(StaffRollNrvTitleLogoAppear, StaffRoll, TitleLogoAppear);
    NEW_NERVE(StaffRollNrvTitleLogoScroll, StaffRoll, TitleLogoScroll);
    NEW_NERVE(StaffRollNrvLineScroll, StaffRoll, LineScroll);
    NEW_NERVE(StaffRollNrvEndLogoScroll, StaffRoll, EndLogoScroll);
    NEW_NERVE(StaffRollNrvAllRights, StaffRoll, AllRights);
    NEW_NERVE(StaffRollNrvPrepareInfo, StaffRoll, PrepareInfo);
    NEW_NERVE(StaffRollNrvInfoPictureBookAppear, StaffRoll, InfoAppear);
    NEW_NERVE(StaffRollNrvInfoCometAppear, StaffRoll, InfoAppear);
    NEW_NERVE(StaffRollNrvInfoLuigiAppear, StaffRoll, InfoAppear);
    NEW_NERVE(StaffRollNrvInfoPictureBookDisappear, StaffRoll, InfoDisappear);
    NEW_NERVE(StaffRollNrvInfoCometDisappear, StaffRoll, InfoDisappear);
    NEW_NERVE(StaffRollNrvInfoLuigiDisappear, StaffRoll, InfoDisappear);
    NEW_NERVE(StaffRollNrvPauseForEndingMovie, StaffRoll, Pause);
    NEW_NERVE(StaffRollNrvRestart, StaffRoll, Restart);
    NEW_NERVE(StaffRollNrvPrepareSave, StaffRoll, PrepareSave);
    NEW_NERVE(StaffRollNrvSave, StaffRoll, Save);
    NEW_NERVE(StaffRollNrvEnd, StaffRoll, End);
};  // namespace NrvStaffRoll

StaffRoll::StaffRoll(const char* pName)
    : LayoutActor(pName, true), mInfo(), mLine(), mLineNum(), mLineRoom(), mPicture(), mMsg(), mMsgLineNum(), mMsgLine(), mTitleLogoPos(0.0f, 0.0f), mEndLogoPos(0.0f, 0.0f),
      mLineStep(-1), mMusic() {
    lumacore::setClass(this, lumacore::kClassId< StaffRoll >);
}

void StaffRoll::init(const TableIter& /*rIter*/) {
    MR::connectToSceneLayout(this);
    initLayoutManager("StaffRollTitle", 1);

    mInfo = new InformationMessage();
    mInfo->initWithoutIter();

    MR::createAndAddPaneCtrl(this, ::cPaneNameTitleLogo, 1);
    MR::copyPaneTrans(&mTitleLogoPos, this, ::cPaneNameTitleLogo);
    MR::setFollowPos(&mTitleLogoPos, this, ::cPaneNameTitleLogo);
    MR::hidePane(this, ::cPaneNameTitleLogo);

    MR::createAndAddPaneCtrl(this, ::cPaneNameTheEnd, 1);
    MR::copyPaneTrans(&mEndLogoPos, this, ::cPaneNameTheEnd);
    MR::setFollowPos(&mEndLogoPos, this, ::cPaneNameTheEnd);
    MR::hidePane(this, ::cPaneNameTheEnd);

    mLine = new StaffRollLine*[::cLineLayoutNumAtStart];
    mLineRoom = ::cLineLayoutNumAtStart;
    for (s32 i = 0; i < ::cLineLayoutNumAtStart; i++) {
        (void)addLineLayout();
    }

    mMsg = MR::getGameMessageDirect(::cStaffRollMsgId);
    mMsgLineNum = MR::countMessageLine(mMsg);

    mPicture = new StaffRollPicture("スタッフロール写真");
    mPicture->initWithoutIter();

    initNerve(GET_NERVE(StaffRoll, StaffRollNrvPrepareDemo));
    kill();
}

void StaffRoll::appear() {
    GameSystemFunction::setPermissionToCheckInput(false);
    MR::deactivateGameSceneDraw3D();
    LayoutActor::appear();
    setNerve(GET_NERVE(StaffRoll, StaffRollNrvPrepareDemo));
}

void StaffRoll::kill() {
    if (!MR::isDead(mPicture)) {
        mPicture->kill();
    }

    for (s32 i = 0; i < mLineNum; i++) {
        if (!MR::isDead(mLine[i])) {
            mLine[i]->kill();
        }
    }

    LayoutActor::kill();
}

void StaffRoll::startInfo() {
    setNerve(GET_NERVE(StaffRoll, StaffRollNrvRestart));
}

bool StaffRoll::isPauseOrEnd() const {
    return isNerve(GET_NERVE(StaffRoll, StaffRollNrvPauseForEndingMovie)) || isNerve(GET_NERVE(StaffRoll, StaffRollNrvEnd));
}

bool StaffRoll::isNextLineEmpty() const {
    if (mMsgLine >= mMsgLineNum) {
        return false;
    }

    TextRunPos begin;
    TextRunPos end;

    // A line the page lacks is empty.
    return !MR::findMessageLine(mMsg, mMsgLine, &begin, &end) || begin == end;
}

void StaffRoll::exePrepareDemo() {
    if (MR::tryStartDemo(this, ::cStaffRollDemoName)) {
        setNerve(GET_NERVE(StaffRoll, StaffRollNrvPrepareBgm));
    }
}

void StaffRoll::exePrepareBgm() {
    if (MR::isFirstStep(this)) {
        MR::startStageBGM("STM_STAFF_ROLL", true);
    }

    if (!MR::isPreparedStageBgm() && !MR::isStageBgmGone()) {
        return;
    }

    if (MR::isGreaterStep(this, ::sStepForTitleLogoAppear)) {
        MR::unlockStageBGM();
        mMusic.start();
        setNerve(GET_NERVE(StaffRoll, StaffRollNrvTitleLogoAppear));
    }
}

void StaffRoll::exeTitleLogoAppear() {
    mMusic.step();
    if (MR::isFirstStep(this)) {
        MR::showPane(this, ::cPaneNameTitleLogo);
        MR::startPaneAnim(this, ::cPaneNameTitleLogo, "TitleLogoAppear", 0);
    }

    if (MR::isStep(this, NebulaFrameClock::stepsOfSeconds(4))) {
        setNerve(GET_NERVE(StaffRoll, StaffRollNrvTitleLogoScroll));
    }
}

void StaffRoll::exeTitleLogoScroll() {
    mMusic.step();
    if (MR::isFirstStep(this)) {
        MR::startPaneAnim(this, ::cPaneNameTitleLogo, "TitleLogoWait", 0);
        mPicture->appear();
        mLineStep = 0;
    }

    mTitleLogoPos.y -= ::getStaffRollParam()->mScrollSpeed;

    if (mTitleLogoPos.y < -210.0f) {
        MR::hidePane(this, ::cPaneNameTitleLogo);
        setNerve(GET_NERVE(StaffRoll, StaffRollNrvLineScroll));
    }
}

void StaffRoll::exeLineScroll() {
    const StaffRollParam* pParam = ::getStaffRollParam();
    s32 screenHeight = MR::getScreenHeight();
    s32 hasRemainder = MR::mod(screenHeight - ::sEndLogoPosY, pParam->mScrollSpeed) != 0.0f;
    s32 scrollSteps = (MR::getScreenHeight() - ::sEndLogoPosY) / ::getStaffRollParam()->mScrollSpeed;
    // The end logo from the music's place (P-206): its steps played since it was let go.
    if (mMusic.step() >= 14211 - (hasRemainder + scrollSteps)) {
        setNerve(GET_NERVE(StaffRoll, StaffRollNrvEndLogoScroll));
    }
}

void StaffRoll::exeEndLogoScroll() {
    if (MR::isFirstStep(this)) {
        MR::showPane(this, ::cPaneNameTheEnd);
        MR::startPaneAnim(this, ::cPaneNameTheEnd, "AllRights", 0);
        MR::setPaneAnimFrameAndStop(this, ::cPaneNameTheEnd, 0.0f, 0);

        mEndLogoPos.y = MR::getScreenHeight();
    }

    mEndLogoPos.y -= ::getStaffRollParam()->mScrollSpeed;

    if (mEndLogoPos.y < ::sEndLogoPosY) {
        mEndLogoPos.y = ::sEndLogoPosY;

        setNerve(GET_NERVE(StaffRoll, StaffRollNrvAllRights));
    }
}

void StaffRoll::exeAllRights() {
    if (MR::isFirstStep(this)) {
        MR::startPaneAnim(this, ::cPaneNameTheEnd, "AllRights", 0);
    }

    if (MR::isStep(this, ::sStepToThankYouVoice)) {
        if (MR::isPlayerLuigi()) {
            MR::startSystemSE("SE_SY_THANK_YOU_LUIGI");
        } else {
            MR::startSystemSE("SE_SY_E3_THANK_YOU");
        }
    }

    if (MR::isPaneAnimStopped(this, ::cPaneNameTheEnd, 0)) {

        mPicture->kill();
        MR::hidePane(this, ::cPaneNameTheEnd);
        setNerve(GET_NERVE(StaffRoll, StaffRollNrvPrepareInfo));
    }
}

void StaffRoll::exePrepareInfo() {
    if (MR::isStep(this, ::sStepForPrepareInfo)) {
        setNrvNextInfo();
    }
}

void StaffRoll::exeInfoAppear() {
    const char* pMessageId = nullptr;

    if (MR::isFirstStep(this)) {
        if (isNerve(GET_NERVE(StaffRoll, StaffRollNrvInfoPictureBookAppear))) {
            pMessageId = "System_Result005";
        } else if (isNerve(GET_NERVE(StaffRoll, StaffRollNrvInfoCometAppear))) {
            pMessageId = "StaffRollInfo_Comet";
        } else if (isNerve(GET_NERVE(StaffRoll, StaffRollNrvInfoLuigiAppear))) {
            if (MR::isPlayerLuigi()) {
                pMessageId = "StaffRollInfo_FinalGalaxyOpen";
            } else {
                pMessageId = "StaffRollInfo_Luigi";
            }
        }

        MR::startSubBGM("BGM_NEW_GALAXY", false);

        if (isNerve(GET_NERVE(StaffRoll, StaffRollNrvInfoLuigiAppear)) && !MR::isPlayerLuigi()) {
            MR::startSystemSE("SE_SY_LUIGI_MODE_APPEAR");
        }

        mInfo->setMessage(pMessageId);
        mInfo->setCenter(true);
        mInfo->appearWithButtonLayout();
    }

    if (!MR::testSystemPadTriggerDecide()) {
        return;
    }

    MR::startSystemSE("SE_SY_TALK_OK");

    if (isNerve(GET_NERVE(StaffRoll, StaffRollNrvInfoPictureBookAppear))) {
        setNerve(GET_NERVE(StaffRoll, StaffRollNrvInfoPictureBookDisappear));
    } else if (isNerve(GET_NERVE(StaffRoll, StaffRollNrvInfoCometAppear))) {
        setNerve(GET_NERVE(StaffRoll, StaffRollNrvInfoCometDisappear));
    } else if (isNerve(GET_NERVE(StaffRoll, StaffRollNrvInfoLuigiAppear))) {
        setNerve(GET_NERVE(StaffRoll, StaffRollNrvInfoLuigiDisappear));
    }
}

void StaffRoll::exeInfoDisappear() {
    if (MR::isFirstStep(this)) {
        mInfo->disappear();
    }

    if (MR::isDead(mInfo)) {
        setNrvNextInfo();
    }
}

void StaffRoll::exePause() {
    if (MR::isFirstStep(this)) {
        MR::endDemo(this, ::cStaffRollDemoName);
        MR::offPlayerControl();
        MR::deactivateDefaultGameLayout();
    }
}

void StaffRoll::exeRestart() {
    if (MR::tryStartDemo(this, ::cStaffRollDemoName)) {
        setNrvNextInfo();
    }
}

void StaffRoll::exePrepareSave() {
    if (MR::isFirstStep(this)) {
        MR::endDemo(this, ::cStaffRollDemoName);
        MR::offPlayerControl();
    }

    if (MR::tryStartDemoWithoutCinemaFrameValidHandPointerFinger(this, ::cSaveAfterStaffRollDemoName)) {
        setNerve(GET_NERVE(StaffRoll, StaffRollNrvSave));
    }
}

void StaffRoll::exeSave() {
    if (MR::isFirstStep(this)) {
        GameSequenceFunction::startGameDataSaveSequence(true, false);
    }

    if (GameSequenceFunction::isActiveSaveDataHandleSequence()) {
        return;
    }

    MR::endDemo(this, ::cSaveAfterStaffRollDemoName);
    MR::offPlayerControl();
    MR::deactivateDefaultGameLayout();
    setNerve(GET_NERVE(StaffRoll, StaffRollNrvEnd));
}

void StaffRoll::exeEnd() {
}

void StaffRoll::movement() {
    if (!MR::isExecuteCalcAnimLayout(this)) {
        return;
    }

    mInfo->movement();
    mPicture->movement();

    for (s32 i = 0; i < mLineNum; i++) {
        mLine[i]->movement();
    }

    LayoutActor::movement();
    tryGenerateLine();
}

void StaffRoll::calcAnim() {
    mInfo->calcAnim();
    mPicture->calcAnim();

    for (s32 i = 0; i < mLineNum; i++) {
        mLine[i]->calcAnim();
    }

    LayoutActor::calcAnim();
}

void StaffRoll::draw() const {
    if (MR::isDead(this)) {
        return;
    }

    NebulaColor8 fillColor = {0, 0, 0, 0};

    MR::fillScreen(fillColor);
    mInfo->draw();
    mPicture->draw();

    for (s32 i = 0; i < mLineNum; i++) {
        mLine[i]->draw();
    }

    LayoutActor::draw();
}

void StaffRoll::setNrvNextInfo() {
    if (isNerve(GET_NERVE(StaffRoll, StaffRollNrvPrepareInfo))) {
        setNerve(GET_NERVE(StaffRoll, StaffRollNrvPauseForEndingMovie));
    } else if (!MR::isOnGameEventFlagViewNormalEnding() && isNerve(GET_NERVE(StaffRoll, StaffRollNrvRestart))) {
        setNerve(GET_NERVE(StaffRoll, StaffRollNrvInfoPictureBookAppear));
    } else if (isNerve(GET_NERVE(StaffRoll, StaffRollNrvInfoPictureBookDisappear))) {
        MR::onGameEventFlagViewNormalEnding();
        setNerve(GET_NERVE(StaffRoll, StaffRollNrvInfoCometAppear));
    } else if (!MR::isOnGameEventFlagViewCompleteEnding() && MR::isStarCompleteAllGalaxy()) {
        setNerve(GET_NERVE(StaffRoll, StaffRollNrvInfoLuigiAppear));
        MR::onGameEventFlagViewCompleteEnding();
    } else {
        setNerve(GET_NERVE(StaffRoll, StaffRollNrvPrepareSave));
    }
}

bool StaffRoll::tryGenerateLine() {
    f32 lineLeading;

    if (mLineStep == -1) {
        return false;
    }

    if (mLineStep == 0) {
        makeLine();

        mMsgLine++;
    }

    mLineStep++;

    if (isNextLineEmpty()) {
        lineLeading = ::getStaffRollParam()->mEmptyLineLeading;
    } else {
        lineLeading = ::getStaffRollParam()->mLineLeading;
    }

    if (mLineStep * ::getStaffRollParam()->mScrollSpeed >= lineLeading) {
        if (mMsgLine < mMsgLineNum) {
            mLineStep = 0;
        } else {
            mLineStep = -1;
        }
    }

    return mLineStep - 1 == 0;
}

void StaffRoll::makeLine() {
    StaffRollLine* pLine;
    // The line's runs; its columns are its parts between '|' characters, a tag's record whole in its column.
    TextRunBuffer line;
    TextRunPos lineBegin;
    TextRunPos lineEnd;
    if (MR::findMessageLine(mMsg, mMsgLine, &lineBegin, &lineEnd)) {
        line.addRuns(mMsg, lineBegin, lineEnd);
    }
    const TextRuns text = line.view();
    MR::InlineVector< TextRunPos, 3 > begins;
    MR::InlineVector< TextRunPos, 3 > ends;
    MR::splitRuns(text, u'|', &begins, &ends);
    const s32 columnCount = ends.size();

    for (s32 i = 0; i < columnCount; i++) {
        s32 positionX = MR::getScreenWidth() / 2;
        if (columnCount == 2) {
            if (i == 0) {
                positionX -= ::sDoubleInterval;
            } else if (i == 1) {
                positionX += ::sDoubleInterval;
            }
        } else if (columnCount == 3) {
            if (i == 1) {
                positionX -= ::sTripleInterval;
            } else if (i == 2) {
                positionX += ::sTripleInterval;
            }
        }

        pLine = getDeadLineLayout();
        // Every line layout in use (a staff list with many columns or very short lines): one more (P-208).
        if (pLine == nullptr) {
            pLine = addLineLayout();
        }
        pLine->setPositionX(positionX);
        TextRunBuffer column;
        column.addRuns(text, begins[i], ends[i]);
        MR::setTextBoxMessageRecursive(pLine, ::cPaneNameText, column.view());
        pLine->appear();
    }
}

StaffRollLine* StaffRoll::getDeadLineLayout() const {
    for (s32 i = 0; i < mLineNum; i++) {
        if (MR::isDead(mLine[i])) {
            return mLine[i];
        }
    }

    return nullptr;
}

// A line layout made and held (dead until a line is shown on it); the room doubles when full.
StaffRollLine* StaffRoll::addLineLayout() {
    if (mLineNum == mLineRoom) {
        const s32 room = mLineRoom > 0 ? mLineRoom * 2 : ::cLineLayoutNumAtStart;
        StaffRollLine** pLines = new StaffRollLine*[room];
        for (s32 i = 0; i < mLineNum; i++) {
            pLines[i] = mLine[i];
        }
        delete[] mLine;
        mLine = pLines;
        mLineRoom = room;
    }

    StaffRollLine* pLine = new StaffRollLine("スタッフロール一行");
    pLine->initWithoutIter();
    mLine[mLineNum++] = pLine;
    return pLine;
}

namespace MR {
    StaffRoll* getStaffRoll() {
        return MR::getSceneObj< StaffRoll >(SceneObj_StaffRoll);
    }

    bool startStaffRoll() {
        if (!MR::isExistSceneObj(SceneObj_StaffRoll)) {
            return false;
        }
        GameSceneFunction::requestStaffRoll();
        MR::deactivateDefaultGameLayout();
        MR::offPlayerControl();
        MR::openWipeFade();
        getStaffRoll()->appear();
        return true;
    }
};  // namespace MR

