#include "Game/AudioLib/AudSystem.hpp"
#include "Game/Util/Array.hpp"
#include "Game/AudioLib/AudEffector.hpp"
#include "Game/AudioLib/AudLimitedSound.hpp"
#include "Game/AudioLib/AudParams.hpp"
#include "Game/AudioLib/AudRemixMgr.hpp"
#include "Game/AudioLib/AudSceneMgr.hpp"
#include "Game/AudioLib/AudSeStrategy.hpp"
#include "Game/AudioLib/AudSoundId.hpp"
#include "Game/AudioLib/AudSoundInfo.hpp"
#include "Game/AudioLib/AudSoundObjHolder.hpp"
#include "Game/AudioLib/AudSoundObject.hpp"
#include "Game/AudioLib/AudSystemVolumeController.hpp"
#include "Game/RhythmLib/AudChordInfo.hpp"
#include "Game/RhythmLib/AudMeObject.hpp"
#include "Game/RhythmLib/AudMePlayer.hpp"
#include "Game/RhythmLib/AudRhythmMeSystem.hpp"
#include "Game/Speaker/SpkSystem.hpp"
#include "Game/Sound/SoundAudible.hpp"
#include "Game/Sound/EffectManager.hpp"
#include "Game/Sound/SeqSource.hpp"
#include "Game/Sound/SoundStarter.hpp"
#include "Game/Sound/PlayerLink.hpp"
#include "Game/Sound/SoundParams.hpp"
#include "Game/Sound/SoundArchive.hpp"
#include "Game/Sound/SoundEngine.hpp"
#include "Game/Sound/SoundManager.hpp"
#include "Game/Sound/SoundSystem.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Util/MapUtil.hpp"
#include <nebula_geometry.hpp>
#include "Game/System/AssetFolder.hpp"
#include "Game/System/LumaGameSound.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/NebulaMods.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/System/NebulaSystemSettings.hpp"
#include "Game/System/GameAssets.hpp"

const char cSoundDataPath[] = "/AudioRes/SMR";
const char cSeqArchivePath[] = "/AudioRes/Seqs/JaiSeq";
const char cChordArchivePath[] = "/AudioRes/Info/JaiChord";
const char cMeArchivePath[] = "/AudioRes/Info/JaiMe";
const char cRemixArchivePath[] = "/AudioRes/Info/JaiRemixSeq";

AudSystem* AudSystem::msBasic;

// The beat readers: the game side and the audio thread's must have the same count.
const u32 cRhythmParsers = 3;

AudSystem* AudNewAudSystem_(SoundArchive* pSoundArchive, AssetFolder* pChordArchive, AssetFolder* pMeArchive, AssetFolder* pRemixArchive, int maxChannels) {
    AudSystem* system = new AudSystem(pSoundArchive, pChordArchive, pMeArchive, pRemixArchive);
    system->mAudience.setListenerCount(maxChannels);
    return system;
}

// The engine, then the archive's banks (the engine's before its clock runs), then the clock.
AudSystem* AudNewAudSystem(NebulaArena* pArena, AssetFolder* pSeqArchive, AssetFolder* pChordArchive, AssetFolder* pMeArchive,
                           AssetFolder* pRemixArchive) {
    NebulaArena* previous = NebulaArena::current();
    NebulaArena* soundArena = NebulaArena::create(pArena);
    soundArena->setName("sound");
    SoundSystem::create(soundArena, AudParams::outputGain);
    SoundArchive* audioData = new (soundArena, 0) SoundArchive(soundArena);
    soundArena->makeCurrent();

    audioData->load(cSoundDataPath);
    audioData->setAllWaves(AudSceneMgr::cPlayerVoiceBank);
    SoundEngine::get()->rhythm().setup(SoundEngine::get(), cRhythmParsers, soundArena);
    SoundSystem::start();

    if (pSeqArchive == nullptr && GameAssets::find(cSeqArchivePath) >= 0) {
        pSeqArchive = AssetFolder::mount(cSeqArchivePath, previous);
    }
    audioData->setSeqArchive(pSeqArchive);

    if (pChordArchive == nullptr) {
        pChordArchive = AssetFolder::mount(cChordArchivePath, soundArena);
    }

    if (pMeArchive == nullptr) {
        pMeArchive = AssetFolder::mount(cMeArchivePath, soundArena);
    }

    AudSystem* system = AudNewAudSystem_(audioData, pChordArchive, pMeArchive, pRemixArchive, 1);
    previous->makeCurrent();

    return system;
}

