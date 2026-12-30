#include "Game/System/LumaHook.hpp"
#include "Game/System/LumaLoader.hpp"
#include "Game/System/LumaContentFx.hpp"
#include "Game/System/LumaContentModel.hpp"
#include "Game/System/LumaAnim.hpp"
#include "Game/System/LumaUi.hpp"
#include "Game/System/LumaDraw.hpp"
#include "Game/System/LumaViewport.hpp"
#include "Game/System/LumaDisplay.hpp"
#include "Game/System/LumaMovie.hpp"
#include "Game/System/LumaServices.hpp"
// state
#include "Game/System/LumaState.hpp"
#include "Game/System/LumaTime.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/NebulaSaveImport.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/System/GameSystemObjHolder.hpp"
#include "Game/System/MessageHolder.hpp"
#include "Game/System/NebulaMods.hpp"
#include "Game/System/NebulaState.hpp"
#include "Game/System/NebulaLoadTrace.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Map/LightFunction.hpp"
#include "Game/Mii/MiiHead.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/NameObj/NameObjRegister.hpp"
#include "Game/Scene/GameScene.hpp"
#include "Game/Screen/HomeButtonLayout.hpp"
#include "Game/Screen/SystemWipeHolder.hpp"
#include "Game/System/AudSystemWrapper.hpp"
#include "Game/System/GameSequenceDirector.hpp"
#include "Game/System/GameSequenceFunction.hpp"
#include "Game/System/GameSystemErrorWatcher.hpp"
#include "Game/System/GameSystemFontHolder.hpp"
#include "Game/System/GameSystemFunction.hpp"
#include "Game/System/GameSystemObjHolder.hpp"
#include "Game/System/GameSystemRestartProcess.hpp"
#include "Game/System/GameSystemSceneController.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/GameFrame.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/NerveUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/SequenceUtil.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include "Game/Util/SystemUtil.hpp"
#include <Game/Ui/UiInit.hpp>
#include <NebulaGpu.h>
#include <nebula_module.h>
#include <nebula_math.h>
#include "Game/Screen/NebulaMenuFocus.hpp"
#include "Game/Screen/NebulaPrepare.hpp"
#include "Game/NPC/NebulaMiiIcons.hpp"
#include "Game/System/LumaMii.hpp"
#include "Game/Screen/NebulaSettingsMenu.hpp"
#include "Game/Screen/NebulaAchievementToast.hpp"
#include "Game/Screen/NebulaDeviceSign.hpp"
#include "Game/Screen/NebulaFrameCounter.hpp"
#include "Game/Screen/NebulaPadBattery.hpp"
#include "Game/Screen/NebulaIcons.hpp"
#include "Game/System/NebulaCutsceneSkip.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/System/GameAssets.hpp"



namespace NrvGameSystem {
    NEW_NERVE(GameSystemInitializeAudio, GameSystem, InitializeAudio);
    NEW_NERVE(GameSystemInitializeBootScene, GameSystem, InitializeBootScene);
    NEW_NERVE(GameSystemLoadSystemArchive, GameSystem, LoadSystemArchive);
    NEW_NERVE(GameSystemNormal, GameSystem, Normal);
};  // namespace NrvGameSystem

namespace {
    // The drawers GameSystem::draw calls itself, outside the object lists, each under a draw slot of its own: they pair from
    // frame to frame by it, not by the numbers of whichever object drew before them (a full-screen fill would take a pane's
    // matrix when that pane's draw count changed).
    enum { Own_Sequence, Own_CutsceneSkip, Own_ScreenPreserver, Own_SystemWipe, Own_ErrorWatcher, Own_Overlay, Own_Prepare, Own_Benchmark, Own_Settings, Own_Restart, Own_Count };
    u32 sOwnSlots[Own_Count];

    void drawOwn(u32 which) {
        Frame::setObject(sOwnSlots[which], 0);
    }
}  // namespace

// The game thread's entry; the native platform layer starts it.
extern "C" void nebula_game_main(void) {
    // Mods start here and hooks change only here (LumaCore.game_thread, docs/modding/concepts/how-nebula-loads-mods.md).
    luma::markGameThread();
    NebulaArena::create(nullptr)->setName("root");
    (void)NebulaArena::kept();  // svc.state: made before any other thread can ask for it
    NebulaState::noteSections();
    Ui::LytInit();
    Arenas::create();
    Arenas::permanent()->makeCurrent();
    SingletonHolder< GameSystem >::init();
    SingletonHolder< GameSystem >::get()->init();

    GameSystem* pGameSystem = SingletonHolder< GameSystem >::get();

    pGameSystem->drawFrame();

    while (true) {
        pGameSystem->frameLoop();
    }
}

