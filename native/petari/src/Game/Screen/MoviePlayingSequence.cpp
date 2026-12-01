#include "Game/Screen/MoviePlayingSequence.hpp"
#include <nebula_game_api.h>

extern "C" const NebulaHostServices* nebula_host(void);

#include "Game/System/NebulaCutsceneSkip.hpp"
#include "Game/Demo/DemoPadRumbler.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Player/MarioAccess.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Screen/MovieSubtitles.hpp"
#include "Game/Screen/MovieSubtitlesDataTable.hpp"
#include "Game/Util/EventUtil.hpp"
#include "Game/Util/PlayerInputUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/PlayerUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/SequenceUtil.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/Util/StarPointerUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/System/LumaCore.hpp"

namespace {
    /// @brief A type of screen transition.
    enum WipeType {
        WipeType_None,
        WipeType_ForceWipeFade,
        WipeType_WipeFade,
        WipeType_SystemWipeWhiteFade,
        WipeType_WipeWhiteFade,
        WipeType_ForceWipeWhiteFade,
    };

    static const MoviePlayingInfo sInfoTable[] = {
        {
            "/MovieData/PrologueA.thp",
            nullptr,
            nullptr,
            "STM_PROLOGUE_05",
            75,
            60,
            WipeType_WipeFade,
            -1,
            WipeType_ForceWipeFade,
            -1,
            WipeType_WipeFade,
            1.0f,
        },
        {
            "/MovieData/PrologueB.thp",
            nullptr,
            "HeavensDoorGalaxy",
            nullptr,
            75,
            0,
            WipeType_WipeFade,
            -1,
            WipeType_ForceWipeFade,
            -1,
            WipeType_WipeFade,
            0.92f,
        },
        {
            "/MovieData/FinalBattle.thp",
            "/MovieData/FinalBattleLuigi.thp",
            "KoopaBattleVs3Galaxy",
            nullptr,
            0,
            60,
            WipeType_WipeFade,
            -1,
            WipeType_ForceWipeFade,
            -1,
            WipeType_WipeFade,
            1.0f,
        },
        {
            "/MovieData/EpilogueA.thp",
            "/MovieData/EpilogueALuigi.thp",
            nullptr,
            nullptr,
            0,
            120,
            WipeType_SystemWipeWhiteFade,
            90,
            WipeType_WipeWhiteFade,
            180,
            WipeType_None,
            1.0f,
        },
        {
            "/MovieData/EpilogueB.thp",
            nullptr,
            nullptr,
            nullptr,
            75,
            60,
            WipeType_WipeFade,
            -1,
            WipeType_ForceWipeFade,
            -1,
            WipeType_WipeFade,
            1.0f,
        },
        {
            "/MovieData/EndingA.thp",
            "/MovieData/EndingALuigi.thp",
            nullptr,
            nullptr,
            0,
            0,
            WipeType_WipeWhiteFade,
            180,
            WipeType_ForceWipeFade,
            -1,
            WipeType_None,
            1.0f,
        },
        {
            "/MovieData/EndingB.thp",
            nullptr,
            nullptr,
            nullptr,
            240,
            60,
            WipeType_WipeFade,
            180,
            WipeType_ForceWipeFade,
            -1,
            WipeType_WipeFade,
            1.0f,
        },
    };

    void openWipe(WipeType type, s32 time) {
        switch (type) {
        case WipeType_None:
            break;
        case WipeType_ForceWipeFade:
            MR::forceOpenWipeFade();
            break;
        case WipeType_WipeFade:
            MR::openWipeFade(time);
            break;
        case WipeType_SystemWipeWhiteFade:
            MR::openSystemWipeWhiteFade(time);
            break;
        case WipeType_WipeWhiteFade:
            MR::openWipeWhiteFade(time);
            break;
        case WipeType_ForceWipeWhiteFade:
            MR::forceOpenWipeWhiteFade();
            break;
        }
    }

    void closeWipe(WipeType type, s32 time) {
        switch (type) {
        case WipeType_None:
            break;
        case WipeType_ForceWipeFade:
            MR::forceCloseWipeFade();
            break;
        case WipeType_WipeFade:
            MR::closeWipeFade(time);
            break;
        case WipeType_SystemWipeWhiteFade:
            MR::forceCloseSystemWipeWhiteFade();
            break;
        case WipeType_WipeWhiteFade:
            MR::closeWipeWhiteFade(time);
            break;
        case WipeType_ForceWipeWhiteFade:
            MR::forceCloseWipeWhiteFade();
            break;
        }
    }