AudSystem::AudSystem(SoundArchive* pSoundArchive, AssetFolder* pChordArchive, AssetFolder* pMeArchive, AssetFolder* pRemixArchive)
    : mIsResetReady(), mIsReset(), mStopClock(), mIsPaused(), mIsTrigSeBlocked(), mIsLevelSeBlocked(), mSeMuteFrames(-1), mSoundArchive(pSoundArchive),
      mSystemSeObject(), mSystemMeObject(), mSceneMgr(), mRhythmMeSystem(), mRemixMgr(), mAudEffector(),
      mVolumeController(), mHomeButtonMenuState(), mHomeButtonToggleTime(-1), mPauseMenuState(), mPauseMenuToggleTime(-1),
      mIsErrorWindowOpen(), mLimitedSoundInfo(), mLimitedSoundRoom(), mSpkSystem() {
    msBasic = this;
    mLimitedSoundRoom = 2;
    mLimitedSoundInfo = new (mSoundArchive->getArena(), 0) AudLimitedSoundInfo[mLimitedSoundRoom];
    clearAllLimitedSound();

    SeqSource* effects = pSoundArchive->getEffectSource();
    if (effects != nullptr) {
        getSeMgr().setSeqDataMgr(effects);
    }
    // A category for each of the data's effect groups, at least the game's own (P-224, P-192).
    getSeMgr().setCategoryCount(pSoundArchive->getEffectGroupCount(), pSoundArchive->getArena());
    getSeqMgr().setSeqDataMgr(pSoundArchive);

    setAudience(&mAudience);
    // The scene's collision hides what is behind it. A scene without any (the title, a movie) hides nothing.
    mAudience.setBlocked([](const Vec3f& rFrom, const Vec3f& rTo) {
        if (!MR::isExistSceneObj(SceneObj_CollisionDirector)) {
            return false;
        }
        Vec3f way;
        way.sub(rTo, rFrom);
        return MR::isExistMapCollision(rFrom, way);
    });

    // Every sound's start reads the table.
    if (mSoundArchive->getSoundTable() == nullptr) {
        NEBULA_PANIC("the sound archive has no sound table");
    }
    new (mSoundArchive->getArena(), 0) AudSoundInfo();

    initCategoryArrangement();
    initVolumeSetting();

    mSoundObjHolder = new (mSoundArchive->getArena(), 0) AudSoundObjHolder(mSoundArchive->getArena(), AudParams::numInspectableSoundObj);
    mSystemSeObject = new (mSoundArchive->getArena(), 0) AudSoundObject(nullptr, 10, mSoundArchive->getArena());
    mAtmosphereSeObject = new (mSoundArchive->getArena(), 0) AudSoundObject(nullptr, 8, mSoundArchive->getArena());
    mSceneMgr = new (mSoundArchive->getArena(), 0) AudSceneMgr(mSoundArchive);
    mRhythmMeSystem = new (mSoundArchive->getArena(), 0) AudRhythmMeSystem(mSoundArchive->getArena(), cRhythmParsers, true);
    mRemixMgr = new (mSoundArchive->getArena(), 0) AudRemixMgr(mSoundArchive->getArena());
    mRemixMgr->init();
    mSeMgr.setSeCalc(&AudSeStrategy::calc);
    mAudEffector = new (mSoundArchive->getArena(), 0) AudEffector();
    mAudEffector->initFxLine();

    if (pChordArchive != nullptr) {
        mRhythmMeSystem->mChordInfo.init(pChordArchive);
    }

    if (pMeArchive != nullptr) {
        setMeResource(pMeArchive, 1, 0);
    }

    if (pRemixArchive != nullptr) {
        mRemixMgr->setRemixSeqResource(pRemixArchive->getResource(static_cast< u16 >(0)));
    }

    mSystemMeObject = new (mSoundArchive->getArena(), 0) AudMeObject(nullptr, 8, mSoundArchive->getArena());
    mSpkSystem = new (mSoundArchive->getArena(), 0) SpkSystem(mSoundArchive->getArena());
    mVolumeController = new (mSoundArchive->getArena(), 0) AudSystemVolumeController(this);
}

AudChordInfo* AudSystem::getChordInfo() {
    return &mRhythmMeSystem->mChordInfo;
}

void AudSystem::setSpeakerResource(AssetFolder* pArchive) {
    mSpkSystem->setResource(pArchive, 0, 1);
}

void AudSystem::frameWork() {
    SoundSystem::frame();
    updateHomeButtonMenu();
    updatePauseMenu();
    updateWorldHold();
    seFanfareProcess();

    if (mVolumeController != nullptr) {
        mVolumeController->update();
    }

    mBgmMgr.movement();
    mRhythmMeSystem->update();
    mRemixMgr->update();
    mAudience.beginFrame();
    updateOutputMode();  // the player's speakers or the device may have changed; sent on a change only
    SoundManager::calc();
    mixOut();
    mSoundObjHolder->update();

    if (mSpkSystem != nullptr) {
        mSpkSystem->framework();
    }

    if (mSeMuteFrames >= 0) {
        mSeMuteFrames--;
        if (mSeMuteFrames <= 0) {
            mSeMuteFrames = -1;
        }
    }

    updateLimitedSound();
    LumaGameSound::frame();
}