GameSystem::GameSystem()
    : NerveExecutor("GameSystem"), mSequenceDirector(nullptr), mErrorWatcher(nullptr), mFontHolder(nullptr),
      mObjHolder(nullptr), mSceneController(nullptr), mHomeButtonLayout(nullptr),
      mSystemWipeHolder(nullptr), mIsExecuteLoadSystemArchive(false), mWasSceneHeld(false), mIsSceneResumed(false) {
}

void GameSystem::init() {
    const NebulaHostServices* const pHost = nebula_host();
    pHost->mods_start(pHost->user);
    Frame::registerPipelineList();
    Mii::registerFadedForms();  // svc.mii's faded parts (not in the cook's list)
    mObjHolder = new GameSystemObjHolder();
    mFontHolder = new GameSystemFontHolder();
    mFontHolder->createFontFromEmbeddedData();
    initNerve(GET_NERVE(GameSystem, GameSystemInitializeAudio));
    mSequenceDirector = new GameSequenceDirector();
    Frame::initDefaults();
    LightFunction::initFixedLights();
    Mii::initIconLight();
    for (u32& rSlot : sOwnSlots) {
        rSlot = Frame::newSlot();
    }
    mSceneController = new GameSystemSceneController();
    mObjHolder->init();
    mErrorWatcher = new GameSystemErrorWatcher();
    SingletonHolder< GameSystemRestartProcess >::init();
    SingletonHolder< GameSystemRestartProcess >::get()->initWithoutIter();
    mHomeButtonLayout = new HomeButtonLayout();
    setNerve(GET_NERVE(GameSystem, GameSystemInitializeAudio));
}

bool GameSystem::isExecuteLoadSystemArchive() const {
    return mIsExecuteLoadSystemArchive;
}

bool GameSystem::isDoneLoadSystemArchive() const {
    return isNerve(GET_NERVE(GameSystem, GameSystemNormal));
}

void GameSystem::startToLoadSystemArchive() {
    mIsExecuteLoadSystemArchive = true;

    Arenas::permanent()->makeCurrent();
    SingletonHolder< NameObjRegister >::get()->setCurrentHolder(mObjHolder->mObjHolder);
    setNerve(GET_NERVE(GameSystem, GameSystemLoadSystemArchive));
}

void GameSystem::exeInitializeAudio() {
    if (MR::isFirstStep(this)) {
        nebula_log("game system: opening the sound system\n");
        mObjHolder->createAudioSystem();
        nebula_log("game system: the sound system call returned\n");
    }

    updateSceneController();

    if (mObjHolder->mAudioSystem->isCreated()) {
        setNerve(GET_NERVE(GameSystem, GameSystemInitializeBootScene));
    }
}

void GameSystem::exeInitializeBootScene() {
    if (MR::isFirstStep(this)) {
        nebula_log("game system: sound system created; starting the boot scene\n");
        MR::requestChangeScene(SceneKind_Boot);
    }

    updateSceneController();
}

void GameSystem::exeLoadSystemArchive() {
    initAfterSystemArchiveLoaded();
    Arenas::permanent()->makeCurrent();
    GameSystemFunction::setSceneNameObjHolderToNameObjRegister();
    updateSceneController();
    setNerve(GET_NERVE(GameSystem, GameSystemNormal));
}

void GameSystem::exeNormal() {
    updateSceneController();
}

void GameSystem::initAfterSystemArchiveLoaded() {
    mFontHolder->createFontFromFile();
    mObjHolder->initAfterSystemArchiveLoaded();
    mHomeButtonLayout->initWithoutIter();
    mErrorWatcher->initAfterResourceLoaded();
    mSystemWipeHolder = MR::createSystemWipeHolder();
    NebulaIcons::init();
    NebulaCutsceneSkip::init();
    NebulaSettingsMenu::init();
    NebulaPrepare::init();
    NebulaBenchmarkPanel::init();
    NebulaScreenshotToast::init();
    mSceneController->initAfterSystemArchiveLoaded();
    mSequenceDirector->initAfterResourceLoaded();
}

void GameSystem::frameLoop() {
    NebulaLoadTrace::frame();
    // The frame's wait comes before its update, so the input it reads is drawn at once, not a frame later.
    NebulaFrameClock::sleepUntilFrame();
    luma::state::frameBoundary();  // svc.state: captures and restores asked for; one load when none waits
    // The world clock (services/time.md 3, 4): this frame's world steps; 1 with no mod using time.
    const u32 worldSteps = luma::time::beginFrame();
    update();
    calcAnim();
    // A rate above real time: more world steps, each with its own controls, scene update and animation; the frame's own
    // parts ran once in update(). None once the game holds the scene itself (it decided so in the first update), a scene
    // change or reset is asked, or a movie or the skip began.
    for (u32 step = 1; step < worldSteps && luma::time::canStepAgain(); step++) {
        mObjHolder->update();
        updateNerve();
        calcAnim();
    }
    // A skipped cutscene runs on unseen: more of the game's steps while they fit in this frame.
    while (NebulaCutsceneSkip::tryExtraStep()) {
        update();
        calcAnim();
    }
    mObjHolder->captureIfAllowForScreenPreserver();
    NebulaFrameClock::beginFrame();
    drawFrame();
}