    const char* getMovieName(const MoviePlayingInfo* pInfo) {
        if (MR::isPlayerLuigi() && pInfo->mMovieNameLuigi != nullptr) {
            return pInfo->mMovieNameLuigi;
        } else {
            return pInfo->mMovieName;
        }
    }
};  // namespace

namespace NrvMoviePlayingSequence {
    NEW_NERVE(HostTypeWait, MoviePlayingSequence, Wait);
    NEW_NERVE(HostTypePlayWait, MoviePlayingSequence, PlayWait);
    NEW_NERVE(HostTypePlayStart, MoviePlayingSequence, PlayStart);
    NEW_NERVE(HostTypePlay, MoviePlayingSequence, Play);
    NEW_NERVE(HostTypeCloseWipeOnPlaying, MoviePlayingSequence, CloseWipeOnPlaying);
    NEW_NERVE(HostTypeEndWait, MoviePlayingSequence, EndWait);
};  // namespace NrvMoviePlayingSequence

const char* MoviePlayingSequence::getMovieName(MoviePlayingSequence::MovieType type) {
    if (type == MovieType_PrologueA) {
        return "PrologueA";
    }

    if (type == MovieType_PrologueB) {
        return "PrologueB";
    }

    if (type == MovieType_FinalBattle) {
        return "FinalBattle";
    }

    if (type == MovieType_EpilogueA) {
        return "EpilogueA";
    }

    if (type == MovieType_EndingA) {
        return "EndingA";
    }

    if (type == MovieType_EndingB) {
        return "EndingB";
    }

    return nullptr;
}

namespace {
    inline MovieSubtitles* createSubtitles(const MoviePlayingInfo* pInfo, s32 i) {
        return new MovieSubtitles(MovieSubtitlesUtil::getSubtitlesMessageId(pInfo->mMovieName, i),
                                  MovieSubtitlesUtil::getSubtitlesAppearTime(pInfo->mMovieName, i));
    }
};  // namespace

MoviePlayingSequence::MoviePlayingSequence(const char* pName, s32 movieType)
    : LayoutActor(pName, true), mInfo(&::sInfoTable[movieType]), mSubtitles(), mPadRumbler(nullptr), mCues() {
    lumacore::setClass(this, lumacore::kClassId< MoviePlayingSequence >);
    mPadRumbler = new DemoPadRumbler(getMovieName(MovieType(movieType)));

    MR::createSceneObj(SceneObj_MoviePlayerSimple);
    MR::connectToSceneLayoutMovement(this);
    initNerve(GET_NERVE(MoviePlayingSequence, HostTypeWait));

    s32 subtitleNum = MovieSubtitlesUtil::getSubtitlesMessageNum(mInfo->mMovieName);

    if (subtitleNum > 0) {
        mSubtitles.init(subtitleNum);

        for (s32 i = 0; i < subtitleNum; i++) {
            if (MovieSubtitlesUtil::isExistSubtitles(mInfo->mMovieName, i)) {
                mSubtitles.push_back(createSubtitles(mInfo, i));
            }
        }
    }

    kill();
}

void MoviePlayingSequence::appear() {
    LayoutActor::appear();
    setNerve(GET_NERVE(MoviePlayingSequence, HostTypePlayWait));
}

void MoviePlayingSequence::kill() {
    LayoutActor::kill();
}

void MoviePlayingSequence::exeWait() {
}

void MoviePlayingSequence::exePlayWait() {
    if (MR::isFirstStep(this)) {
        // An HD replacement's decoder starts here, the play wait before the THP opens, so its first frames are ready
        // with the game's.
        const NebulaHostServices* const host = nebula_host();
        host->movie_frame(host->user, ::getMovieName(mInfo), NEBULA_MOVIE_OPENING, 0.0f, nullptr, 0, 0, 0);
        MR::startStarPointerModeDemo(this);
        MR::stopSubBGM(60);
        MR::stopStageBGM(60);
        MR::submitSE();

        bool val;

        if (mInfo->mOpenWipeType == WipeType_SystemWipeWhiteFade) {
            val = false;
        } else {
            val = mInfo->mOpenWipeType != WipeType_WipeWhiteFade;
        }

        if (val) {
            MR::forceCloseWipeFade();
        }

        if (MR::isEqualStringCase(mInfo->mMovieName, "/MovieData/PrologueA.thp")) {
            MarioAccess::readyRemoteDemo();
            MR::setPlayerPosOnGroundAndWait("リスタート");
            MR::startBckPlayer("Wait");
        }
    }

    if (MR::isStep(this, mInfo->mPlayWaitTime)) {
        setNerve(GET_NERVE(MoviePlayingSequence, HostTypePlayStart));
    }
}