void AudSystem::calc() {
    if (mIsReset && mReseter.checkDone()) {
        if (!mStopClock) {
            // Everything stops; what is still ending ends over the next frames, which come back here.
            SoundManager::stop(0);
            SoundManager::calc();
            mixOut();
        }

        return;
    }

    updateOutputMode();

    SoundManager::calc();
}

bool AudSystem::startSound(SoundID soundID, SoundHandle* pHandle, const Vec3f* pPos) {
    if (NebulaMods::sHasSoundEffects) {
        soundID = NebulaMods::soundFor(soundID, mSceneMgr != nullptr && mSceneMgr->isPlayerModeLuigi());
    }

    if (mIsResetReady && soundID.getGroupID() != AudGroup_HomeSe) {
        return false;
    }

    if (NebulaMods::sWanted[NEBULA_MOD_EVENT_SOUND_START]) {
        NebulaMods::dispatch(NEBULA_MOD_EVENT_SOUND_START, static_cast< s32 >(soundID.disc()), nullptr,
                             NebulaMods::soundName(soundID));
    }

    if (mIsReset) {
        return false;
    }

    if (mSeMuteFrames >= 0 && soundID.getGroupID() != AudGroup_HomeSe && soundID.getGroupID() != AudGroup_SystemSe) {
        return false;
    }

    if (mIsTrigSeBlocked && soundID.getGroupID() != AudGroup_HomeSe && soundID.getGroupID() != AudGroup_SystemSe) {
        return false;
    }

    if (isSubmitSeByVolumeSetting(soundID)) {
        return false;
    }

    if (soundID.getGroupID() != AudGroup_HomeSe && mHomeButtonMenuState != MenuState_Off) {  // only the HOME menu's own while it is up
        return false;
    }

    // A mod's sound in its place (sound.md 6), after every rule that would keep the game's from starting.
    if (LumaGameSound::replaced(soundID, pPos != nullptr ? &pPos->x : nullptr, false)) {
        return false;
    }

    if (!SoundManager::startSound(soundID, pHandle, pPos)) {
        return false;
    }

    switchToLuigi(soundID, pHandle);
    return true;
}

bool AudSystem::startLevelSound(SoundID soundID, SoundHandle* pHandle, const Vec3f* pPos) {
    if (NebulaMods::sHasSoundEffects) {
        soundID = NebulaMods::soundFor(soundID, mSceneMgr != nullptr && mSceneMgr->isPlayerModeLuigi());
    }

    if (mIsResetReady && soundID.getGroupID() != AudGroup_HomeSe) {
        return false;
    }

    if (NebulaMods::sWanted[NEBULA_MOD_EVENT_SOUND_START]) {
        NebulaMods::dispatch(NEBULA_MOD_EVENT_SOUND_START, static_cast< s32 >(soundID.disc()), nullptr,
                             NebulaMods::soundName(soundID));
    }

    if (mIsReset) {
        return false;
    }

    if (mSeMuteFrames >= 0 && soundID.getGroupID() != AudGroup_HomeSe && soundID.getGroupID() != AudGroup_SystemSe) {
        return false;
    }

    if (mIsLevelSeBlocked && soundID.getGroupID() != AudGroup_HomeSe && soundID.getGroupID() != AudGroup_SystemSe) {
        return false;
    }

    if (isSubmitSeByVolumeSetting(soundID)) {
        return false;
    }

    if (soundID.getGroupID() != AudGroup_HomeSe && mHomeButtonMenuState != MenuState_Off) {  // only the HOME menu's own while it is up
        return false;
    }

    if (LumaGameSound::replaced(soundID, pPos != nullptr ? &pPos->x : nullptr, true)) {
        return false;
    }

    if (!SoundStarter::startLevelSound(soundID, pHandle, pPos)) {
        return false;
    }

    return true;
}

void AudSystem::switchToLuigi(SoundID soundID, SoundHandle* pHandle) {
    if (!mSceneMgr->isPlayerModeLuigi()) {
        return;
    }

    if (pHandle == nullptr) {
        return;
    }

    if (!pHandle->isSoundAttached()) {
        return;
    }

    if (soundID.getGroupID() != AudGroup_VoiceSe) {
        return;
    }

    PlayerLink* player = pHandle->mSound->getPlayer();
    if (player != nullptr) {
        player->writePort(PlayerLink::root(), 12, 20);
    }
}