void GameSystem::drawFrame() {
    // A test's `paths` line (FRAME-MODEL 2.7.3): the groups of the switched steps by the old path, or the named groups by
    // the new path too (a comparison, 2.7.4, is a second run of the same tour with that line). One list a frame.
    const NebulaHostServices* const pHost = nebula_host();
    const u32 paths = pHost->option(pHost->user, NEBULA_OPTION_RENDER_PATHS);
    const u32 newGroups = paths != 0 ? pHost->option(pHost->user, NEBULA_OPTION_RENDER_PATHS_NEW) : 0u;
    GameFrame::begin();
    if (paths == 1) {
        Frame::setPaths(0u);
    } else if (paths == 2) {
        Frame::setPaths(RenderPath::defaultNew() | newGroups);
    }
    Frame::worldSteps(luma::time::worldSteps());
    draw();
    GameFrame::end();
    luma::display::draw();  // the mods' displays, each a list of its own after the step's; one load with none
}

void GameSystem::draw() {
    // The Mii faces asked for, drawn before anything that shows one.
    NebulaMiiIcons::draw();
    // svc.xr: everything drawn from here but the scene's eyes is the headset's panel (one load with none).
    luma::viewport::frameBegin();
    mSceneController->drawScene();
    drawOwn(Own_Sequence);
    mSequenceDirector->draw();
    drawOwn(Own_CutsceneSkip);
    NebulaCutsceneSkip::draw();
    // The settings menu covers everything, the wipes too; the pointer is drawn over it.
    const bool isSettingsShown = NebulaSettingsMenu::isShown();
    if (!isSettingsShown) {
        mObjHolder->drawStarPointer();
    }
    drawOwn(Own_ScreenPreserver);
    mObjHolder->drawBeforeEndRender();

    if (mSystemWipeHolder != nullptr) {
        drawOwn(Own_SystemWipe);
        mSystemWipeHolder->draw();
    }
    // The mods' loading point: over the game's loading screen while it loads a scene.
    if (luma::draw::isLoading()) {
        luma::draw::point(LUMA_DRAW_LOADING);
    }

    drawOwn(Own_ErrorWatcher);
    mErrorWatcher->draw();
    drawOwn(Own_Overlay);
    mSceneController->drawSceneOverlay();
    drawOwn(Own_Prepare);
    NebulaPrepare::draw();
    drawOwn(Own_Benchmark);
    // A diagnostics run's start: black under its panel until its first stage shows.
    SingletonHolder< GameSystemRestartProcess >::get()->drawHoldCover();
    NebulaBenchmarkPanel::draw();
    NebulaFrameCounter::draw();
    NebulaPadBattery::draw();
    // The mods' present point: every frame shown, over the game's screens and under Nebula's settings menu.
    luma::draw::point(LUMA_DRAW_PRESENT);
    // Which mod hears or sees the player: over everything a mod draws (M-16).
    NebulaDeviceSign::draw();
    if (isSettingsShown) {
        drawOwn(Own_Settings);
        NebulaSettingsMenu::draw();
        if (NebulaSettingsMenu::isPointerShown()) {
            mObjHolder->drawStarPointer();
        }
    }
    drawOwn(Own_Restart);
    SingletonHolder< GameSystemRestartProcess >::get()->draw();
    NebulaDeviceSign::drawNotice();
    NebulaScreenshotToast::draw();
    luma::viewport::frameEnd();
}