void MoviePlayingSequence::exePlayStart() {
    if (MR::isFirstStep(this)) {
        MR::startMoviePlayer(::getMovieName(mInfo));
        MR::tryFrameToScreenCinemaFrame();
        mCues.reset();
    } else if (MR::isMoviePlayerPlaying()) {
        MR::setMovieVolume(0.0f, 0);
        setNerve(GET_NERVE(MoviePlayingSequence, HostTypePlay));
    }
}

void MoviePlayingSequence::exePlay() {
    if (MR::isFirstStep(this)) {
        ::openWipe(WipeType(mInfo->mOpenWipeType), mInfo->mOpenWipeTime);
    }

    if (MR::isStep(this, 3)) {
        MR::setMovieVolume(mInfo->mVolume, 50);
    }

    // The frame at the movie's place, picked in the step (MovieStream::pickFrameAtPosition): every cue it passed.
    s32 from;
    s32 to;
    if (mCues.advance(MR::getMovieCurrentFrame(), &from, &to)) {
        tryStartSubtitles(from, to);
        mPadRumbler->update(from, to);
    }

    if (trySkip()) {
        return;
    }

    if (tryEnd()) {
        return;
    }
}

// Each subtitle line whose start frame the movie passed from `from` (exclusive) to `to`.
bool MoviePlayingSequence::tryStartSubtitles(s32 from, s32 to) {
    bool started = false;
    for (MovieSubtitles** pSubtitles = mSubtitles.begin(); pSubtitles != mSubtitles.end(); pSubtitles++) {
        s32 index = pSubtitles - mSubtitles.begin();
        const s32 start = MovieSubtitlesUtil::getSubtitlesStartStep(mInfo->mMovieName, index);
        if (!MovieCueFrames::passes(from, to, start)) {
            continue;
        }

        MR::requestMovementOn(*pSubtitles);
        (*pSubtitles)->appear();
        started = true;
    }

    return started;
}

bool MoviePlayingSequence::tryEnd() {
    if (mInfo->mCloseWipeTime == -1) {
        if (!MR::isActiveMoviePlayer()) {
            ::closeWipe(WipeType(mInfo->mCloseWipeType), mInfo->mCloseWipeTime);
            setNerve(GET_NERVE(MoviePlayingSequence, HostTypeEndWait));

            return true;
        }

        return false;
    } else {
        s32 closeWipeFrame = MR::getMovieTotalFrame() - mInfo->mCloseWipeTime;

        if (closeWipeFrame <= MR::getMovieCurrentFrame()) {
            setNerve(GET_NERVE(MoviePlayingSequence, HostTypeCloseWipeOnPlaying));

            return true;
        }

        return false;
    }
}

bool MoviePlayingSequence::trySkip() {
    if (!MR::isActiveMoviePlayer()) {
        return false;
    }

    if (NebulaCutsceneSkip::takeMovieSkip()) {
        MR::stopMoviePlayer();
        MR::forceCloseWipeFade();
        setNerve(GET_NERVE(MoviePlayingSequence, HostTypeEndWait));
        return true;
    }

    if (!MR::isEqualStringCase(mInfo->mMovieName, "/MovieData/FinalBattle.thp")) {
        return false;
    }

    if (!MR::isAlreadyVisitedStage("KoopaBattleVs3Galaxy")) {
        return false;
    }

    if (!MR::isHeldJump(PLAYER_1)) {
        return false;
    }

    MR::stopMoviePlayer();
    MR::forceCloseWipeFade();
    setNerve(GET_NERVE(MoviePlayingSequence, HostTypeEndWait));

    return true;
}

void MoviePlayingSequence::exeCloseWipeOnPlaying() {
    if (MR::isFirstStep(this)) {
        ::closeWipe(WipeType(mInfo->mCloseWipeType), -1);
    }

    if (!MR::isActiveMoviePlayer()) {
        setNerve(GET_NERVE(MoviePlayingSequence, HostTypeEndWait));
    }
}