bool AudSystem::isSubmitSeByVolumeSetting(SoundID soundID) {
    if (mVolumeController == nullptr) {
        return false;
    }

    if (mVolumeController->mCurrVolumeSet < 3 && mVolumeController->mCurrVolumeSet >= 1) {
        switch (soundID.disc()) {
        case SE_SY_TIMER_A_2:
        case SE_SY_TIMER_A_1:
        case SE_SY_TIMER_A_0:
            return true;
        }

        return false;
    }

    return false;
}

void AudSystem::updateOutputMode() {
    switch (NebulaSystemSettings::soundMode()) {
    case NebulaSystemSettings::SoundModeMono:
        SoundSystem::setOutputMode(0);
        break;
    case NebulaSystemSettings::SoundModeStereo:
        SoundSystem::setOutputMode(1);
        break;
    case NebulaSystemSettings::SoundModeSurround:
        SoundSystem::setOutputMode(2);
        break;
    }
}

void AudSystem::preProcessToReset() {
    mSeqMgr.stop(0);
    mStreamMgr.stop(0);
    mBgmMgr.clearLastBGM(AudBgmMgr::BgmType_Stage);
    mBgmMgr.clearLastBGM(AudBgmMgr::BgmType_Sub);
    mBgmMgr.clearNextBGM(AudBgmMgr::BgmType_Stage);
    mBgmMgr.clearNextBGM(AudBgmMgr::BgmType_Sub);

    if (mRhythmMeSystem != nullptr) {
        mRhythmMeSystem->mMeMgr->stopAll(-2);
    }

    mIsResetReady = true;
}

// `time` in game steps (60 a second): the reset's fade in sound ticks (400 a second), rounded to the nearest (AU4).
// 7 ticks a step (the old count) made every fade 5% longer than the picture's of the same steps: the sound ended a
// few steps after the screen at a scene change. 30 steps are 200 ticks, as the picture's half second.
void AudSystem::resetAudio(u32 time, bool stopClock) {
    mReseter.start((time * SoundEngine::cTicksPerSecond + 30u) / 60u, stopClock);
    mStopClock = stopClock;
    mIsReset = true;
}

void AudSystem::resumeReset() {
    mReseter.resume();
    initParams();
    initVolumeSetting();
    if (mVolumeController != nullptr) {
        mVolumeController->init();
    }

    mIsTrigSeBlocked = false;
    mIsLevelSeBlocked = false;
    mHomeButtonMenuState = MenuState_Off;
    mHomeButtonToggleTime = -1;
    mPauseMenuState = MenuState_Off;
    mPauseMenuToggleTime = -1;
    mIsReset = false;
    mIsResetReady = false;
    keepSettingsHold();
}

bool AudSystem::hasReset() const {
    return mIsReset && mReseter.checkDone() && (mStopClock || getNumActiveSounds() == 0);
}

void AudSystem::initSceneVolume() {
    unpause();
    if (mVolumeController != nullptr) {
        mVolumeController->init();
    }

    setSeVolumeSet(AudSystemVolumeController::VolumeSet_Normal, 0);
    mSeqMgr.getParams()->moveVolume(AudParams::masterVolBgm, 0);
    mStreamMgr.getParams()->moveVolume(AudParams::masterVolStream, 0);
    mPauseMenuState = MenuState_Off;
    mPauseMenuToggleTime = -1;
    keepSettingsHold();
}

void AudSystem::pause() {
    if (mIsPaused) {
        return;
    }

    mBgmMgr.pause();
    mRhythmMeSystem->setIdle(true);
    mIsPaused = true;
}

void AudSystem::unpause() {
    mBgmMgr.unpause();
    mRhythmMeSystem->setIdle(false);
    mIsPaused = false;
}

void AudSystem::enterHomeButtonMenu() {
    mHomeButtonMenuState = MenuState_Enter;
    mHomeButtonToggleTime = 18 + 1;
    mSeqMgr.getParams()->moveVolume(0.0f, 18);
    mStreamMgr.getParams()->moveVolume(0.0f, 18);
    setVolumeZeroForce(MenuType_HomeButtonMenu);
    setSeVolumeSet(AudSystemVolumeController::VolumeSet_HomeButtonMenu, 18);
}

void AudSystem::exitHomeButtonMenu() {
    updateOutputMode();
    mHomeButtonMenuState = MenuState_Exit;
    mHomeButtonToggleTime = 20 + 1;

    if (!isPauseMenuActive() && !mWorldHeld) {
        mSeqMgr.getParams()->moveVolume(AudParams::masterVolBgm, 20);
        mStreamMgr.getParams()->moveVolume(AudParams::masterVolStream, 18);
    }

    // A world a mod holds keeps its sound held (holdForWorld): the pause stays, now the world's.
    if (!mWorldHeld) {
        recoverSeVolumeSet(20);
    }

    if (!isPauseMenuActive() && !mIsErrorWindowOpen && !mWorldHeld) {
        unpause();
        mPausedByWorld = false;
    } else if (mWorldHeld) {
        keepWorldHold();
    }
}