void GameSystem::update() {
    SingletonHolder< GameSystemRestartProcess >::get()->movement();
    mSceneController->checkRequestAndChangeScene();
    mObjHolder->update();
    // A mod's menu on top (LumaUi) has the pad: the game's menus under it move no highlight (ui::frame takes the presses).
    if (luma::ui::takesControls()) {
        NebulaMenuFocus::cover();
    }
    NebulaMenuFocus::update();
    NebulaPrepare::update();
    NebulaBenchmarkPanel::update();
    NebulaSaveImport::update();  // the settings' save import's read; one load when none waits
    if (mObjHolder->mMessageHolder != nullptr) {
        mObjHolder->mMessageHolder->reloadIfAsked();  // Dev Mode's messages reload; one host call
    }
    luma::takeOutRequested();  // mods asked to be taken out (reload.md 2); one load when none is
    luma::frame();             // replaced hook lists and taken-out mods no call holds; nothing when there are none
    luma::services::frameStart();  // the services' events, then time's frame handlers; one load when nothing waits
    luma::display::frame();        // the screens', displays' and pointers' events (before ui: its screens read them)
    luma::content::fx::frame();    // the mods' open effects: their actors' ends and clipping; one load when none is open
    luma::mii::frame();    // the mods' Mii heads and library watches; one load when there are none
    luma::content::model::frame(); // the mods' attached models: their actors' ends; one load when none is attached
    luma::anim::frame();           // the mods' plays: ends, marks (animation.md 7); one load when none is going
    luma::ui::frame();    // the mods' open screens' facts (harness); one load when none is open
    luma::draw::frame();  // textures the mods freed leave the renderer; one load when none was
    luma::movie::frame(); // the mods' movie ended (its end, the scene's, another movie); one load when none plays
    NebulaMods::fire(NEBULA_MOD_EVENT_FRAME);
    NebulaSettingsMenu::update();
    NebulaIcons::update();
    // The skip's question waits under the settings menu.
    if (!NebulaSettingsMenu::isFreezingScene()) {
        NebulaCutsceneSkip::update();
    }
    mHomeButtonLayout->movement();

    if (!mHomeButtonLayout->isActive()) {
        mErrorWatcher->movement();
    }

    updateNerve();
    NebulaScreenshotToast::update();  // after the scene, whose achievement card it stands on
}

void GameSystem::updateSceneController() {
    bool isSceneUpdate = true;
    bool isResetProcessing = SingletonHolder< GameSystemRestartProcess >::get()->isActive();

    if (isResetProcessing) {
        isSceneUpdate = false;
    }

    if (mHomeButtonLayout->isActive()) {
        isSceneUpdate = false;
    }

    if (GameSystemFunction::isOccurredSystemWarning()) {
        isSceneUpdate = false;
    }

    // The cutscene skip's question and its fade out, and the settings menu, hold the scene still as the HOME Menu does
    // (a movie resumes in step after them).
    const bool isSkipPrompt = NebulaCutsceneSkip::isFreezingScene();
    // But not while a save import waits for the start's save read, which the held scene would never make (SI1).
    const bool isSettingsMenu = NebulaSettingsMenu::isFreezingScene() && !NebulaSaveImport::waitsForSaveRead();
    if (isSkipPrompt || isSettingsMenu) {
        isSceneUpdate = false;
    }
    // A frame the world clock gives no step (a mod holds the world, or a rate below real time): the scene holds as under
    // the HOME Menu, the system runs on (services/time.md 3).
    if (!luma::time::isStepAllowed()) {
        isSceneUpdate = false;
    }
    const bool isSceneHeld = mHomeButtonLayout->isActive() || GameSystemFunction::isOccurredSystemWarning() || isSkipPrompt || isSettingsMenu;
    mIsSceneResumed = mWasSceneHeld && !isSceneHeld;
    mWasSceneHeld = isSceneHeld;

    // The settings' galaxy select's names, from the game's message data, while the menu holds the scene too (P-261).
    if (isDoneLoadSystemArchive()) {
        GameScene::answerGalaxySelectNames();
    }

    if (isSceneUpdate || isResetProcessing) {
        mSequenceDirector->update();
    }

    if (isSceneUpdate || mSceneController->isFirstUpdateSceneNerveNormal()) {
        if (mSystemWipeHolder != nullptr) {
            mSystemWipeHolder->movement();
        }

        NebulaScreenshotToast::clearStanding();
        luma::time::beginStep(mSceneController->isFirstUpdateSceneNerveNormal());  // the world step counted, the mods' step handlers
        mSceneController->updateScene();
    }
    else if (isSkipPrompt && !isSettingsMenu && mSystemWipeHolder != nullptr) {
        // The skip's fade to black runs over the held scene.
        mSystemWipeHolder->movement();
    }

    if (isResetProcessing) {
        mSceneController->updateSceneDuringResetProcessing();
    }

    // After the scene: what it asked for this frame starts now, not a frame later.
    mObjHolder->updateAudioSystem();

    // A reset's own black covers the screen as a closed wipe does: the host lets go of what the scene before it drew into.
    NebulaHost::gameContext(NEBULA_CONTEXT_SCREEN_COVERED, MR::isScreenCoveredByWipe() || GameSystemFunction::isResetScreenBlack() ? 1 : 0);
    NebulaHost::gameContext(NEBULA_CONTEXT_SCENE_LOADING, mSceneController->isNerveNormal() ? 0 : 1);
}

void GameSystem::calcAnim() {
    mSceneController->calcAnimScene();

    if (mSystemWipeHolder != nullptr) {
        mSystemWipeHolder->calcAnim();
    }
}