void MoviePlayingSequence::exeEndWait() {
    bool noWipe;

    if (MR::isStep(this, mInfo->mEndWaitTime)) {
        const MoviePlayingInfo* pInfo = mInfo;

        if (MR::isEqualStringCase(pInfo->mMovieName, "/MovieData/FinalBattle.thp")) {
            MR::requestStartScenarioSelect(pInfo->mStageName);
            noWipe = true;
        } else if (pInfo->mStageName != nullptr) {
            MR::requestChangeStageInGameMoving(pInfo->mStageName, 1);
            noWipe = true;
        } else {
            noWipe = false;
        }

        if (!noWipe) {
            ::openWipe(WipeType(mInfo->mEndWaitWipeType), -1);
        }

        if (mInfo->mStageBgmName != nullptr) {
            MR::startStageBGM(mInfo->mStageBgmName, 0);
        }

        if (!MR::isEqualStringCase(mInfo->mMovieName, "/MovieData/PrologueB.thp")) {
            MR::permitSE();
        }

        MR::endStarPointerMode(this);

        if (MR::isEqualStringCase(mInfo->mMovieName, "/MovieData/PrologueA.thp")) {
            MarioAccess::endRemoteDemo(nullptr);
        }

        kill();
    }
}

namespace {
    MoviePlayingSequenceHolder* getMoviePlayingSequenceHolder() {
        return MR::getSceneObj< MoviePlayingSequenceHolder >(SceneObj_MoviePlayingSequenceHolder);
    }

    MoviePlayingSequence* getMoviePlayingSequence(int idx) {
        return getMoviePlayingSequenceHolder()->getSequence(idx);
    }
};  // namespace

MoviePlayingSequenceHolder::MoviePlayingSequenceHolder(const char* pName) : NameObj(pName) {
    lumacore::setClass(this, lumacore::kClassId< MoviePlayingSequenceHolder >);
    s32 diff;

    mSequence.init(7);

    for (MoviePlayingSequence** pSequence = mSequence.begin(); pSequence != mSequence.end(); pSequence++) {
        diff = pSequence - mSequence.begin();
        const char* pMovieName = MoviePlayingSequence::getMovieName(MoviePlayingSequence::MovieType(diff));

        if (pMovieName == nullptr) {
            *pSequence = nullptr;
        } else {
            *pSequence = new MoviePlayingSequence(pMovieName, diff);
        }
    }
}

MoviePlayingSequence* MoviePlayingSequenceHolder::getSequence(int idx) const {
    // A type with no movie (or out of range) has no sequence (null).
    if (idx < 0 || idx >= static_cast< int >(mSequence.size())) {
        return nullptr;
    }

    return mSequence[idx];
}

s32 MoviePlayingSequenceHolder::getSequenceNum() const {
    return mSequence.size();
}

namespace MR {
    void createMoviePlayingSequence() {
        createSceneObj(SceneObj_MoviePlayingSequenceHolder);
    }

    void startMovie(int type) {
        MoviePlayingSequence* pSequence = ::getMoviePlayingSequence(type);

        if (pSequence != nullptr) {
            pSequence->appear();
        }
    }

    bool isEndMovie(int type) {
        MoviePlayingSequence* pSequence = ::getMoviePlayingSequence(type);

        // No sequence never plays: it is ended.
        return pSequence == nullptr || isDead(pSequence);
    }

    void startMovieEpilogueA() {
        startMovie(MoviePlayingSequence::MovieType_EpilogueA);
    }

    void startMovieEndingA() {
        startMovie(MoviePlayingSequence::MovieType_EndingA);
    }

    void startMovieEndingB() {
        startMovie(MoviePlayingSequence::MovieType_EndingB);
    }

    bool isEndMovieEpilogueA() {
        return isEndMovie(MoviePlayingSequence::MovieType_EpilogueA);
    }

    bool isEndMovieEndingA() {
        return isEndMovie(MoviePlayingSequence::MovieType_EndingA);
    }

    bool isEndMovieEndingB() {
        return isEndMovie(MoviePlayingSequence::MovieType_EndingB);
    }

    bool isMoviePlayingOnSequence() {
        if (!isExistSceneObj(SceneObj_MoviePlayingSequenceHolder)) {
            return false;
        }

        for (int i = 0; i < ::getMoviePlayingSequenceHolder()->getSequenceNum(); i++) {
            MoviePlayingSequence* pSequence = ::getMoviePlayingSequence(i);

            if (pSequence == nullptr) {
                continue;
            }

            if (isDead(pSequence)) {
                continue;
            }

            return true;
        }

        return false;
    }
};  // namespace MR