void AudSystem::updateHomeButtonMenu() {
    switch (mHomeButtonMenuState) {
    case MenuState_Off:
        break;
    case MenuState_Enter:
        if (mHomeButtonToggleTime > 0 && --mHomeButtonToggleTime <= 0) {
            mHomeButtonToggleTime = -1;
            mHomeButtonMenuState = MenuState_Active;
            if (!isPauseMenuActive()) {
                pause();
            }
        }

        break;
    case MenuState_Exit:
        if (mHomeButtonToggleTime > 0 && --mHomeButtonToggleTime <= 0) {
            mHomeButtonToggleTime = -1;
            mHomeButtonMenuState = MenuState_Off;
        }

        break;
    case MenuState_Active:
        break;
    }
}

bool AudSystem::isHomeButtonMenuActive() const {
    if (mHomeButtonMenuState == MenuState_Off || mHomeButtonMenuState == MenuState_Exit) {
        return false;
    }

    return true;
}

void AudSystem::enterPauseMenu() {
    mPauseMenuState = MenuState_Enter;
    mPauseMenuToggleTime = 18 + 1;
    mSeqMgr.getParams()->moveVolume(0.0f, 18);
    mStreamMgr.getParams()->moveVolume(0.0f, 18);
    setVolumeZeroForce(MenuType_Pause);
    setSeVolumeSet(AudSystemVolumeController::VolumeSet_PauseMenu, 18);
}

// Nebula's cutscene skip (NebulaCutsceneSkip): the music and the game's sounds fade as for the pause menu, but nothing
// is paused, so a cutscene waiting for a sound to end still ends; the menu's own sounds play. They return over the
// picture's fade in (the game's 30 frames).
void AudSystem::muteForCutsceneSkip(bool mute) {
    if (mute) {
        mSeqMgr.getParams()->moveVolume(0.0f, 10);
        mStreamMgr.getParams()->moveVolume(0.0f, 10);
        setSeVolumeSet(AudSystemVolumeController::VolumeSet_PauseMenu, 10);
    } else {
        mSeqMgr.getParams()->moveVolume(AudParams::masterVolBgm, 30);
        mStreamMgr.getParams()->moveVolume(AudParams::masterVolStream, 30);
        recoverSeVolumeSet(30);
    }
}

// While the skipped cutscene runs unseen, every sound effect is silent, the system's too (its talks' page turns); they
// return with the picture.
void AudSystem::silenceSeForCutsceneSkip(bool silent) {
    mSeMgr.getParams()->moveVolume(silent ? 0.0f : AudParams::masterVolSe, silent ? 0 : 30);
}

// Quit (NebulaFileSelectButton): everything fades with the picture (the game's 30 frames).
void AudSystem::fadeOutForQuit() {
    mSeqMgr.getParams()->moveVolume(0.0f, 30);
    mStreamMgr.getParams()->moveVolume(0.0f, 30);
    mSeMgr.getParams()->moveVolume(0.0f, 30);
}

// Nebula's settings menu (NebulaSettingsMenu): as for the pause menu, the music fades out, the game's sounds end and the
// system's (the menu's own) play on; the menu stops the music once faded. On its close everything returns as it was.
// Over the pause or HOME Menu only the sound effects' volumes change, and that menu's close restores the rest.
// `stayFaded`: the music stays faded on the close, under the cutscene skip's question or its unseen run (the skip
// brings it back).
void AudSystem::holdForSettingsMenu(bool hold, bool stayFaded) {
    mSettingsHeld = hold;
    const bool otherMenu = isPauseMenuActive() || isHomeButtonMenuActive();
    if (mWorldHeld && !hold) {
        // A mod still holds the world: its sound stays held, the music the world's to pause.
        keepWorldHold();
        return;
    }
    if (hold) {
        if (!otherMenu) {
            mSeqMgr.getParams()->moveVolume(0.0f, 12);
            mStreamMgr.getParams()->moveVolume(0.0f, 12);
            setVolumeZeroForce(MenuType_Pause);
        }
        setSeVolumeSet(AudSystemVolumeController::VolumeSet_PauseMenu, 12);
        return;
    }
    if (!otherMenu && !stayFaded) {
        mSeqMgr.getParams()->moveVolume(AudParams::masterVolBgm, 20);
        mStreamMgr.getParams()->moveVolume(AudParams::masterVolStream, 20);
    }
    recoverSeVolumeSet(20);
    // The world was let go while this menu was open (holdForWorld left the world's pause to the menu's close): this menu
    // does not own a pause of its own, so it gives the music back here (J22-1).
    if (!otherMenu && mPausedByWorld) {
        mPausedByWorld = false;
        unpause();
    }
}

