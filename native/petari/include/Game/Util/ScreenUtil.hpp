#pragma once

#include <nebula_geometry.hpp>
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/Util/SystemUtil.hpp"

struct ResTIMG;
class GameTexture;
struct TextRuns;

namespace MR {
    s32 getScreenWidth();
    // The picture's shape as shown, width / height.
    f32 getScreenAspect();
    // The picture's shape: the host latches the output's shape at each retrace, and the screen width, the camera's
    // aspect and the layout canvas follow it (wide == 0: 16:9).
    inline const NebulaDisplay& getDisplay() {
        return NebulaFrameClock::display();
    }
    inline s32 getScreenHeight() {
        return NebulaFrameClock::cScreenLines;
    }
    // The layout canvas setupDrawForLayout projects, in square units (the layouts' world matrices, the pointer's
    // layout positions): 608 * 4/3 x 456 at 16:9; a wider picture widens it, a narrower one makes it taller.
    f32 getLayoutCanvasWidth();
    f32 getLayoutCanvasHeight();
    // What a plate keeps from the screen's sides.
    s32 getScreenMargin();
    // A point of the screen as fractions of the frame.
    void convertScreenPosToFrame(Vec2f*, const Vec2f&);
    void startToCaptureScreen(const char*);
    void endToCaptureScreen(const char*);
    void captureScreenIfAllow(const char*);
    // The capture's target opened for a view drawn into it, when the capture at `pName`'s place would take the frame.
    bool beginCaptureScreenTargetIfAllow(const char* pName);
    void endCaptureScreenTarget();
    const ResTIMG* getScreenResTIMG();
    // The copy of the screen as its target (R4.0): what a draw names, by id.
    const GameTexture& getScreenTexture();
    void closeWipeCircle(s32 frame = -1);
    void forceOpenWipeCircle();
    void forceCloseWipeCircle();
    void closeWipeFade(s32 frame = -1);
    void forceOpenWipeFade();
    void forceCloseWipeFade();
    void closeWipeWhiteFade(s32 frame = -1);
    void forceOpenWipeWhiteFade();
    void forceCloseWipeWhiteFade();
    bool isWipeActive();
    bool isWipeBlank();
    bool isWipeOpen();
    bool isScreenCoveredByWipe();
    void closeSystemWipeCircle(s32 frame = -1);
    void openSystemWipeFade(s32 frame = -1);
    void closeSystemWipeFade(s32 frame = -1);
    void forceOpenSystemWipeFade();
    void openSystemWipeWhiteFade(s32 frame = -1);
    void closeSystemWipeWhiteFade(s32 frame = -1);
    void forceCloseSystemWipeWhiteFade();
    void forceCloseSystemWipeFade();
    // A wipe the scene being left holds fully closed carries on as the system wipe, in its colour (white or black).
    void holdClosedSceneWipeOnSystemWipe();
    // For a scene change asked from inside a scene: false while the scene's own wipe is still closing (ask again later);
    // true otherwise, with the system wipe closed in white when no closed wipe will cover the load.
    bool coverScreenForSceneChange();
    bool isSystemWipeActive();
    void closeSystemWipeCircleWithCaptureScreen(s32 frame = -1);
    void closeSystemWipeFadeWithCaptureScreen(s32 frame = -1);
    void setWipeCircleCenterPos(const Vec3f&);
    void requestMovementOnImageEffect();
    void setImageEffectControlAuto();
    void turnOffDOFInSubjective();
    void turnOnDOFInSubjective();
    void turnOnNormalBloom();
    void turnOnDepthOfField(bool);
    void turnOffImageEffect();
    void forceOffImageEffect();
    void createNormalBloom();
    bool isNormalBloomOn();
    bool isNormalBloomForEachModel();
    void setNormalBloomIntensity(u8);
    void setNormalBloomThreshold(u8);
    void setNormalBloomBlurIntensity1(u8);
    void setNormalBloomBlurIntensity2(u8);
    void createSimpleBloom();
    void createScreenBlur();
    void createDepthOfFieldBlur();
    void setDepthOfFieldBlurIntensity(f32);
    void createCenterScreenBlur();
    void startCenterScreenBlur(s32, f32, u8, s32, s32);
    void requestPowerUpHPMeter();
    void requestForceAppearHPMeter();
    void startMissLayout();
    bool isMissLayoutAnimEnd();
    void activateDefaultGameLayout();
    void deactivateDefaultGameLayout();
    bool isActiveDefaultGameLayout();
    void forceAppearDefaultGameLayout();
    void pauseOffLensFlare();
    void tryScreenToFrameCinemaFrame();
    void tryFrameToBlankCinemaFrame();
    void tryBlankToFrameCinemaFrame();
    void tryFrameToScreenCinemaFrame();
    void forceToScreenCinemaFrame();
    void forceToFrameCinemaFrame();
    void forceToBlankCinemaFrame();
    bool isStopCinemaFrame();
    void appearInformationMessage(const char*, bool);
    void appearInformationMessageCenter(const char*, bool);
    void appearInformationMessage(const TextRuns& rMessage, bool hasButtonLayout);
    void appearInformationMessageCenter(const TextRuns& rMessage, bool hasButtonLayout);
    void setInformationMessageReplaceString(const TextRuns& rMessage, s32 argIndex);
    void disappearInformationMessage();
    bool isDeadInformationMessage();
    void appearYesNoSelector(const char*, const char*, const char*);
    bool isYesNoSelected();
    bool isYesNoSelectedYes();
    void setYesNoSelectorSE(const char*, const char*, const char*);
    void resetYesNoSelectorSE();
    void startMoviePlayer(const char*);
    void stopMoviePlayer();
    bool isActiveMoviePlayer();
    bool isMoviePlayerPlaying();
    s32 getMovieCurrentFrame();
    u32 getMovieTotalFrame();
    void setMovieVolume(f32, s32);
    void appearStarCounter();
    void disappearStarCounter();
    void forceSyncStarPieceCounter();
    void forceAppearStarPieceCounterForTicoFat();
    void disappearStarPieceCounterForTicoFat();
    void createPurpleCoinCounter();
    void validatePurpleCoinCounter();
    void requestCounterLayoutAppearanceForTicoEat(bool);
    void openWipeCircle(s32 frame = -1);
    void openWipeFade(s32 frame = -1);
    void openWipeWhiteFade(s32 frame = -1);
    void startGameOverWipe();
    void startDownWipe();
    void requestOneUp();
};  // namespace MR
