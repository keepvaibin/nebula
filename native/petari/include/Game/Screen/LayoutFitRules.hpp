#pragma once

#include "Game/System/NebulaFrameClock.hpp"
#include "Game/Ui/Anchor.hpp"

// Which panes of which layouts follow the picture's edges, and how (LayoutAspect.cpp resolves them by name).
namespace LayoutFit {
    // How a pane follows a canvas wider or taller than the authored 608x456 (Game/Ui/Anchor.hpp).
    using namespace Ui;
    enum {
        FitLeft = AnchorLeft,
        FitRight = AnchorRight,
        FitTop = AnchorTop,
        FitBottom = AnchorBottom,
        FitWidth = AnchorWidth,
        FitHeight = AnchorHeight,
        FitCover = AnchorCover,
        FitFrame = AnchorFrame,
        FitExtendUp = AnchorExtendUp,
        FitExtendDown = AnchorExtendDown,
        FitSlide = AnchorSlide,
        FitFlipSlide = AnchorFlipSlide,
        FitHud = AnchorHud,
    };

    struct FitRule {
        const char* mLayout;
        const char* mPane;
        u16 mFit;
        f32 mWidth = 0.0f;
        f32 mHeight = 0.0f;
    };

    // From the authored pane trees: location-adjusted panes in the outer part of the canvas follow their edge,
    // full-canvas fills span it, menus keep their centred composition. Layouts the game positions every frame
    // (balloons, map icons, pointers) are absent, and so are the panes a counter takes its place from (Position, TPosition:
    // CoinCounter, StarPieceCounter): the counter's own rule moves it, and one on both would move it twice.
    inline const FitRule cFitRules[] = {
        {"AllStarList", "PicBG", FitWidth | FitHeight},
        {"AllStarList", "PicBelt1", FitWidth},
        {"AllStarList", "PicBelt2", FitWidth},
        {"AllStarList", "PicBelt3", FitWidth},
        {"AllStarList", "PicBelt4Base", FitWidth},
        {"AllStarList", "PicTitleBase", FitWidth | FitExtendUp},
        {"AllStarList", "PicButtonbase", FitWidth | FitExtendDown},
        {"BackButton", "Back", FitLeft | FitBottom},
        {"BallGuidance", "BallGuidance", FitRight | FitHud},  // PlayerActionGuidance's name for it
        {"BallGuidanceReplace", "BallGuidance", FitRight | FitHud},
        {"BatteryInfo", "BatteryInfo", FitLeft | FitHud},
        {"BrosButton", "BrosButton", FitRight},
        {"CameraInfo", "CameraInfo", FitRight | FitHud},
        {"CameraInfo", "Cross", FitRight | FitHud},
        {"CoinCounter", "CoinCounter", FitRight | FitBottom | FitHud},
        {"CometScreenFilter", "PicRedComet", FitWidth | FitHeight},
        {"CometScreenFilter", "PicBlueComet", FitWidth | FitHeight},
        {"CometScreenFilter", "PicYellowComet", FitWidth | FitHeight},
        {"CometScreenFilter", "PicPurpleComet", FitWidth | FitHeight},
        {"CometScreenFilter", "PicWhiteComet", FitWidth | FitHeight},
        // The controller-lost and battery messages (GameSystemErrorWatcher): their backing covers the whole picture.
        {"ErrorMessageWindow", "BG", FitWidth | FitHeight},
        {"FileSelect", "StartButton", FitRight | FitBottom},
        {"FileSelect", "CopyButton", FitTop},
        {"FileSelect", "MiiButton", FitTop},
        {"FileSelect", "DeleteButton", FitTop},
        {"FileInfo", "FileInfo", FitTop},
        {"FileSelect", "P2ManualButton", FitRight},
        {"GalaxyDetail", "BG", FitWidth | FitHeight},
        {"GalaxyInfo", "InfoWindowUp", FitRight | FitTop},
        {"GalaxySelect", "Star", FitLeft | FitTop},
        {"GalaxySelect", "StartButton", FitRight | FitBottom},
        {"GameOver", "Color", FitWidth | FitHeight},
        {"HitPointMeter", "MoveMeter", FitRight | FitTop | FitHud},
        {"LuigiLetter", "BG", FitWidth | FitHeight},
        // LumaKit's corners for a mod's texts, counters and meters (kit.hud): they stand under, over and between the game's
        // own corner displays, and so go where those go.
        {"LumaKitHud", "CTL", FitLeft | FitTop | FitHud},
        {"LumaKitHud", "CT", FitTop | FitHud},
        {"LumaKitHud", "CTR", FitRight | FitTop | FitHud},
        {"LumaKitHud", "CL", FitLeft | FitHud},
        {"LumaKitHud", "CR", FitRight | FitHud},
        {"LumaKitHud", "CBL", FitLeft | FitBottom | FitHud},
        {"LumaKitHud", "CB", FitBottom | FitHud},
        {"LumaKitHud", "CBR", FitRight | FitBottom | FitHud},
        {"MapButton", "MapList", FitRight | FitBottom},
        {"MapGalaxyBg", "PicSmoke", FitCover},
        {"MapGalaxyBg", "PicStar", FitCover},
        {"MapGalaxyBg", "PicGrid", FitCover},
        {"MapGrandGalaxy", "Counter", FitLeft | FitTop},
        {"MapTitle", "PicTitle", FitWidth | FitExtendUp},
        {"MapTitle", "TextTitle", FitLeft | FitTop},
        {"MapTitle", "Guidance", FitRight | FitTop},
        {"MiiSelect", "BG", FitWidth | FitHeight},
        {"MiiSelect", "MiiWindow", FitSlide, 660.0f},
        {"MiiSelect", "Text", FitSlide, 660.0f},
        {"MiiSelect", "MiiPosition", FitSlide, 660.0f},
        {"MiiSelect", "Arrow", FitSlide, 660.0f},
        {"MiiSelect", "MiiGroupA", FitSlide, NebulaFrameClock::cLayoutWidth},
        {"MiiSelect", "MiiGroupB", FitSlide, NebulaFrameClock::cLayoutWidth},
        // Nebula's achievement pop-up (NebulaAchievementToast) in the bottom-right corner.
        {"NebulaAchievementToast", "InfoWindowCenter", FitRight | FitBottom},
        // The file select's Quit and Settings (NebulaFileSelectButton): its Start button in the top-left
        // and top-right corners, sliding in from above as the file select's top buttons do.
        {"NebulaQuitButton", "StartButton", FitLeft | FitTop},
        {"NebulaQuitButton", "SButton", FitFlipSlide},
        // The screenshot's card (NebulaScreenshotToast), where the achievement's is.
        {"NebulaScreenshotToast", "InfoWindowCenter", FitRight | FitBottom},
        {"NebulaSettingsButton", "StartButton", FitRight | FitTop},
        {"NebulaSettingsButton", "SButton", FitFlipSlide},
        {"P2Manual", "BG", FitWidth | FitHeight},
        {"PauseMenu", "BG", FitWidth | FitHeight},
        {"PauseMenu", "PicStagebase", FitWidth | FitExtendUp},
        {"PauseMenu", "PicStagebase1", FitWidth | FitExtendDown},
        // The pause menu's counters sit where the HUD's do, so they follow the same edges.
        {"PauseMenu", "Star", FitLeft},
        {"PauseMenu", "Mario", FitLeft},
        {"PauseMenu", "Coin", FitRight},
        {"PauseMenu", "Piece", FitRight},
        {"PeachLetter", "BG", FitWidth | FitHeight},
        {"PictureBook", "Base", FitWidth | FitHeight},
        {"PictureBook", "PicToneDown", FitWidth | FitHeight},
        {"PlayerLeft", "PlayerLeft", FitLeft | FitBottom | FitHud},
        {"PointerGuidance", "WinPointFrame1", FitFrame, 720.0f, 378.0f},
        {"PointerGuidance", "WinPointFrame2", FitFrame, 720.0f, 365.0f},
        {"PointerGuidance", "WinGuide1", FitTop},
        {"PointerGuidance", "WinGuide2", FitTop},
        {"PointerGuidance", "Guide1", FitTop},
        {"PointerGuidance", "Guide2", FitTop},
        // The guide line under the files ("Please choose a file.") sits low in the 16:9 frame: on a canvas taller than 16:9
        // (4:3, 3:2, 16:10) it follows the bottom edge, or it rises onto the files.
        {"PointerGuidance", "NPointerGuide", FitBottom},
        {"PrologueStarSteward", "FrameUp", FitWidth | FitExtendUp},
        {"PrologueStarSteward", "FrameDown", FitWidth | FitExtendDown},
        {"PrologueStarSteward", "FadeOut", FitWidth | FitHeight},
        {"PurpleCoinCounter", "PCoinCounter", FitLeft | FitBottom | FitHud},
        {"RetryButton", "BG", FitWidth | FitHeight},
        {"ScenarioSelect", "BG", FitWidth | FitHeight},
        {"ScenarioSelect", "FrameU", FitWidth | FitExtendUp},
        {"ScenarioSelect", "FrameD", FitWidth | FitExtendDown},
        {"SpinGuidance", "SpinGuidance", FitRight | FitHud},  // PlayerActionGuidance's name for it
        {"SpinGuidanceReplace", "SpinGuidance", FitRight | FitHud},
        {"StaffRollPicture", "PicBG", FitWidth | FitHeight},
        {"StaffRollTitle", "PicFlash", FitWidth | FitHeight},
        {"StarCounter", "StarCounter", FitLeft | FitTop | FitHud},
        {"StarPieceCounter", "StarPieceCounter", FitRight | FitBottom | FitHud},
        {"StarPieceCounter", "TSPiece", FitBottom | FitHud},
        {"StarPieceTargetCounter", "SPTargetCounter", FitRight | FitHud},
        {"SuddenDeathMeter", "MoveMeter", FitRight | FitTop | FitHud},
        {"SysInfoWindow", "BG", FitWidth | FitHeight},
        {"SysInfoWindowMini", "BG", FitWidth | FitHeight},
        {"TiltGuidance", "TiltGuidance", FitRight | FitHud},  // the game's name for it
        {"TiltGuidanceReplace", "TiltGuidance", FitRight | FitHud},
        // Bowser's face closing over the picture: its mask covers the canvas at every size it shrinks through.
        {"WipeKoopa", "WinKoopa", FitCover},
    };
}  // namespace LayoutFit