void AudSystem::keepSettingsHold() {
    if (!mSettingsHeld) {
        return;
    }
    mSeqMgr.getParams()->moveVolume(0.0f, 0);
    mStreamMgr.getParams()->moveVolume(0.0f, 0);
    setVolumeZeroForce(MenuType_Pause);
    setSeVolumeSet(AudSystemVolumeController::VolumeSet_PauseMenu, 0);
}

// LumaCore's world clock (services/time.md 7). Held: as for the settings menu, the music fades and then pauses, the
// game's sounds end and the system's play on. Under the pause menu, the HOME Menu or the settings menu only the flag is
// kept: that menu holds the sound already, and its close leaves it held while the flag is up. Let go: everything
// returns as it was, unless one of those menus still holds it (its close restores it).
void AudSystem::holdForWorld(bool hold) {
    if (hold == mWorldHeld) {
        return;
    }
    mWorldHeld = hold;
    const bool otherMenu = isPauseMenuActive() || isHomeButtonMenuActive() || mSettingsHeld;
    if (hold) {
        if (!otherMenu) {
            mSeqMgr.getParams()->moveVolume(0.0f, 12);
            mStreamMgr.getParams()->moveVolume(0.0f, 12);
            setVolumeZeroForce(MenuType_Pause);
            setSeVolumeSet(AudSystemVolumeController::VolumeSet_PauseMenu, 12);
            mWorldHoldTime = 12 + 1;
        }
        return;
    }
    mWorldHoldTime = -1;
    if (otherMenu) {
        return;
    }
    mSeqMgr.getParams()->moveVolume(AudParams::masterVolBgm, 20);
    mStreamMgr.getParams()->moveVolume(AudParams::masterVolStream, 20);
    recoverSeVolumeSet(20);
    if (mPausedByWorld) {
        mPausedByWorld = false;
        unpause();
    }
}

// A menu closes while a mod holds the world: the world's hold stays (the music faded, the game's sounds silent); the
// music is the world's to pause, now or at the next frame when the menu closed before its own pause (J22-2).
void AudSystem::keepWorldHold() {
    if (mIsPaused) {
        mPausedByWorld = true;
    } else {
        mWorldHoldTime = 1;
    }
}

// Each frame (frameWork): the music pauses once the hold's fade is over.
void AudSystem::updateWorldHold() {
    if (mWorldHoldTime > 0 && --mWorldHoldTime == 0) {
        mWorldHoldTime = -1;
        if (mWorldHeld && !mIsPaused) {
            pause();
            mPausedByWorld = true;
        }
    }
}

void AudSystem::exitPauseMenu() {
    mPauseMenuState = MenuState_Exit;
    mPauseMenuToggleTime = 20 + 1;
    // A world a mod holds (a rate outside 125..4000 runs the scene with its sound held): the hold stays (J22-2).
    if (mWorldHeld) {
        keepWorldHold();
        return;
    }
    mSeqMgr.getParams()->moveVolume(AudParams::masterVolBgm, 20);
    mStreamMgr.getParams()->moveVolume(AudParams::masterVolStream, 20);
    recoverSeVolumeSet(20);
    unpause();
    mPausedByWorld = false;
}

void AudSystem::updatePauseMenu() {
    switch (mPauseMenuState) {
    case MenuState_Off:
        break;
    case MenuState_Enter:
        if (mPauseMenuToggleTime > 0 && --mPauseMenuToggleTime <= 0) {
            mPauseMenuToggleTime = -1;
            mPauseMenuState = MenuState_Active;
            pause();
        }

        break;
    case MenuState_Exit:
        if (mPauseMenuToggleTime > 0 && --mPauseMenuToggleTime <= 0) {
            mPauseMenuToggleTime = -1;
            mPauseMenuState = MenuState_Off;
        }

        break;
    case MenuState_Active:
        break;
    }
}

bool AudSystem::isPauseMenuActive() const {
    if (mPauseMenuState == MenuState_Off || mPauseMenuState == MenuState_Exit) {
        return false;
    }

    return true;
}

bool AudSystem::isEnableStartSound(SoundID soundID) {
    if (mIsReset) {
        return false;
    }

    if (mIsResetReady && soundID.getGroupID() != AudGroup_HomeSe) {
        return false;
    }

    if (mSeMuteFrames >= 0 && soundID.getGroupID() != AudGroup_HomeSe && soundID.getGroupID() != AudGroup_SystemSe) {
        return false;
    }

    return true;
}

void AudSystem::pauseForErrorWindow() {
    mIsErrorWindowOpen = true;
    setVolumeZeroForce(MenuType_Error);
    mSeMgr.stop(10);
    pause();
}

void AudSystem::resumeFromErrorWindow() {
    if (!isPauseMenuActive() && !isHomeButtonMenuActive()) {
        unpause();
    }

    mIsErrorWindowOpen = false;
}

s32 AudSystem::getNumOfPlaying(SoundID soundID) {
    s32 count = 0;
    for (s32 category = 0; category < getSeMgr().getCategoryCount(); category++) {
        for (NebulaListLink< EffectSound >* it = getSeMgr().getCategory(category)->getSeList()->getFirst(); it != getSeMgr().getCategory(category)->getSeList()->getEnd();
             it = it->getNext()) {
            if (it->getObject()->mSoundID == soundID) {
                count++;
            }
        }
    }

    return count;
}

u32 AudSystem::getPlayCountMin(SoundID soundID) {
    u32 min = -1;
    for (s32 category = 0; category < getSeMgr().getCategoryCount(); category++) {
        for (NebulaListLink< EffectSound >* it = getSeMgr().getCategory(category)->getSeList()->getFirst(); it != getSeMgr().getCategory(category)->getSeList()->getEnd();
             it = it->getNext()) {
            if (it->getObject()->mSoundID == soundID) {
                if (it->getObject()->getCount() < min) {
                    min = it->getObject()->getCount();
                }
            }
        }
    }

    return min;
}

void AudSystem::setMicMtx(MtxPtr pMtx, s32 mic) {
    mAudience.getListener(mic).setMtx(pMtx);
}

const Vec3f& AudSystem::getMicPos(s32 mic) {
    return mAudience.getListener(mic).getPos();
}

void AudSystem::setFarCamera(bool isFar) {
    mAudience.mFarCamera = isFar;
}

void AudSystem::setSeVolumeSet(s32 volumeSet, u32 maxSteps) {
    if (mVolumeController != nullptr) {
        mVolumeController->setSeVolumeSetTrig(volumeSet, maxSteps);
    }
}

void AudSystem::recoverSeVolumeSet(u32 maxSteps) {
    if (mVolumeController != nullptr) {
        mVolumeController->recoverSeVolumeSet(maxSteps);
    }
}

void AudSystem::initVolumeSetting() {
    setSeVolumeSet(AudSystemVolumeController::VolumeSet_Normal, 0);
    mSeMgr.getParams()->moveVolume(AudParams::masterVolSe, 0);
    mSeqMgr.getParams()->moveVolume(AudParams::masterVolBgm, 0);
    mStreamMgr.getParams()->moveVolume(AudParams::masterVolStream, 0);
    if (mRhythmMeSystem != nullptr) {
        mRhythmMeSystem->mMeMgr->mMeVolume = 1.0f;
    }
}

void AudSystem::initCategoryArrangement() {
    CategoryArrangement arrangement;

    arrangement.mItems[0] = AudParams::arrangeSE_SY;
    arrangement.mItems[1] = AudParams::arrangeSE_PV;
    arrangement.mItems[2] = AudParams::arrangeSE_PM;
    arrangement.mItems[3] = AudParams::arrangeSE_BV;
    arrangement.mItems[4] = AudParams::arrangeSE_BM;
    arrangement.mItems[5] = AudParams::arrangeSE_OJ;
    arrangement.mItems[6] = AudParams::arrangeSE_AT;
    arrangement.mItems[7] = AudParams::arrangeSE_DM;
    arrangement.mItems[8] = AudParams::arrangeSE_EV;
    arrangement.mItems[9] = AudParams::arrangeSE_EM;
    arrangement.mItems[10] = AudParams::arrangeSE_SV;
    arrangement.mItems[11] = AudParams::arrangeSE_SM;
    arrangement.mItems[12] = AudParams::arrangeSE_RS;
    arrangement.mItems[13] = AudParams::arrangeHOMESE;

    mSeMgr.setCategoryArrangement(arrangement);
}

void AudSystem::setMeResource(AssetFolder* pArchive, u16 tableIndex, u16 seqIndex) {
    if (pArchive == nullptr) {
        return;
    }

    AssetFolder::Resource meTable;
    AssetFolder::Resource meSeq;
    pArchive->findResource(tableIndex, &meTable);
    pArchive->findResource(seqIndex, &meSeq);
    mRhythmMeSystem->mMeMgr->setMeTable(meTable.mData, meTable.mSize);
    mRhythmMeSystem->mMeMgr->setMeSeq(meSeq.mData, meSeq.mSize);
}

void AudSystem::seFanfareProcess() {
    if (mBgmMgr.mBgm[AudBgmMgr::BgmType_Stage] != nullptr) {
        switch ((mBgmMgr.mBgm[AudBgmMgr::BgmType_Stage]->getSoundID()).disc()) {
        case STM_BOSS_01_A:
        case STM_BOSS_02_A:
        case STM_BOSS_02_B:
        case STM_BOSS_03_A:
        case STM_BOSS_03_B:
        case STM_RACE_01:
        case STM_BOSS_04:
        case STM_BOSS_05_A:
        case STM_BOSS_06_A:
        case STM_BOSS_06_B:
        case STM_BOSS_01_B:
        case STM_BOSS_05_B:
        case STM_KINOPIO_TANKEN:
        case STM_BOSS_09_A:
        case STM_BOSS_09_B:
            return;
        }
    }

    if (mBgmMgr.mBgm[AudBgmMgr::BgmType_Sub] != nullptr) {
        switch ((mBgmMgr.mBgm[AudBgmMgr::BgmType_Sub]->getSoundID()).disc()) {
        case BGM_MISS:
        case BGM_GAMEOVER:
        case BGM_PINCH_1:
            mBgmMgr.volDownLevel(true);
            return;
        }
    }

    bool firstMorph = false;
    if (getNumOfPlaying(SE_SY_MORPH) != 0) {
        if (mBgmMgr.mBgm[AudBgmMgr::BgmType_Sub] != nullptr) {
            if (mBgmMgr.mBgm[AudBgmMgr::BgmType_Sub]->getSoundID() == BGM_FIRST_MORPH_B) {
                firstMorph = true;
            }
        }
    }

    if (isFanfareSePlaying()) {
        mBgmMgr.volDownLevel(firstMorph);
    }
}

bool AudSystem::isFanfareSePlaying() {
    AudSoundInfo* info = AudSoundInfo::getInstance();
    for (s32 category = 0; category < getSeMgr().getCategoryCount(); category++) {
        for (NebulaListLink< EffectSound >* it = getSeMgr().getCategory(category)->getSeList()->getFirst(); it != getSeMgr().getCategory(category)->getSeList()->getEnd();
             it = it->getNext()) {
            if (info->isFanfareSe(it->getObject()->mSoundID)) {
                return true;
            }
        }
    }

    return false;
}

void AudSystem::registerLimitedSound(SoundID soundID, s32 delay) {
    stopSoundID(soundID);

    for (u32 i = 0; i < mLimitedSoundRoom; i++) {
        if (mLimitedSoundInfo[i].mSoundID == soundID) {
            return;
        }
    }

    for (u32 i = 0; i < mLimitedSoundRoom; i++) {
        if (mLimitedSoundInfo[i].isFree()) {
            mLimitedSoundInfo[i].set(soundID, delay);
            return;
        }
    }

    const u32 full = mLimitedSoundRoom;
    mLimitedSoundInfo = MR::growArray(mLimitedSoundInfo, static_cast< s32 >(full));
    mLimitedSoundRoom = full * 2;
    mLimitedSoundInfo[full].set(soundID, delay);
}

void AudSystem::clearAllLimitedSound() {
    for (u32 i = 0; i < mLimitedSoundRoom; i++) {
        mLimitedSoundInfo[i].init();
    }
}

bool AudSystem::isRegisteredLimitedSound(SoundID soundID) {
    for (u32 i = 0; i < mLimitedSoundRoom; i++) {
        if (mLimitedSoundInfo[i].mSoundID == soundID) {
            return true;
        }
    }

    return false;
}

void AudSystem::updateLimitedSound() {
    for (u32 i = 0; i < mLimitedSoundRoom; i++) {
        mLimitedSoundInfo[i].update();
    }
}

bool AudSystem::isAlreadyPlayingSoundNear(SoundID soundID, const Vec3f* pPos, f32 range) {
    Vec3f pos;
    for (s32 category = 0; category < getSeMgr().getCategoryCount(); category++) {
        for (NebulaListLink< EffectSound >* it = getSeMgr().getCategory(category)->getSeList()->getFirst(); it != getSeMgr().getCategory(category)->getSeList()->getEnd();
             it = it->getNext()) {
            if (it->getObject()->mSoundID != soundID) {
                continue;
            }

            bool valid;
            SoundAudible* audible = it->getObject()->mAudible;
            if (audible != nullptr) {
                pos.set(audible->getPos());
                valid = true;
            } else {
                valid = false;
            }

            if (!valid) {
                continue;
            }

            Vec3f diff(0.0f);
            diff.sub(pos, *pPos);
            if (diff.length() <= range && diff.length() != 0.0f) {
                return true;
            }
        }
    }

    return false;
}

void AudSystem::setVolumeZeroForce(s32 menuType) {
    for (s32 category = 0; category < getSeMgr().getCategoryCount(); category++) {
        if (category == AudGroup_HomeSe) {
            continue;
        }

        if (menuType == MenuType_Pause && category == AudGroup_SystemSe) {
            continue;
        }

        mSeMgr.getCategory(category)->stop(18);
    }
}
