#include "Game/Util/TextString.hpp"
#include "Game/NPC/NebulaMiiIcons.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Screen/NebulaSettingsMenu.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Screen/ScreenCounts.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/GameSystemFunction.hpp"
#include <nebula_module.h>
#include <nebula_color_wheel.h>

#include "Game/AudioLib/AudSystem.hpp"
#include "Game/AudioLib/AudWrap.hpp"
#include "Game/Screen/LayoutActor.hpp"
#include "Game/Screen/LayoutCoreUtil.hpp"
#include "Game/Screen/LayoutManager.hpp"
#include "Game/Screen/NebulaBenchmarkSummary.hpp"
#include "Game/Screen/NebulaIcons.hpp"
#include "Game/Screen/NebulaPaneKit.hpp"
#include "Game/Screen/NebulaRichPage.hpp"
#include "Game/Screen/NebulaCardGrid.hpp"
#include "Game/Screen/NebulaModsPage.hpp"
#include "Game/Screen/NebulaRowButtons.hpp"
#include "Game/Screen/NebulaRunGraph.hpp"
#include "Game/Screen/NebulaRunPanel.hpp"
#include "Game/Screen/NebulaRunParts.hpp"
#include "Game/Screen/NebulaUi.hpp"
#include "Game/System/NebulaCutsceneSkip.hpp"
#include "Game/System/NebulaText.hpp"
#include "Game/System/PlayOptions.hpp"
#include "Game/Util/PlayerInputUtil.hpp"
#include "Game/Util/Color.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/Util/StarPointerUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/Util/MessageTag.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/SystemUtil.hpp"
#include "Game/Util/TextRunBuffer.hpp"
#include "Game/System/GameSystemObjHolder.hpp"
#include "Game/System/MessageHolder.hpp"
#include "Game/Screen/NebulaHomeMenu.hpp"
#include "Game/Screen/NebulaLauncher.hpp"
#include "Game/Screen/NebulaSettingsLayout.hpp"
#include "Game/Screen/NebulaSettingsPalette.hpp"
#include <cstdio>
#include <cstring>
#include <nebula_game_api.h>
#include <Game/Ui/Layout.hpp>
#include "Game/System/NebulaInput.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Render/RenderTexture.hpp"
#include "Game/Render/TypedDraw.hpp"
#include <nebula_cooked_texture.h>

using namespace NebulaUi;

namespace {
    // Screen units (NebulaUi::readScreen): 456 high, 810 wide at 16:9.
    using namespace NebulaSettingsPalette;
    // The inks the menu's texts and marks are drawn with now: the high-contrast set while the Accessibility page's HIGH
    // CONTRAST is on. Latched by NebulaSettingsScreen::restyle, so no picture mixes the two.
    bool sHighInks = false;
    const Inks& ink() { return inks(sHighInks); }
    using NebulaSettingsLayout::cMargin;
    using NebulaSettingsLayout::cRowGap;
    using NebulaSettingsLayout::cTabHeight;
    using NebulaSettingsLayout::cWellBarInset;
    using NebulaSettingsLayout::cWellEdge;
    using NebulaSettingsLayout::cWellPadX;
    using NebulaSettingsLayout::cWellPadY;
    using NebulaSettingsLayout::cWellRadius;
    const f32 cMaxWidth = 900.0f;  // a wide screen keeps a window that reads as one
    const f32 cMinWindowWidth = 480.0f;  // the tabs and the footer keep their shape down to this
    const f32 cReadableTextDp = 14.0f;  // a row's text on the screen, at the least, unless the player chooses otherwise
    const f32 cZoomMax = 1.8f;
    const f32 cPad = 26.0f;  // the HOME Menu's and a notice's window: its inside
    const f32 cTitleSize = 21.0f;
    const f32 cTabSize = 12.5f;
    const f32 cTabGap = 5.0f;
    const s32 cSwipeHoverFrames = 12;
    const f32 cTextSize = 13.5f;
    const f32 cHeadingSize = 12.0f;
    const f32 cFooterSize = 11.5f;
    const f32 cButtonHeight = 30.0f;
    const f32 cButtonSize = 12.5f;
    const f32 cButtonGap = 10.0f;
    const f32 cRowButtonMost = 38.0f;  // a row's own buttons (IMPORT, OPEN) and a setting's arrows, at their highest
    const f32 cRowButtonSize = 12.0f;
    const f32 cRowButtonGap = NebulaRowButtons::cGap;
    const f32 cArrowWidth = 38.0f;
    const f32 cArrowSize = 12.0f;
    const f32 cValueMin = 120.0f;  // a setting's value between its arrows, the same on every row
    const f32 cValueMax = 250.0f;
    const f32 cSliderHeight = 8.0f;  // a question's bar; its knob is the game's round button
    const f32 cBarGap = 14.0f;          // a download's text and its bar
    const f32 cRowSliderHeight = 6.0f;  // a row's slider track
    const f32 cRowButtonLeast = 18.0f;  // a row button's face on the lowest row
    const f32 cKnobSize = 32.0f;
    const f32 cSliderValue = 64.0f;  // its value after it
    const s32 cRepeatDelay = 18;     // an arrow held down: the frames before it steps again, then between steps
    const s32 cRepeatEvery = 5;
    using NebulaSettingsLayout::cEdgeDrop;
    using NebulaSettingsLayout::cRowCardInset;
    using NebulaSettingsLayout::cRowCardRadius;
    const f32 cRowButtonRadius = cRowCardRadius - cRowCardInset;  // concentric with the card's corners
    const f32 cTextAxis = cEdgeDrop * 0.5f;  // a row's words, values and track: on the middle of its buttons' faces
    const f32 cReach = 8.0f;  // how far past a button's edge above and below the pointer still has it
    // A text is never narrowed. Too long for its place it is drawn a little smaller, down to cOneLine of its size; then on
    // two lines (cTwoLines down to cLeastScale). Past that (a mod's own long name) it ends in an ellipsis.
    const f32 cOneLine = 0.88f;
    const f32 cTwoLines = 0.84f;
    const f32 cLeastScale = 0.7f;
    const f32 cMarkWidth = 4.0f;  // a changed row's mark
    const f32 cTabEnds = 24.0f;   // a page button's round ends beside its word
    const f32 cTabArrow = 20.0f;  // the room of the arrow to the pages that do not fit
    const f32 cKeyGap = 6.0f;  // a key from its word
    const f32 cBadgeScale = 1.35f;  // a controller's button: its height for the text's size
    const f32 cBadgeGap = 3.0f;
    const s32 cGlyphPad = 'C';  // the picture font's +Control Pad
    const f32 cHintGap = 18.0f;
    const f32 cQuestionWidth = 470.0f;
    const f32 cLicenseTextSize = 12.0f;
    const f32 cLicenseInset = 12.0f;  // the license's window inside the menu's
    const f32 cQuestionHeight = 180.0f;
    const f32 cQuestionMargin = 22.0f;  // the answers from the window's sides and foot
    const f32 cNoticeHeadSize = 17.0f;  // an update notice's head
    const f32 cNotesPitch = cTextSize * (1.0f + cLineSpace);  // its notes' lines, where they are drawn plain
    const f32 cQuestionRing = 6.4f;     // the window's white ring (measured), inside its edges
    // The Pair Joy-Con question: the letters L and R, the halves (its drawing, cJoyConUnit of the menu's units
    // to its each; NebulaIcons paints them), its text and its answer, as far from each other as the answer is from the
    // window's ring.
    const f32 cJoyConUnit = 3.4f;
    const f32 cJoyConGap = 5.36f;  // between the rails
    const f32 cJoyConCentre = cJoyConGap * 0.5f + NebulaIcons::cJoyConRail + NebulaIcons::cJoyConBody[0] * 0.5f;  // a body's middle
    const f32 cJoyConLetter = 1.0f;             // a letter toward its half's outer side
    const f32 cJoyConLetterGap = 6.0f;          // the letters' feet to the shoulders' tops, menu units
    const u32 cJoyConPaintAhead = 1500;         // painting the pictures a frame, us: on the Controls page
    const u32 cJoyConPaintShown = 6000;         // and on the Pair Joy-Con screen
    const f32 cHomeWidth = 340.0f;  // the HOME Menu's window: its title over its buttons, one above the other
    const f32 cHomeButtonWidth = 250.0f;
    const f32 cHomeGap = 12.0f;
    const s32 cDropFrames = 16;  // the window's drop from above, and its rise away
    const s32 cFadeFrames = 8;   // with REDUCE MOTION: the window fading in and out where it stands instead
    // A question's window fades in over the page; another screen of the same window (the send after the results, the
    // results again after it) turns in: the window goes to its new size while the new content fades in, dropping into
    // place when the screen leads on.
    const s32 cQuestionInFrames = 10;
    const s32 cTurnFrames = 14;
    const f32 cTurnDrop = 18.0f;  // menu units
    const s32 cRowsFirst = 96;  // the rows made with the screen; more when a page has more
    const s32 cTabsFirst = 8;   // the page buttons made with the screen; more when there are more pages
    const s32 cHintsMax = 3;
    const s32 cRowButtonsFirst = 6;  // the launcher's buttons made with the screen; more when a row has more
    const f32 cModsGap = 26.0f;      // the MODS page: between its two lists
    const f32 cModButtonsGap = 8.0f;  // the MODS page: between its buttons, and between their two rows
    const f32 cDragStart = 5.0f;     // how far the pointer moves something held down before it is dragged
    // A finger held still on a mod this long picks it up to move it (Android's long press, 0.4 s); moved sooner, it
    // scrolls the list.
    const s32 cPickUpFrames = 24;
    // A list let go by a flicking finger glides on, slowing as iOS's lists do (0.998 of its speed each millisecond), and
    // stops once slower than cGlideStop. A flick slower than cGlideMin does not glide; none glides faster than cGlideMax.
    // In the menu's units a second.
    const f32 cGlideDecay = 2.002f;  // -ln(0.998) * 1000: the speed's fall a second, as an exponent
    const f32 cGlideMin = 40.0f;
    const f32 cGlideStop = 12.0f;
    const f32 cGlideMax = 6000.0f;
    const f32 cEdgeScrollRows = 8.0f;  // a list under a dragged mod at its edge scrolls this many rows a second at most
    const s32 cRowChipsFirst = 48;   // the rows' buttons made with the screen; more when the rows in sight need them

    // The quit question's window and text; the game's blue for what is chosen.
    const u32 cFrameRing = NEBULA_RGBA(0xC6, 0xD3, 0xEB, 0xFF);
    const u32 cWellFill = 0xEAF1FCFF;  // an update's notes: a little fainter than a row's frame, and the line round them
    const u32 cWellLine = 0xB4C2DEFF;
    const u32 cRule = 0xB4C2DEFF;
    const u32 cTrack = 0x4A527428;
    const u32 cSliderTrack = NEBULA_RGBA(0xCB, 0xD6, 0xEB, 0xFF);
    const u32 cSliderFill = 0x6FA6EAFF;
    const u32 cRowButtonRing = 0x5CC4F0FF;
    const u32 cRowButtonEdge = 0x3E86C8FF;

    enum { FooterApply, FooterBack, FooterNum };
    enum { ChoiceNum = 4 };  // the most answers a screen shows: the launcher's four rows

    // What the hints and buttons name a key or button for. KeyPress: a row's button (IMPORT, OPEN) is pressed with
    // Space or the bottom button.
    enum { KeyApply, KeyUndo, KeyBack, KeyPage, KeyChange, KeyBind, KeyPress, KeyNum };

    // The questions the host asks over the page (NEBULA_SETTINGS_STATUS_*), with their answers: each one's word, what it
    // sends and the key or button that gives it; and when its status has two, which one its number picks.
    enum { QuestionAny, QuestionNumberOne, QuestionNumberOther, QuestionSendable, QuestionExport, QuestionNotSendable, QuestionHdrPeak,
           QuestionHdrBlack, QuestionHdrPaper, QuestionNumberBelowTwo, QuestionNumberTwo, QuestionNumberThree };
    struct Question {
        u32 mStatus;
        const char* mText;     // with {n}: the status's number
        const char* mTextOne;  // when the number is 1
        s32 mChoiceCount;
        const char* mWords[ChoiceNum];
        s32 mActions[ChoiceNum];
        s32 mKeys[ChoiceNum];
        s32 mWhen;  // QuestionAny, or for status_number 1 or another (its low 16 bits), or Send to developer shown or not
    };
    const Question cQuestions[] = {
        {NEBULA_SETTINGS_STATUS_LEAVE, "SettingsLeave", "SettingsLeaveOne", 3,
         {"SettingsChoiceApply", "SettingsChoiceDiscard", "SettingsChoiceStay"},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_REVERT, NEBULA_SETTINGS_CLOSE},
         {KeyApply, KeyUndo, KeyBack}},
        {NEBULA_SETTINGS_STATUS_KEEP_DISPLAY, "SettingsKeepDisplay", "SettingsKeepDisplayOne", 2,
         {"SettingsChoiceKeep", "SettingsChoiceUndo", nullptr},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE, 0},
         {KeyApply, KeyBack, 0}},
        {NEBULA_SETTINGS_STATUS_KEEP_INPUT, "SettingsKeepInput", "SettingsKeepInputOne", 2,
         {"SettingsChoiceKeep", "SettingsChoiceUndo", nullptr},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE, 0},
         {KeyApply, KeyBack, 0}},
        {NEBULA_SETTINGS_STATUS_DLSS_ASK, "SettingsDlssAsk", "SettingsDlssAsk", 3,
         {"SettingsChoiceDownload", "SettingsChoiceLicense", "SettingsChoiceNotNow"},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_REVERT, NEBULA_SETTINGS_CLOSE},
         {KeyApply, KeyUndo, KeyBack}},
        {NEBULA_SETTINGS_STATUS_XESS_ASK, "SettingsXessAsk", "SettingsXessAsk", 3,
         {"SettingsChoiceDownload", "SettingsChoiceLicense", "SettingsChoiceNotNow"},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_REVERT, NEBULA_SETTINGS_CLOSE},
         {KeyApply, KeyUndo, KeyBack}},
        {NEBULA_SETTINGS_STATUS_DLSS_INSTALLING, "SettingsDlssInstalling", "SettingsDlssInstalling", 1,
         {"SettingsChoiceCancel", nullptr, nullptr},
         {NEBULA_SETTINGS_CLOSE, 0, 0},
         {KeyBack, 0, 0}},
        {NEBULA_SETTINGS_STATUS_XESS_INSTALLING, "SettingsXessInstalling", "SettingsXessInstalling", 1,
         {"SettingsChoiceCancel", nullptr, nullptr},
         {NEBULA_SETTINGS_CLOSE, 0, 0},
         {KeyBack, 0, 0}},
        {NEBULA_SETTINGS_STATUS_XESS_RESTART, "SettingsXessRestart", "SettingsXessRestart", 2,
         {"SettingsChoiceRestart", "SettingsChoiceLater", nullptr},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE, 0},
         {KeyApply, KeyBack, 0}},
        {NEBULA_SETTINGS_STATUS_DENOISER_ASK, "SettingsDenoiserAsk", "SettingsDenoiserAsk", 3,
         {"SettingsChoiceDownload", "SettingsChoiceLicense", "SettingsChoiceNotNow"},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_REVERT, NEBULA_SETTINGS_CLOSE},
         {KeyApply, KeyUndo, KeyBack}},
        {NEBULA_SETTINGS_STATUS_DENOISER_INSTALLING, "SettingsDenoiserInstalling", "SettingsDenoiserInstalling", 1,
         {"SettingsChoiceCancel", nullptr, nullptr},
         {NEBULA_SETTINGS_CLOSE, 0, 0},
         {KeyBack, 0, 0}},
        {NEBULA_SETTINGS_STATUS_DENOISER_RESTART, "SettingsDenoiserRestart", "SettingsDenoiserRestart", 2,
         {"SettingsChoiceRestart", "SettingsChoiceLater", nullptr},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE, 0},
         {KeyApply, KeyBack, 0}},
        // Without an internet connection (1), or for another reason.
        {NEBULA_SETTINGS_STATUS_DENOISER_NOT_INSTALLED, "SettingsDenoiserFailed", "SettingsDenoiserOffline", 1,
         {"Diag.Ok", nullptr, nullptr},
         {NEBULA_SETTINGS_APPLY, 0, 0},
         {KeyApply, 0, 0}},
        // Its text is the page the host sends (fillTexts).
        {NEBULA_SETTINGS_STATUS_LICENSE, "SettingsLicenseLoading", "SettingsLicenseLoading", 3,
         {"SettingsChoicePrevious", "SettingsChoiceNext", "SettingsBack"},
         {NEBULA_SETTINGS_REVERT, NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE},
         {KeyUndo, KeyApply, KeyBack}},
        {NEBULA_SETTINGS_STATUS_DLSS_RESTART, "SettingsDlssRestart", "SettingsDlssRestart", 2,
         {"SettingsChoiceRestart", "SettingsChoiceLater", nullptr},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE, 0},
         {KeyApply, KeyBack, 0}},
        {NEBULA_SETTINGS_STATUS_MODS_RESTART_ASK, "SettingsModsRestartAsk", "SettingsModsRestartAsk", 2,
         {"SettingsChoiceRestart", "SettingsChoiceLater", nullptr},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE, 0},
         {KeyApply, KeyBack, 0}},
        {NEBULA_SETTINGS_STATUS_MODS_CODE_ASK, "SettingsModsCodeAsk", "SettingsModsCodeAsk", 2,
         {"SettingsChoiceAllow", "SettingsChoiceNotNow", nullptr},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE, 0},
         {KeyApply, KeyBack, 0}},
        {NEBULA_SETTINGS_STATUS_DIAGNOSTICS_ASK, "SettingsDiagnosticsAsk", "SettingsDiagnosticsAsk", 2,
         {"SettingsChoiceRestart", "SettingsChoiceNotNow", nullptr},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE, 0},
         {KeyApply, KeyBack, 0}},
        // Its text follows the halves (fillTexts).
        {NEBULA_SETTINGS_STATUS_JOYCON, "SettingsJoyConPress", "SettingsJoyConPress", 1,
         {"SettingsBack", nullptr, nullptr},
         {NEBULA_SETTINGS_CLOSE, 0, 0},
         {KeyBack, 0, 0}},
        // The phone's on-screen controls dragged over the picture: the window alone, the page under it hidden.
        {NEBULA_SETTINGS_STATUS_ARRANGE, "SettingsArrange", "SettingsArrange", 3,
         {"SettingsChoiceSave", "SettingsChoiceReset", "SettingsChoiceCancel"},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_REVERT, NEBULA_SETTINGS_CLOSE},
         {KeyApply, KeyUndo, KeyBack}},
        // A mod's description and pictures, paged as a license: its text the page the host sends, its picture under it
        // (fillTexts, placeModPicture).
        {NEBULA_SETTINGS_STATUS_MOD_ABOUT, "SettingsModPictureLoading", "SettingsModPictureLoading", 3,
         {"SettingsChoicePrevious", "SettingsChoiceNext", "SettingsBack"},
         {NEBULA_SETTINGS_REVERT, NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE},
         {KeyUndo, KeyApply, KeyBack}},
        // Sign in to RetroAchievements with a phone: what to do, the QR code under it.
        {NEBULA_SETTINGS_STATUS_RETRO_PHONE, "SettingsModPictureLoading", "SettingsModPictureLoading", 1,
         {"SettingsBack", nullptr, nullptr},
         {NEBULA_SETTINGS_CLOSE, 0, 0},
         {KeyBack, 0, 0}},
        // To the recycle bin (1) or deleted (0); a modpack with all its members, deleted (2) or to the recycle bin (3).
        {NEBULA_SETTINGS_STATUS_MOD_REMOVE_ASK, "SettingsModRemoveAsk", "SettingsModRemoveAskBin", 2,
         {"SettingsChoiceRemove", "SettingsChoiceKeep", nullptr},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE, 0},
         {KeyApply, KeyBack, 0}, QuestionNumberBelowTwo},
        {NEBULA_SETTINGS_STATUS_MOD_REMOVE_ASK, "SettingsPackRemoveAsk", "SettingsPackRemoveAsk", 2,
         {"SettingsChoiceRemove", "SettingsChoiceKeep", nullptr},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE, 0},
         {KeyApply, KeyBack, 0}, QuestionNumberTwo},
        {NEBULA_SETTINGS_STATUS_MOD_REMOVE_ASK, "SettingsPackRemoveAskBin", "SettingsPackRemoveAskBin", 2,
         {"SettingsChoiceRemove", "SettingsChoiceKeep", nullptr},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE, 0},
         {KeyApply, KeyBack, 0}, QuestionNumberThree},
        // A removed mod's kept numbers and saved data (services/mods.md 8), or a profile to delete (1): its id or name
        // above the question (fillTexts).
        {NEBULA_SETTINGS_STATUS_MOD_FORGET_ASK, "SettingsModForgetAsk", "SettingsModForgetAsk", 2,
         {"SettingsChoiceForget", "SettingsChoiceKeep", nullptr},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE, 0},
         {KeyApply, KeyBack, 0}, QuestionNumberOther},
        {NEBULA_SETTINGS_STATUS_MOD_FORGET_ASK, "SettingsProfileDeleteAsk", "SettingsProfileDeleteAsk", 2,
         {"SettingsChoiceRemove", "SettingsChoiceKeep", nullptr},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE, 0},
         {KeyApply, KeyBack, 0}, QuestionNumberOne},
        // A mod's settings back to their defaults (Reset to Defaults), the mod's name above the question.
        {NEBULA_SETTINGS_STATUS_MOD_RESET_ASK, "SettingsModResetAsk", "SettingsModResetAsk", 2,
         {"S.RESET", "SettingsChoiceCancel", nullptr},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE, 0},
         {KeyApply, KeyBack, 0}},
        // A mod's colour picker: the option's name and value over its picture, kept or put back.
        {NEBULA_SETTINGS_STATUS_MOD_COLOR, "SettingsModResetAsk", "SettingsModResetAsk", 2,
         {"SettingsChoiceApply", "SettingsChoiceCancel", nullptr},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE, 0},
         {KeyApply, KeyBack, 0}},
        // The SYSTEM page's BENCHMARK: run it, from the title (status_number 1: a file is in play, its unsaved progress
        // lost); send the last result, with What is sent where the system can show it (status_number 1). Their texts
        // are in parts (fillLongQuestion).
        {NEBULA_SETTINGS_STATUS_BENCHMARK_ASK, "SettingsBenchmarkAsk", "SettingsBenchmarkAsk", 2,
         {"S.RUN", "SettingsChoiceNotNow", nullptr},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE, 0},
         {KeyApply, KeyBack, 0}},
        {NEBULA_SETTINGS_STATUS_BENCHMARK_SEND_ASK, "Diag.Question", "Diag.Question", 3,
         {"Diag.Send", "Diag.ShowReport", "Diag.DontSend"},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_REVERT, NEBULA_SETTINGS_CLOSE},
         {KeyApply, KeyUndo, KeyBack}, QuestionNumberOne},
        {NEBULA_SETTINGS_STATUS_BENCHMARK_SEND_ASK, "Diag.Question", "Diag.Question", 2,
         {"Diag.Send", "Diag.DontSend", nullptr},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE, 0},
         {KeyApply, KeyBack, 0}, QuestionNumberOther},
        // The send under way (no answer until it ends), then how it ended (fillLongQuestion).
        {NEBULA_SETTINGS_STATUS_BENCHMARK_SENDING, "Diag.Sending", "Diag.Sending", 0,
         {nullptr, nullptr, nullptr},
         {0, 0, 0},
         {0, 0, 0}},
        {NEBULA_SETTINGS_STATUS_BENCHMARK_SENT, "Diag.Sent", "Diag.Sent", 1,
         {"Diag.Ok", nullptr, nullptr},
         {NEBULA_SETTINGS_APPLY, 0, 0},
         {KeyApply, 0, 0}},
        {NEBULA_SETTINGS_STATUS_BENCHMARK_SEND_FAILED, "Diag.Failed", "Diag.Failed", 1,
         {"Diag.Ok", nullptr, nullptr},
         {NEBULA_SETTINGS_APPLY, 0, 0},
         {KeyApply, 0, 0}},
        // The benchmark's results, paged as a license: its title and table the page the host sends (fillResults). Send
        // to developer on the newest run where it may be sent (the send question asks first), greyed once it was sent.
        {NEBULA_SETTINGS_STATUS_BENCHMARK_RESULTS, nullptr, nullptr, 3,
         {"SettingsChoicePrevious", "SettingsChoiceNext", "SettingsBack"},
         {NEBULA_SETTINGS_REVERT, NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE},
         {KeyUndo, KeyApply, KeyBack}, QuestionNotSendable},
        {NEBULA_SETTINGS_STATUS_BENCHMARK_RESULTS, nullptr, nullptr, 4,
         {"SettingsChoicePrevious", "SettingsChoiceNext", "S.SEND_TO_DEVELOPER", "SettingsBack"},
         {NEBULA_SETTINGS_REVERT, NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_PRESS, NEBULA_SETTINGS_CLOSE},
         {KeyUndo, KeyApply, KeyPress, KeyBack}, QuestionSendable},
        // Two runs compared: Export writes them to a file, greyed once it did.
        {NEBULA_SETTINGS_STATUS_BENCHMARK_RESULTS, nullptr, nullptr, 4,
         {"SettingsChoicePrevious", "SettingsChoiceNext", "S.EXPORT", "SettingsBack"},
         {NEBULA_SETTINGS_REVERT, NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_PRESS, NEBULA_SETTINGS_CLOSE},
         {KeyUndo, KeyApply, KeyPress, KeyBack}, QuestionExport},
        // The HDR calibration's steps over the game: a title and what to do, then the level over its slider
        // (fillHdr, placeHdr).
        {NEBULA_SETTINGS_STATUS_HDR_CALIBRATION, "SettingsHdrPeak", "SettingsHdrPeak", 2,
         {"SettingsChoiceNext", "SettingsChoiceCancel", nullptr},
         {NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE, 0},
         {KeyApply, KeyBack, 0}, QuestionHdrPeak},
        {NEBULA_SETTINGS_STATUS_HDR_CALIBRATION, "SettingsHdrBlack", "SettingsHdrBlack", 3,
         {"SettingsChoicePrevious", "SettingsChoiceNext", "SettingsChoiceCancel"},
         {NEBULA_SETTINGS_REVERT, NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE},
         {KeyUndo, KeyApply, KeyBack}, QuestionHdrBlack},
        {NEBULA_SETTINGS_STATUS_HDR_CALIBRATION, "SettingsHdrPaper", "SettingsHdrPaper", 3,
         {"SettingsChoicePrevious", "SettingsChoiceSave", "SettingsChoiceCancel"},
         {NEBULA_SETTINGS_REVERT, NEBULA_SETTINGS_APPLY, NEBULA_SETTINGS_CLOSE},
         {KeyUndo, KeyApply, KeyBack}, QuestionHdrPaper},
    };
    // The HDR calibration's window: under the test box (NEBULA_HDR_BOX_*), at most cHdrWidth wide so what to do takes one
    // line where the screen has the room; its title and the step's number, what to do, the level with its keys, the
    // slider and the answers, cHdrGap apart.
    const f32 cHdrWidth = 440.0f;
    const f32 cHdrValueSize = 18.0f;
    const f32 cHdrGap = 14.0f;
    // At the black step the window is shaded to this share of its light: a bright window beside a test near black makes a
    // dimming zone or the eye's adaptation hide the star early.
    const f32 cHdrBlackShade = 0.7f;
    const s32 cHdrSteps = 3;
    // The ABOUT window's pictures: the largest side every renderer takes (Vulkan's least maxImageDimension2D; Direct3D
    // and Metal take more). A larger picture is shown scaled down to it, and the log says so (P-211).
    const u32 cModPictureSideMost = 4096;
    // The benchmark's two questions: a wider window than the others, as tall as their text.
    const f32 cLongQuestionWidth = 580.0f;
    // The benchmark's results window: its title and the page's number over the page's table and, on the summary, the
    // frame rate and frame time graphs beside it (NebulaBenchmarkSummary.hpp).
    const f32 cResultsTitleSize = 19.0f;
    const f32 cResultsNumberSize = 12.0f;
    const f32 cResultsGap = 16.0f;      // the title to the page, the graph to the table, the page to the answers
    const f32 cResultsMostHigh = 1.2f;  // at most this of its width high: on a tall screen it does not stand mostly empty
    const f32 cTableSize = 13.5f;
    const f32 cTableLine = 21.0f;       // a line's height
    const f32 cTableHeadingGap = 7.0f;  // over a heading that is not its list's first line
    const f32 cTableGap = 22.0f;        // between two columns
    const f32 cTableGroupGap = NebulaBenchmarkSummary::cGutter;  // between two groups side by side; half of it one under the other
    const s32 cTableColumnsMax = 8;
    const s32 cTableLinesMax = 64;
    const s32 cTableCellsMax = 256;
    const s32 cTableCellsFirst = 48;    // the cells' boxes made with the screen; more when a page has more
    // A styled ABOUT page's panes (NebulaRichPage.hpp), made when a page first needs them: at most these, else the page is
    // drawn plain; a text pane's room in characters (a piece is a line's at most).
    const u32 cRichTextsMost = 260;
    const u32 cRichBoxesMost = 96;
    const u32 cRichOversMost = 64;
    const u32 cRichTextRoom = 320;
    const f32 cGraphNameSize = 11.5f;
    const f32 cGraphLabelSize = 9.5f;
    const f32 cGraphSwatch = 15.0f;     // a broken line's sample before its value
    const f32 cGraphSwatchGap = 4.0f;
    const s32 cQuestionNum = sizeof(cQuestions) / sizeof(cQuestions[0]);

    // The send's question and screens, which take the results window's place when asked from it.
    bool isSendScreen(u32 status) {
        return status == NEBULA_SETTINGS_STATUS_BENCHMARK_SEND_ASK || status == NEBULA_SETTINGS_STATUS_BENCHMARK_SENDING ||
               status == NEBULA_SETTINGS_STATUS_BENCHMARK_SENT || status == NEBULA_SETTINGS_STATUS_BENCHMARK_SEND_FAILED;
    }

    // A download's window, with its bar.
    bool isDownloading(u32 status) {
        return status == NEBULA_SETTINGS_STATUS_DLSS_INSTALLING || status == NEBULA_SETTINGS_STATUS_XESS_INSTALLING ||
               status == NEBULA_SETTINGS_STATUS_DENOISER_INSTALLING;
    }

    // The height of the results window, and of its send screens, `width` wide where at most `tallest` fits.
    f32 resultsHeight(f32 width, f32 tallest) {
        return width * cResultsMostHigh < tallest ? width * cResultsMostHigh : tallest;
    }

    // Whether a question asked `when` (Question*) is the one its status's `number` picks.
    bool picks(s32 when, s32 number) {
        switch (when) {
        case QuestionNumberOne:
            return (number & 0xFFFF) == 1;
        case QuestionNumberOther:
            return (number & 0xFFFF) != 1;
        case QuestionSendable:
            return (number & (NEBULA_BENCHMARK_RESULTS_SENDABLE | NEBULA_BENCHMARK_RESULTS_SENT)) != 0;
        case QuestionExport:
            return (number & (NEBULA_BENCHMARK_RESULTS_EXPORT | NEBULA_BENCHMARK_RESULTS_EXPORTED)) != 0;
        case QuestionNotSendable:
            return (number & (NEBULA_BENCHMARK_RESULTS_SENDABLE | NEBULA_BENCHMARK_RESULTS_SENT | NEBULA_BENCHMARK_RESULTS_EXPORT |
                              NEBULA_BENCHMARK_RESULTS_EXPORTED)) == 0;
        case QuestionHdrPeak:
            return (number & NEBULA_HDR_STEP_MASK) == NEBULA_HDR_STEP_PEAK;
        case QuestionHdrBlack:
            return (number & NEBULA_HDR_STEP_MASK) == NEBULA_HDR_STEP_BLACK;
        case QuestionHdrPaper:
            return (number & NEBULA_HDR_STEP_MASK) == NEBULA_HDR_STEP_PAPER_WHITE;
        case QuestionNumberBelowTwo:
            return number < 2;
        case QuestionNumberTwo:
            return number == 2;
        case QuestionNumberThree:
            return number == 3;
        default:
            return true;
        }
    }

    // The host asks one of cQuestions: NEBULA_SETTINGS_CLOSE would answer it.
    bool isAsking(u32 status) {
        for (s32 i = 0; i < cQuestionNum; i++) {
            if (cQuestions[i].mStatus == status) {
                return true;
            }
        }
        return false;
    }

    // A half of the Pair Joy-Con picture: its texture (made when the screen first shows) and its shoulder's letter.
    struct JoyConHalf {
        Picture* mPicture;
        TextBox* mLetter;
        s32 mPresses;  // its button presses as last seen (-1: not yet)
        f32 mPop;      // a press's pop, 1 at the press and down to 0
    };

    // The HOME Menu (the host's NEBULA_HOME_MENU_VIEW): its rows top to bottom, then "are you sure?" about the choice it asks
    // about (1 leave, 2 reset), answered no or yes as the game's own questions are.
    const char* const cHomeRows[] = {"HomeMenuReturn", "HomeMenuReset", "Quit"};
    const char* const cHomeAnswers[] = {"HomeMenuNo", "HomeMenuYes"};
    const s32 cHomeRowNum = sizeof(cHomeRows) / sizeof(cHomeRows[0]);
    const s32 cHomeAnswerNum = sizeof(cHomeAnswers) / sizeof(cHomeAnswers[0]);
    // Launcher mode's home screen (NEBULA_HOME_MENU_LAUNCHER_*), drawn as the HOME Menu: views with bit 16; its rows,
    // and on page 1 an update's notice ("{v}": its version) and its notes over its answers (cLauncherNotice): all three
    // with bit 18 (the install updates itself), else without Update.
    const s32 cLauncherView = 1 << 16;
    const s32 cLauncherNoticeInstall = 1 << 18;
    const char* const cLauncherNotice[] = {"LauncherInstall", "LauncherSkip", "LauncherLater"};
    const s32 cLauncherNoticeNum = sizeof(cLauncherNotice) / sizeof(cLauncherNotice[0]);
    bool isLauncherNotice(s32 view) { return view >= 0 && (view & cLauncherView) != 0 && (view >> 8 & 0xFF) != 0; }
    // In the host's order (LauncherModel::Row); without Benchmark where the view has bit 17 (the host cannot start it).
    const char* const cLauncherRows[] = {"LauncherPlay", "SettingsTitle", "LauncherBenchmark", "Quit"};
    const char* const cLauncherRowsNoBenchmark[] = {"LauncherPlay", "SettingsTitle", "Quit"};
    const s32 cLauncherRowNum = sizeof(cLauncherRows) / sizeof(cLauncherRows[0]);
    const s32 cLauncherNoBenchmark = 1 << 17;
    const s32 cLauncherVersionUnits = 64;  // the host's limits (runtime/src/ui/launcher.cpp, launcher_model.h)
    const s32 cLauncherNotesUnits = 1500;
    const s32 cLauncherNotesShift = 19;  // the notice's view: Up's and Down's steps on its notes, 8 bits (launcher_model.h)
    const s32 cLauncherScreen = (1 << cLauncherNotesShift) - (1 << 8);  // the view's bits that say what shows
    const f32 cNotesStep = cTextSize * 2.5f;  // such a step, and a notch of the wheel: about a row of the settings' list

    // One of a row's buttons: its word, whether it is unavailable, and where it was drawn.
    struct RowButton {
        MR::GrowBuffer< char16_t > mWord;
        f32 mWordWidth;  // its word's width, as its button's text measures it
        bool mOff;
        f32 mX;
        f32 mWidth;
    };

    // A text the menu fits again only when it or its room changes (fitLine): the whole text and its width, the room it was
    // fitted to (0: not yet), then as drawn: its scale, its width at it, on one line as given or broken or cut short.
    // Zeroed memory is an empty one.
    struct FitLine {
        MR::GrowBuffer< char16_t > mText;
        f32 mFullWidth;
        f32 mRoom;
        f32 mHigh;
        f32 mScale;
        f32 mWidth;
        bool mBroken;
    };

    struct Row {
        Pane* mRoot;
        Window* mFrame;  // the row as a button
        TextBox* mLabel;
        TextBox* mValue;
        Window* mRule;
        f32 mLabelWidth;
        f32 mValueWidth;
        FitLine mLabelLine;
        FitLine mValueLine;
        bool mIndented;
        s32 mOnPlace;  // the number drawn before its label (a mod on), 0 for none
        // A row of buttons: their words in the played language, those unavailable, and where each was drawn (its centre
        // and width).
        s32 mButtonCount;
        MR::GrowBuffer< RowButton > mButtons;
        u32 mButtonsVersion;  // changes with the words
        // A setting's arrows (their centres) or its slider (its track's ends), where they were drawn.
        bool mArrows;
        f32 mArrowX[2];
        f32 mSliderLeft;
        f32 mSliderRight;
        Window* mSliderTrack;
        Window* mSliderFill;
        Window* mMark;  // the player changed it and has not applied it
    };

    // A scroll bar: its thumb is dragged, its track pages (readBar).
    struct Bar {
        Window* mTrack;
        Window* mThumb;
        bool mShown;
        bool mHover;
        bool mDrag;
        f32 mX;
        f32 mTop;
        f32 mHigh;
        f32 mThumbHigh;
        f32 mThumbY;
        f32 mOver;
        f32 mGrab;  // the pointer from the thumb's middle, as it was taken
    };

    // The row's next button, its word and place empty: the room for them grows with the row's buttons.
    RowButton& addRowButton(Row& rRow) {
        const u32 had = rRow.mButtons.mRoom;
        RowButton* const pButtons = rRow.mButtons.room(static_cast< u32 >(rRow.mButtonCount) + 1);
        for (u32 i = had; i < rRow.mButtons.mRoom; i++) {
            memset(static_cast< void* >(&pButtons[i]), 0, sizeof(RowButton));
        }
        return pButtons[rRow.mButtonCount++];
    }

    // One of the buttons drawn on the rows in sight, and the row's button it is now: one of a row of buttons, a
    // setting's arrow back or on, a slider's knob.
    enum { ChipLess = -1, ChipMore = -2, ChipKnob = -3, ChipSwatch = -4 };
    struct RowChip {
        Chip mChip;    // its word (the game's button art stays hidden: its ends are a fixed pill)
        Window* mEdge;  // drawn as a box with the rows' corners: a darker edge under its face
        Window* mFace;
        s32 mRow;  // mRows' index; -1 unused
        s32 mButton;
        u32 mVersion;
        f32 mInkX;  // an arrow's ink from its middle (NebulaUi::inkOffset)
        f32 mInkY;
        Picture* mThumb;      // a Mii's face (NebulaMiiIcons) or a card's picture, made when the button first shows one
        Ui::TexMap mThumbMap;
        Picture* mOver;  // the face over a card's picture
        Ui::TexMap mOverMap;
    };

    // A key or a controller's buttons, as what the player last used shows it: the keyboard's key in words (Enter), the
    // D-pad as the game's own picture, a controller's other buttons as they look on it: its face buttons round in their
    // colours and its shoulders as pills.
    struct KeyCap {
        TextBox* mWord;  // the keyboard's key, or the D-pad
        Window* mBadges[2];
        TextBox* mLabels[2];
        s32 mBadgeCount;
        f32 mBadgeWidths[2];
        f32 mInkX[2];  // each label's ink from its middle (NebulaUi::inkOffset)
        f32 mInkY[2];
        Vec2f mLabelScales[2];
        bool mGlyph;  // mWord is the D-pad
        bool mKeyIcon;  // mWord is the keyboard's keys (NebulaIcons::keyCode)
        f32 mSize;    // the size of the text it stands with
        f32 mWidth;
    };

    // A controller's button: its label, its fill and its label's colour.
    struct PadButton {
        const char16_t* mLabel;
        u32 mFill;
        u32 mInk;
    };

    // Change, close, undo and apply on the controllers (NEBULA_SETTINGS_INPUT_XBOX for Xbox and the others, _NINTENDO,
    // _PLAYSTATION) as the host reads their buttons (Xbox's A, B, X and Y; a Switch controller's by their labels, a
    // PlayStation controller's by place): Xbox's in their colours, the others white with the window's ink; then the
    // shoulders, which turn the pages.
    const PadButton cPadFaces[3][4] = {
        {{u"A", 0x5FA83CFF, 0xFFFFFFFF}, {u"B", NEBULA_RGBA(0xD8, 0x44, 0x3A, 0xFF), 0xFFFFFFFF}, {u"X", 0x3C78D8FF, 0xFFFFFFFF}, {u"Y", 0xE6B422FF, 0x3A3A3AFF}},
        {{u"A", 0xFFFFFFFF, cText}, {u"B", 0xFFFFFFFF, cText}, {u"X", 0xFFFFFFFF, cText}, {u"Y", 0xFFFFFFFF, cText}},
        {{u"\u00D7", 0xFFFFFFFF, cText}, {u"\u25CB", 0xFFFFFFFF, cText}, {u"\u25A1", 0xFFFFFFFF, cText}, {u"\u25B3", 0xFFFFFFFF, cText}},
    };
    const char16_t* const cPadShoulders[3][2] = {{u"LB", u"RB"}, {u"L", u"R"}, {u"L1", u"R1"}};
    const PadButton cShoulders[3] = {{nullptr, 0x45474EFF, 0xFFFFFFFF}, {nullptr, 0xFFFFFFFF, cText}, {nullptr, 0xFFFFFFFF, cText}};
    const u32 cBadgeRing = 0xB4C2DEFF;  // round a white badge, as the window's rules

    // A button in the game's art with its key before its word ("Enter  Apply").
    struct Button {
        Chip mChip;
        KeyCap mKey;
        f32 mWordWidth;
        s32 mAction;
        bool mOff;  // unavailable (Apply with nothing changed, the results window's first and last pages): pale, the pointer passes over it
    };

    // A cell of the results window's table (settings_benchmark_page.h): its line and columns, its look, its width at
    // cTableSize.
    struct TableCell {
        s32 mLine;
        s32 mColumn;
        s32 mLast;  // the last column it covers: past mColumn when it spans
        bool mLeft;  // left aligned (column 0 always is, and a cell that spans), else right
        bool mHeading;
        bool mShown;  // the shown run's line
        f32 mWidth;
    };
    // The words round one of the summary's graphs: its name, which way is better, the values its two broken lines stand for,
    // its scale's values, the word for the stages and their numbers; each as wide as measured.
    struct GraphWords {
        TextBox* mName;
        TextBox* mHint;
        TextBox* mReferences[NebulaBenchmarkSummary::cReferences];
        TextBox* mTicks[NebulaBenchmarkSummary::cTicksMost];
        TextBox* mStageWord;
        TextBox* mStages[NebulaBenchmarkSummary::cStagesMost];
        f32 mNameWidth;
        f32 mHintWidth;
        f32 mReferenceWidths[NebulaBenchmarkSummary::cReferences];
        f32 mStageWidths[NebulaBenchmarkSummary::cStagesMost];
    };
    // A line of the table: it has cells in the first group (or the only one), in the second; a heading there.
    enum { LineFirst = 1, LineSecond = 2, LineFirstHeading = 4, LineSecondHeading = 8 };

    struct Hint {
        Pane* mGroup;
        KeyCap mKey;
        TextBox* mWord;
        f32 mWordWidth;
    };

    // UTF-8 (the host's text) as the game's 16-bit text, after the first `used` units of `rDst`.
    void fromUtf8(MR::Text16& rDst, u32 used, const char* pSrc) {
        MR::utf8ToText16(rDst.grow(used, used + MR::utf8ToText16(nullptr, pSrc)) + used, pSrc);
    }

    // The argument a {n}, {0}, {1}... at `s` names (past {3}: one the text has), its index; -1 when `s` is none. *pLength
    // is the token's length.
    s32 argumentAt(const char16_t* s, s32 argCount, s32* pLength) {
        if (s[0] != u'{') {
            return -1;
        }
        if (s[1] == u'n' && s[2] == u'}') {
            *pLength = 3;
            return 0;
        }
        s32 value = 0;
        s32 length = 1;
        while (s[length] >= u'0' && s[length] <= u'9' && value < 100000) {
            value = value * 10 + (s[length] - u'0');
            length++;
        }
        if (length > 1 && s[length] == u'}' && (value <= 3 || value < argCount)) {
            *pLength = length + 1;
            return value;
        }
        return -1;
    }

    // `pPattern` with each {0} to {3} (and past them, the arguments there are) as that argument and {n} as the first.
    void expand(MR::Text16& rDst, const char16_t* pPattern, const char16_t* const* ppArgs, s32 argCount) {
        char16_t* pOut = nullptr;
        for (s32 pass = 0; pass < 2; pass++) {
            u32 length = 0;
            for (const char16_t* s = pPattern; *s != 0; s++) {
                s32 tokenLength = 0;
                const s32 index = argumentAt(s, argCount, &tokenLength);
                if (index < 0) {
                    if (pOut != nullptr) {
                        pOut[length] = *s;
                    }
                    length++;
                    continue;
                }
                for (const char16_t* p = index < argCount ? ppArgs[index] : u""; *p != 0; p++) {
                    if (pOut != nullptr) {
                        pOut[length] = *p;
                    }
                    length++;
                }
                s += tokenLength - 1;
            }
            if (pass == 0) {
                pOut = rDst.room(length + 1);
            } else {
                pOut[length] = 0;
            }
        }
    }

    // NebulaText's `pId` with its {n} or {0}... as the arguments.
    __attribute__((noinline)) void getExpanded(MR::Text16& rDst, const char* pId, const char16_t* const* ppArgs, s32 argCount) {
        MR::Text16 pattern;
        getText(pattern, pId);
        expand(rDst, pattern.c_str(), ppArgs, argCount);
    }

    // NebulaText's `pId` with {n} as `number`.
    void getNumbered(MR::Text16& rDst, const char* pId, s32 number) {
        const MR::FormattedName digits("%d", static_cast< int >(number));
        MR::Text16 wide;
        fromUtf8(wide, 0, digits.c_str());
        const char16_t* const args[] = {wide.c_str()};
        getExpanded(rDst, pId, args, 1);
    }

    // A host text's entry in the played language: its NebulaText id is "S." and the text with each space as _ and each
    // number as #, and the entry names the numbers {0} to {3} in their order ("S.#_FPS" = "{0} FPS"). False when the
    // table has none.
    __attribute__((noinline)) bool lookUp(MR::Text16& rDst, const char* pText) {
        // The id has a character for each of the text's and a number is one; the numbers, each with its terminator,
        // follow one another (a run of digits and its terminator take no more units than its digits and the byte
        // after them).
        const u32 textBytes = static_cast< u32 >(strlen(pText));
        MR::FormattedName idText;
        char* const id = idText.room(textBytes + 3);
        id[0] = 'S';
        id[1] = '.';
        s32 idLength = 2;
        MR::Text16 numberText;
        char16_t* const pNumbers = numberText.room(textBytes + 2);
        MR::InlineVector< u32, 4 > starts;
        u32 used = 0;
        for (const char* p = pText; *p != 0;) {
            if (*p < '0' || *p > '9') {
                id[idLength++] = *p == ' ' ? '_' : *p;
                p++;
                continue;
            }
            starts.push_back(used);
            while ((*p >= '0' && *p <= '9') || (*p == '.' && p[1] >= '0' && p[1] <= '9')) {
                pNumbers[used++] = static_cast< char16_t >(*p);
                p++;
            }
            pNumbers[used++] = 0;
            id[idLength++] = '#';
        }
        id[idLength] = 0;
        if (!NebulaText::has(id)) {
            return false;
        }
        MR::InlineVector< const char16_t*, 4 > args;
        for (s32 i = 0; i < starts.size(); i++) {
            args.push_back(pNumbers + starts[i]);
        }
        getExpanded(rDst, id, args.begin(), args.size());
        return true;
    }

    // `pText`'s first `length` letters (no space at their end) and an ellipsis.
    void shorten(MR::Text16& rDst, const char16_t* pText, s32 length) {
        char16_t* const pDst = rDst.room(static_cast< u32 >(length) + 2);
        s32 i = 0;
        for (; i < length && pText[i] != 0; i++) {
            pDst[i] = pText[i];
        }
        while (i > 0 && pDst[i - 1] == u' ') {
            i--;
        }
        pDst[i++] = 0x2026;
        pDst[i] = 0;
    }

    // The texts fitted since the fit test (MR::checkSettingsFit) last asked: those cut short, and those still wider than
    // their room at cLeastScale (none should be).
    struct FitCount {
        u32 mCut;
        u32 mOver;
    };
    FitCount sFitCount = {0, 0};

    // How small a line `width` wide is drawn in `room`: whole when it fits, else smaller, down to cLeastScale (a line
    // wider than that was cut first: cutLine).
    f32 scaleOf(f32 width, f32 room) {
        if (width <= room || width <= 0.0f) {
            return 1.0f;
        }
        if (width * cLeastScale > room) {
            sFitCount.mOver++;
        }
        return clamp(room / width, cLeastScale, 1.0f);
    }

    Vec2f uniform(f32 scale) {
        return Vec2f(scale, scale);
    }

    // One line of a small window: `pText` in pBox, whole when it fits `room` at cLeastScale, else its longest start that
    // fits so with an ellipsis. Its width as measured.
    f32 cutLine(TextBox* pBox, const char16_t* pText, f32 room) {
        f32 width = 0.0f;
        f32 height = 0.0f;
        setText(pBox, pText);
        measure(pBox, 4000.0f, &width, &height);
        if (width * cLeastScale <= room) {
            return width;
        }
        sFitCount.mCut++;
        MR::Text16 cut;
        s32 fits = 0;
        s32 longest = static_cast< s32 >(MR::textLength(pText)) - 1;
        while (fits < longest) {
            const s32 length = (fits + longest + 1) / 2;
            shorten(cut, pText, length);
            setText(pBox, cut.c_str());
            measure(pBox, 4000.0f, &width, &height);
            if (width * cLeastScale <= room) {
                fits = length;
            } else {
                longest = length - 1;
            }
        }
        shorten(cut, pText, fits);
        setText(pBox, cut.c_str());
        measure(pBox, 4000.0f, &width, &height);
        return width;
    }

    void breakLines(TextBox* pBox, const char16_t* pSource, f32 limit, f32* pWidth, f32* pHeight);

    // pBox's whole text from now on: `pText`, measured; fitted at its next fitLine.
    void setLine(TextBox* pBox, FitLine& rLine, const char16_t* pText) {
        const u32 units = static_cast< u32 >(MR::textLength(pText)) + 1;
        MR::copyText(rLine.mText.room(units), pText, units);
        setText(pBox, pText);
        f32 height = 0.0f;
        measure(pBox, 4000.0f, &rLine.mFullWidth, &height);
        rLine.mWidth = rLine.mFullWidth;
        rLine.mRoom = 0.0f;
        rLine.mHigh = 0.0f;
        rLine.mScale = 1.0f;
        rLine.mBroken = false;
    }

    // `pText` in pBox on as many lines as `high` holds (two at most), at the largest scale that fits `room`. False: none
    // down to cLeastScale does.
    bool breakToFit(TextBox* pBox, const char16_t* pText, FitLine& rLine, f32 room, f32 high) {
        const f32 size = pBox->mFontSize.height;
        const f32 two = size * (2.0f + cLineSpace);
        f32 scale = two * cTwoLines <= high ? cTwoLines : high / two;
        const bool one = scale < cLeastScale;  // no room for a second line
        scale = one ? cOneLine : scale;
        for (;;) {
            f32 width = 0.0f;
            f32 height = 0.0f;
            if (one) {
                setText(pBox, pText);
                measure(pBox, 4000.0f, &width, &height);
            } else {
                breakLines(pBox, pText, room / scale, &width, &height);
            }
            if (width * scale <= room + 0.25f && countLines(height, size) <= (one ? 1 : 2)) {
                rLine.mScale = scale;
                rLine.mWidth = width * scale;
                return true;
            }
            if (scale <= cLeastScale) {
                return false;
            }
            scale = scale * 0.94f > cLeastScale ? scale * 0.94f : cLeastScale;
        }
    }

    // The one rule of every text the menu fits (P-162): rLine in a place `room` wide and `high` high, never narrowed
    // (cOneLine, cTwoLines, cLeastScale). Its scale; its lines are centred on the box's place as one line is.
    f32 fitLine(TextBox* pBox, FitLine& rLine, f32 room, f32 high) {
        if (pBox == nullptr || rLine.mText.mItems == nullptr || (room == rLine.mRoom && high == rLine.mHigh)) {
            return rLine.mText.mItems == nullptr ? 1.0f : rLine.mScale;
        }
        rLine.mRoom = room;
        rLine.mHigh = high;
        const char16_t* const pText = &rLine.mText[0];
        if (rLine.mFullWidth * cOneLine <= room) {
            if (rLine.mBroken) {
                f32 height = 0.0f;
                setText(pBox, pText);
                measure(pBox, 4000.0f, &rLine.mFullWidth, &height);
                rLine.mBroken = false;
            }
            rLine.mScale = rLine.mFullWidth > room ? room / rLine.mFullWidth : 1.0f;
            rLine.mWidth = rLine.mFullWidth * rLine.mScale;
            return rLine.mScale;
        }
        rLine.mBroken = true;
        if (breakToFit(pBox, pText, rLine, room, high)) {
            return rLine.mScale;
        }
        sFitCount.mCut++;
        MR::Text16 cut;
        s32 fits = 0;
        s32 longest = static_cast< s32 >(MR::textLength(pText)) - 1;
        while (fits < longest) {
            const s32 length = (fits + longest + 1) / 2;
            shorten(cut, pText, length);
            if (breakToFit(pBox, cut.c_str(), rLine, room, high)) {
                fits = length;
            } else {
                longest = length - 1;
            }
        }
        shorten(cut, pText, fits);
        if (!breakToFit(pBox, cut.c_str(), rLine, room, high)) {
            rLine.mScale = cLeastScale;
            rLine.mWidth = room;
        }
        return rLine.mScale;
    }

    // fitLine, drawn: its left end, middle or right end (the box's anchor) at `x`, its capitals' middle at `y`.
    void placeLine(TextBox* pBox, FitLine& rLine, f32 x, f32 y, f32 room, f32 high) {
        if (pBox == nullptr) {
            return;
        }
        const f32 scale = fitLine(pBox, rLine, room, high);
        pBox->mScale = Vec2f(scale, scale);
        pBox->mTranslate = Vec3f(x, textCentre(y, pBox->mFontSize.height * scale), 0.0f);
    }

    // A sentence's first letter as a capital (the Latin letters the game's font has; other scripts have none).
    void capitalize(char16_t* pText) {
        const char16_t c = pText[0];
        if ((c >= u'a' && c <= u'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7)) {
            pText[0] = static_cast< char16_t >(c - 0x20);
        }
    }

    // A piece's own full stop (an entry that is a whole sentence) before a join that brings its own: "{0}. {1}" and
    // "{0}: {1}" never read "files.. Choose" or "files.: Choose".
    void dropStop(char16_t* pText) {
        u32 length = 0;
        while (pText[length] != 0) {
            length++;
        }
        if (length > 1 && (pText[length - 1] == u'.' || pText[length - 1] == u'\u3002')) {
            pText[length - 1] = 0;
        }
    }

    // A host text in the played language: its entry, or else piece by piece, each piece the same way: the words before
    // a closing "(...)" and those inside it, then its sentences, the words before ": " and after it, a list's items
    // ("8X (OFF WITH DLSS / FSR 3)", "RIIVOLUTION, FILES. TEXT: ENGLISH"), joined as the language joins them. Sentences
    // part after the longest run from the start that has an entry of its own, so a row's help with a sentence added
    // after it (the preset row's readiness, the denoiser's missing files) keeps its translated help. A name only whole
    // (the keyboard's "Keyboard and mouse"); words the table does not have as the host gives them.
    __attribute__((noinline)) void translate(MR::Text16& rDst, const char* pText, bool name) {
        rDst.room(1);
        if (pText == nullptr || pText[0] == 0 || lookUp(rDst, pText)) {
            return;
        }
        static const char* const cSeparators[] = {" (", ". ", ": ", ", "};
        static const char* const cJoins[] = {"SettingsJoinAside", "SettingsJoinSentence", "SettingsJoinLabel", "SettingsJoinList"};
        const s32 textLength = static_cast< s32 >(strlen(pText));
        for (s32 i = 0; i < 4 && !name; i++) {
            const char* pAt = nullptr;
            s32 secondEnd = textLength;
            if (i == 0) {
                if (pText[textLength - 1] != ')') {
                    continue;
                }
                for (const char* p = strstr(pText, " ("); p != nullptr; p = strstr(p + 1, " (")) {
                    pAt = p;
                }
                secondEnd = textLength - 1;
            } else {
                pAt = strstr(pText, cSeparators[i]);
                if (i == 1 && pAt != nullptr) {
                    for (const char* p = pAt; p != nullptr; p = strstr(p + 2, ". ")) {
                        const MR::FormattedName run("%.*s", static_cast< int >(p - pText), pText);
                        MR::Text16 probe;
                        if (lookUp(probe, run.c_str())) {
                            pAt = p;
                        }
                    }
                }
            }
            if (pAt == nullptr) {
                continue;
            }
            s32 firstLength = static_cast< s32 >(pAt - pText);
            while (firstLength > 0 && pText[firstLength - 1] == ' ') {
                firstLength--;
            }
            const s32 secondStart = static_cast< s32 >(pAt - pText) + 2;
            const MR::FormattedName first("%.*s", static_cast< int >(firstLength), pText);
            const MR::FormattedName second("%.*s", static_cast< int >(secondEnd - secondStart), pText + secondStart);
            MR::Text16 firstText;
            MR::Text16 secondText;
            translate(firstText, first.c_str(), false);
            translate(secondText, second.c_str(), false);
            if (i == 1) {
                capitalize(firstText.data());
                capitalize(secondText.data());
            }
            if (i == 1 || i == 2) {
                dropStop(firstText.data());
            }
            const char16_t* const args[] = {firstText.c_str(), secondText.c_str()};
            getExpanded(rDst, cJoins[i], args, 2);
            return;
        }
        fromUtf8(rDst, 0, pText);
    }

    // A host text as a whole line or value: translated, its first letter a capital unless it is a name ("on" inside
    // "(off with MSAA)" stays small).
    void translateLine(MR::Text16& rDst, const char* pText, bool name) {
        translate(rDst, pText, name);
        if (!name) {
            capitalize(rDst.data());
        }
    }

    // `pSource` set in `pBox` in lines no wider than `limit`: broken at the last space that fits, its own breaks kept; a
    // text written without spaces broken by the writer where it reaches `limit`. The box is measured at `limit`.
    // A character of a script written without spaces between its words (kana, CJK ideographs, full-width forms):
    // lines may break before or after it. Hangul is written with spaces.
    bool isUnspaced(char16_t c) {
        return (c >= 0x2E80 && c < 0xAC00) || (c >= 0xF900 && c < 0xFB00) || (c >= 0xFE30 && c < 0xFE50) ||
               (c >= 0xFF00 && c < 0xFFF0);
    }

    // Characters a line never starts with (closing marks, small kana, the prolonged sound mark) or ends with (opening
    // marks): the line breaks a character earlier instead (JIS X 4051's rules, as Japanese and Chinese set text).
    const char16_t cNoStartMarks[] = u"\u3001\u3002\uFF0C\uFF0E\u30FB\uFF1A\uFF1B\uFF1F\uFF01\u30FC\uFF09\u300D\u300F"
                                     u"\u3011\u3015\uFF5D\u3009\u300B\u2026\u3041\u3043\u3045\u3047\u3049\u3063\u3083"
                                     u"\u3085\u3087\u30A1\u30A3\u30A5\u30A7\u30A9\u30C3\u30E3\u30E5\u30E7)]}!?,.:;%";
    const char16_t cNoEndMarks[] = u"\uFF08\u300C\u300E\u3010\u3014\uFF5B\u3008\u300A([{";

    bool isIn(const char16_t* pMarks, char16_t c) {
        for (const char16_t* p = pMarks; *p != 0; p++) {
            if (*p == c) {
                return true;
            }
        }
        return false;
    }

    bool isNoStart(char16_t c) {
        return isIn(cNoStartMarks, c);
    }

    bool isNoEnd(char16_t c) {
        return isIn(cNoEndMarks, c);
    }

    // Whether a line may end between two characters with no space between them (NebulaRichPage's Measure).
    bool isBreakBetween(char16_t before, char16_t after) {
        return (isUnspaced(before) || isUnspaced(after)) && !isNoStart(after) && !isNoEnd(before);
    }

    // The text broken into lines no wider than `limit` where it can be: at its spaces (each replaced by the break), and
    // between characters of scripts written without spaces (a break put between them). A word wider than `limit` stays
    // whole on its own line.
    void breakLines(TextBox* pBox, const char16_t* pSource, f32 limit, f32* pWidth, f32* pHeight) {
        u32 length = static_cast< u32 >(MR::textLength(pSource));
        MR::Text16 linesText;
        // Each break between unspaced characters adds a unit: at most one a character.
        char16_t* const pLines = linesText.room(length * 2 + 1);
        memcpy(pLines, pSource, (length + 1) * sizeof(char16_t));
        setText(pBox, pLines);  // the box's room grows to the whole text
        u32 lineStart = 0;
        u32 lastBreak = 0;          // where the line can end: a space, or the first character of the next line
        bool lastBreakSpace = false;
        f32 width = 0.0f;
        f32 height = 0.0f;
        for (u32 i = 0; i <= length; i++) {
            const bool end = i == length;
            const char16_t c = end ? 0 : pLines[i];
            const bool between = !end && i > lineStart && c != u' ' && c != u'\n' && pLines[i - 1] != u' ' && isBreakBetween(pLines[i - 1], c);
            if (!end && c != u' ' && c != u'\n' && !between) {
                continue;
            }
            pBox->SetString(pLines + lineStart, i - lineStart);
            measure(pBox, 4000.0f, &width, &height);
            if (width > limit && lastBreak > lineStart) {
                if (lastBreakSpace) {
                    pLines[lastBreak] = u'\n';
                    lineStart = lastBreak + 1;
                } else {
                    memmove(pLines + lastBreak + 1, pLines + lastBreak, (length - lastBreak + 1) * sizeof(char16_t));
                    pLines[lastBreak] = u'\n';
                    lineStart = lastBreak + 1;
                    length++;
                    i++;
                }
            }
            if (!end) {
                if (c == u'\n') {
                    lineStart = i + 1;
                } else {
                    lastBreak = i;
                    lastBreakSpace = c == u' ';
                }
            }
        }
        setText(pBox, pLines);
        measure(pBox, limit, pWidth, pHeight);
    }

    // A stage's name in the game's own words (its galaxy's, the message's tags left out); its id as it is when the game
    // has no name for it.
    void getStageName(MR::Text16& rDst, const char* pId) {
        // The game's messages are read once the system archive is (GameSystem makes this menu after that); a name
        // asked before then is the id.
        GameSystemObjHolder* const pHolder = MR::getGameSystemObjHolder();
        const bool messages = pHolder != nullptr && pHolder->mMessageHolder != nullptr &&
                              pHolder->mMessageHolder->mGameMessageData != nullptr;
        const MR::FormattedName messageId("GalaxyName_%s", pId);
        const TextRuns name = messages && MR::isExistGameMessage(messageId.c_str()) ? MR::getGalaxyNameOnCurrentLanguage(pId)
                                                                                    : TextRuns::none();
        if (name.isNone()) {
            fromUtf8(rDst, 0, pId);
            return;
        }
        // Its characters, its tags' records left out.
        MR::getPlainText(rDst, name);
    }

    // The keyboard's key for `key`, in the played language.
    void getKeyName(MR::Text16& rDst, s32 key) {
        if (key == KeyChange) {
            char16_t* const pDst = rDst.room(3);
            pDst[0] = 0x2190;
            pDst[1] = 0x2192;
            pDst[2] = 0;
            return;
        }
        static const char* const cKeys[KeyNum] = {"KeyEnter", "KeyBackspace", "KeyEscape", "KeyTab", nullptr, "KeySpace", "KeySpace"};
        getText(rDst, cKeys[key]);
    }

    // `a` to `b` by `t` (0 to 1), each channel.
    u32 mix(u32 a, u32 b, f32 t) {
        u32 out = 0;
        for (s32 shift = 0; shift < 32; shift += 8) {
            const f32 from = static_cast< f32 >(a >> shift & 0xFF);
            const f32 to = static_cast< f32 >(b >> shift & 0xFF);
            out |= static_cast< u32 >(from + (to - from) * t + 0.5f) << shift;
        }
        return out;
    }

    u32 darker(u32 rgba) {
        const u32 r = (rgba >> 24 & 0xFF) * 3 / 4;
        const u32 g = (rgba >> 16 & 0xFF) * 3 / 4;
        const u32 b = (rgba >> 8 & 0xFF) * 3 / 4;
        return r << 24 | g << 16 | b << 8 | (rgba & 0xFF);
    }

    bool makeKeyCap(const Kits& rKits, Pane* pParent, KeyCap* pCap, const char* pName, f32 size) {
        MR::FormattedName name;
        pCap->mSize = size;
        name.format("%sK", pName);
        pCap->mWord = makeText(rKits, pParent, name.c_str(), 16);
        if (pCap->mWord == nullptr) {
            return false;
        }
        setTextStyle(pCap->mWord, size, ink().mAccent, ink().mAccent, 4);
        for (s32 i = 0; i < 2; i++) {
            name.format("%sB%d", pName, static_cast< int >(i));
            pCap->mBadges[i] = makeWindow(rKits, pParent, name.c_str());
            name.format("%sL%d", pName, static_cast< int >(i));
            pCap->mLabels[i] = makeText(rKits, pParent, name.c_str(), 4);
            if (pCap->mBadges[i] == nullptr || pCap->mLabels[i] == nullptr) {
                return false;
            }
            setTextStyle(pCap->mLabels[i], size * 0.85f, 0xFFFFFFFF, 0xFFFFFFFF, 4);
            pCap->mBadges[i]->SetVisible(false);
            pCap->mLabels[i]->SetVisible(false);
        }
        return true;
    }

    // The keyboard's key for `key` (NEBULA_KEY_*). Changing: the left arrow (the right one beside it).
    s32 keyboardKey(s32 key) {
        // Enter applies on every page, the Controls page too; Space is the row's (a binding row's adds an input).
        static const s32 cKeys[KeyNum] = {NEBULA_KEY_ENTER, NEBULA_KEY_BACKSPACE, NEBULA_KEY_ESCAPE, NEBULA_KEY_TAB,
                                          NEBULA_KEY_LEFT,  NEBULA_KEY_SPACE,     NEBULA_KEY_SPACE};
        return cKeys[key];
    }

    // `key` (KeyApply...; -1 none) as `input` (NEBULA_SETTINGS_INPUT_*) shows it: the keyboard's as its keys' icons
    // (as the game's icons draw them; its name in words while the icons cannot be drawn), a controller's as its buttons.
    void fillKeyCap(KeyCap& rCap, s32 key, u32 input) {
        f32 height = 0.0f;
        if (input == NEBULA_SETTINGS_INPUT_TOUCH) {
            key = -1;
        }
        const bool pad = input >= NEBULA_SETTINGS_INPUT_XBOX && input <= NEBULA_SETTINGS_INPUT_PLAYSTATION;
        rCap.mBadgeCount = 0;
        rCap.mWidth = 0.0f;
        rCap.mGlyph = false;
        rCap.mKeyIcon = false;
        rCap.mWord->SetVisible(key >= 0 && (!pad || key == KeyChange));
        const u16 keyIcon = key >= 0 && !pad ? NebulaIcons::keyCode(keyboardKey(key)) : 0;
        if (keyIcon != 0) {
            const f32 glyphSize = rCap.mSize * 1.3f;
            setGlyph(rCap.mWord, keyIcon, glyphSize);
            s32 glyphs = 1;
            if (key == KeyChange) {
                // Left and right, side by side.
                TextRunBuffer text;
                text.addTag(MessageTagGroup_Picture, static_cast< u16 >(keyIcon - '0'), nullptr, 0);
                text.addTag(MessageTagGroup_Picture, static_cast< u16 >(NebulaIcons::keyCode(NEBULA_KEY_RIGHT) - '0'), nullptr, 0);
                setText(rCap.mWord, text.view());
                glyphs = 2;
            }
            setTextColor(rCap.mWord, 0xFFFFFFFF, 0xFFFFFFFF);
            rCap.mGlyph = true;
            rCap.mKeyIcon = true;
            rCap.mWidth = glyphFontSize(rCap.mWord, glyphSize).width * glyphs;
            rCap.mWord->mSize = Ui::Size(rCap.mWidth + glyphSize, glyphSize * 2.0f);
        } else if (key >= 0 && !pad) {
            MR::Text16 text;
            getKeyName(text, key);
            setTextStyle(rCap.mWord, rCap.mSize, ink().mAccent, ink().mAccent, 4);
            setText(rCap.mWord, text.c_str());
            measure(rCap.mWord, 4000.0f, &rCap.mWidth, &height);
        } else if (key == KeyChange) {
            rCap.mGlyph = true;
            setGlyph(rCap.mWord, cGlyphPad, rCap.mSize * 1.3f);
            setTextColor(rCap.mWord, 0xFFFFFFFF, 0xFFFFFFFF);
            rCap.mWidth = glyphFontSize(rCap.mWord, rCap.mSize * 1.3f).width;
        } else if (key >= 0) {
            const s32 layout = static_cast< s32 >(input) - 1;
            const f32 diameter = rCap.mSize * cBadgeScale;
            static const s32 cFace[KeyNum] = {3, 2, 1, -1, 0, 0, 0};
            rCap.mBadgeCount = key == KeyPage ? 2 : 1;
            for (s32 i = 0; i < rCap.mBadgeCount; i++) {
                const PadButton& rLook = key == KeyPage ? cShoulders[layout] : cPadFaces[layout][cFace[key]];
                const bool face = key != KeyPage;
                setText(rCap.mLabels[i], face ? rLook.mLabel : cPadShoulders[layout][i]);
                setTextColor(rCap.mLabels[i], rLook.mInk, rLook.mInk);
                paint(rCap.mBadges[i], rLook.mFill, rLook.mFill == 0xFFFFFFFF ? cBadgeRing : darker(rLook.mFill));
                f32 labelWidth = 0.0f;
                measure(rCap.mLabels[i], 4000.0f, &labelWidth, &height);
                // Centred on the badge by its ink, whatever the glyph's own margins; the font's square (taller than
                // wide) drawn square and smaller, as on the controller.
                f32 inkWidth = 0.0f;
                f32 inkHeight = 0.0f;
                rCap.mLabelScales[i] = Vec2f(1.0f, 1.0f);
                if (!inkOffset(rCap.mLabels[i], &rCap.mInkX[i], &rCap.mInkY[i], &inkWidth, &inkHeight)) {
                    rCap.mInkX[i] = 0.0f;
                    rCap.mInkY[i] = 0.0f;
                } else if (face && rLook.mLabel[0] == 0x25A1 && inkWidth > 0.0f) {
                    rCap.mLabelScales[i] = Vec2f(0.78f * inkHeight / inkWidth, 0.78f);
                }
                const PadButton* pFace = face ? &rLook : nullptr;
                // A face button round, a shoulder a pill as long as its name.
                rCap.mBadgeWidths[i] = pFace != nullptr ? diameter : labelWidth + diameter * 0.75f;
                rCap.mWidth += rCap.mBadgeWidths[i] + (i > 0 ? cBadgeGap : 0.0f);
            }
        }
        for (s32 i = 0; i < 2; i++) {
            rCap.mBadges[i]->SetVisible(i < rCap.mBadgeCount);
            rCap.mLabels[i]->SetVisible(i < rCap.mBadgeCount);
        }
    }

    // Its left end at `left`, its middle at `y`. A keyboard key's icon is painted centred in its cell, so its box's
    // middle is the key's.
    void placeKeyCap(KeyCap& rCap, f32 left, f32 y) {
        if (rCap.mBadgeCount == 0) {
            rCap.mWord->mTranslate = Vec3f(left + rCap.mWidth * 0.5f,
                                                      rCap.mKeyIcon ? y
                                                      : rCap.mGlyph ? glyphCentre(y, rCap.mSize * 1.3f)
                                                                    : textCentre(y, rCap.mSize),
                                                      0.0f);
            return;
        }
        const f32 diameter = rCap.mSize * cBadgeScale;
        f32 x = left;
        for (s32 i = 0; i < rCap.mBadgeCount; i++) {
            const f32 width = rCap.mBadgeWidths[i];
            shape(rCap.mBadges[i], x + width * 0.5f, y, width, diameter, diameter * 0.5f);
            // Scaled about its box's middle: its ink's offset and the capitals' lift scale with it.
            const Vec2f& rScale = rCap.mLabelScales[i];
            rCap.mLabels[i]->mScale = rScale;
            rCap.mLabels[i]->mTranslate = Vec3f(x + width * 0.5f - rCap.mInkX[i] * rScale.x,
                                                           y - (cCapLift * rCap.mSize * 0.85f + rCap.mInkY[i]) * rScale.y, 0.0f);
            x += width + cBadgeGap;
        }
    }

    // The pages of the leave question's list (NEBULA_SETTINGS_STATUS_LEAVE).
    s32 leavePages(const NebulaSettingsView& rView) {
        return rView.status_number >> 24 & 0x7F;
    }

    // The host's view kept by the game: its strings, page names and rows are copies in this view's own storage, valid
    // until the next copyFrom.
    struct ShownView : NebulaSettingsView {
        MR::GrowBuffer< char > mTextStore;
        MR::GrowBuffer< NebulaSettingsRow > mRowStore;
        MR::GrowBuffer< const char* > mPageStore;

        // Closed and empty, holding no storage yet: made with the screen.
        void reset() {
            memset(static_cast< void* >(static_cast< NebulaSettingsView* >(this)), 0, sizeof(NebulaSettingsView));
            mTextStore.mItems = nullptr;
            mTextStore.mRoom = 0;
            mRowStore.mItems = nullptr;
            mRowStore.mRoom = 0;
            mPageStore.mItems = nullptr;
            mPageStore.mRoom = 0;
        }

        void copyFrom(const NebulaSettingsView& rFrom);
    };

    // The characters a string takes with its terminator; a missing string is empty.
    u32 textUnits(const char* pText) {
        return pText != nullptr ? static_cast< u32 >(strlen(pText)) + 1 : 1;
    }

    // `pText` (empty when missing) at *ppAt, which moves past it; the copy.
    const char* putText(char** ppAt, const char* pText) {
        char* const pStart = *ppAt;
        const u32 units = textUnits(pText);
        if (pText != nullptr) {
            memcpy(pStart, pText, units);
        } else {
            pStart[0] = '\0';
        }
        *ppAt += units;
        return pStart;
    }

    void ShownView::copyFrom(const NebulaSettingsView& rFrom) {
        const u32 pageCount = rFrom.pages != nullptr ? rFrom.page_count : 0;
        const u32 rowCount = rFrom.rows != nullptr ? rFrom.total_rows : 0;
        const u32 crumbCount = rFrom.crumb_count < NEBULA_SETTINGS_CRUMBS_MAX ? rFrom.crumb_count : NEBULA_SETTINGS_CRUMBS_MAX;
        u32 units = textUnits(rFrom.help) + textUnits(rFrom.status_text) + textUnits(rFrom.long_text) + textUnits(rFrom.footer_word);
        for (u32 i = 0; i < crumbCount; i++) {
            units += textUnits(rFrom.crumbs[i]);
        }
        for (u32 i = 0; i < pageCount; i++) {
            units += textUnits(rFrom.pages[i]);
        }
        for (u32 i = 0; i < rowCount; i++) {
            units += textUnits(rFrom.rows[i].label) + textUnits(rFrom.rows[i].value) + textUnits(rFrom.rows[i].mii);
        }
        char* pAt = mTextStore.room(units);
        NebulaSettingsRow* const pRows = mRowStore.room(rowCount);
        const char** const pPages = mPageStore.room(pageCount);
        static_cast< NebulaSettingsView& >(*this) = rFrom;
        page_count = pageCount;
        total_rows = rowCount;
        pages = pPages;
        rows = pRows;
        for (u32 i = 0; i < pageCount; i++) {
            pPages[i] = putText(&pAt, rFrom.pages[i]);
        }
        for (u32 i = 0; i < rowCount; i++) {
            pRows[i].label = putText(&pAt, rFrom.rows[i].label);
            pRows[i].value = putText(&pAt, rFrom.rows[i].value);
            pRows[i].flags = rFrom.rows[i].flags;
            pRows[i].slider_steps = rFrom.rows[i].slider_steps;
            pRows[i].slider_at = rFrom.rows[i].slider_at;
            pRows[i].mii = putText(&pAt, rFrom.rows[i].mii);
            pRows[i].thumb = rFrom.rows[i].thumb;  // the host's, kept for as long as the game
            pRows[i].thumb_width = rFrom.rows[i].thumb_width;
            pRows[i].thumb_height = rFrom.rows[i].thumb_height;
        }
        help = putText(&pAt, rFrom.help);
        status_text = putText(&pAt, rFrom.status_text);
        long_text = putText(&pAt, rFrom.long_text);
        crumb_count = crumbCount;
        for (u32 i = 0; i < NEBULA_SETTINGS_CRUMBS_MAX; i++) {
            crumbs[i] = i < crumbCount ? putText(&pAt, rFrom.crumbs[i]) : nullptr;
        }
        footer_word = putText(&pAt, rFrom.footer_word);
    }

    // Two host texts alike; a missing one is empty.
    bool isSameText(const char* pA, const char* pB) {
        return MR::isEqualString(pA != nullptr ? pA : "", pB != nullptr ? pB : "");
    }

    // A screen of its own's place alike in two views.
    bool isSameCrumbs(const NebulaSettingsView& rA, const NebulaSettingsView& rB) {
        if (rA.crumb_count != rB.crumb_count || rA.crumb_last_name != rB.crumb_last_name) {
            return false;
        }
        for (u32 i = 0; i < rA.crumb_count && i < NEBULA_SETTINGS_CRUMBS_MAX; i++) {
            if (!isSameText(rA.crumbs[i], rB.crumbs[i])) {
                return false;
            }
        }
        return true;
    }

    // The lock, the changes waiting, the place and the footer alike: the hints and the footer stay as they are.
    bool isSameChrome(const NebulaSettingsView& rA, const NebulaSettingsView& rB) {
        return rA.locked == rB.locked && rA.pending == rB.pending && rA.footer == rB.footer &&
               isSameText(rA.footer_word, rB.footer_word) && isSameCrumbs(rA, rB);
    }

    // The footer's buttons the view shows: Apply (or Done) and Back.
    bool footerShown(const NebulaSettingsView& rView, s32 button) {
        const u32 footer = rView.footer;
        return footer == NEBULA_SETTINGS_FOOTER_PAGE || (footer == NEBULA_SETTINGS_FOOTER_DONE && button == 0) ||
               (footer == NEBULA_SETTINGS_FOOTER_BACK && button == 1);
    }

    // A key's cap faint (its action does nothing now) or as it is.
    void dimKeyCap(KeyCap& rCap, bool dim) {
        const f32 alpha = dim ? 0.45f : 1.0f;
        rCap.mWord->SetAlpha(alpha);
        for (s32 i = 0; i < 2; i++) {
            rCap.mBadges[i]->SetAlpha(alpha);
            rCap.mLabels[i]->SetAlpha(alpha);
        }
    }

    // Two rows of the host's view that look alike.
    bool isSameRow(const NebulaSettingsRow& rA, const NebulaSettingsRow& rB) {
        return rA.flags == rB.flags && rA.slider_steps == rB.slider_steps && rA.slider_at == rB.slider_at &&
               MR::isEqualString(rA.label, rB.label) && MR::isEqualString(rA.value, rB.value) &&
               isSameText(rA.mii, rB.mii) && rA.thumb == rB.thumb;
    }

    // The page's row `row` (counted from its first), or null past its last.
    const NebulaSettingsRow* rowAt(const NebulaSettingsView& rView, u32 row) {
        return row < rView.total_rows ? &rView.rows[row] : nullptr;
    }

    bool hasButtons(const NebulaSettingsRow* pRow) {
        return pRow != nullptr && (pRow->flags & NEBULA_SETTINGS_ROW_BUTTONS) != 0;
    }

    // A setting along a range: a slider.
    bool hasSlider(const NebulaSettingsRow& rRow) {
        return (rRow.flags & (NEBULA_SETTINGS_ROW_CHANGES | NEBULA_SETTINGS_ROW_SLIDER)) ==
                   (NEBULA_SETTINGS_ROW_CHANGES | NEBULA_SETTINGS_ROW_SLIDER) &&
               rRow.slider_steps > 0;
    }

    // A setting with a list of values: its arrows step through them (a binding waits for an input instead).
    bool hasArrows(const NebulaSettingsRow& rRow) {
        return (rRow.flags & (NEBULA_SETTINGS_ROW_HEADING | NEBULA_SETTINGS_ROW_CHANGES | NEBULA_SETTINGS_ROW_BUTTONS |
                              NEBULA_SETTINGS_ROW_BINDING | NEBULA_SETTINGS_ROW_MOD_OFF | NEBULA_SETTINGS_ROW_MOD_ON)) ==
                   NEBULA_SETTINGS_ROW_CHANGES &&
               !hasSlider(rRow);
    }

    // The MODS page's list a row is in (a mod, or the list's title): 0 the mods off, 1 the mods on; -1 none.
    s32 modList(const NebulaSettingsRow& rRow) {
        return (rRow.flags & NEBULA_SETTINGS_ROW_MOD_OFF) != 0 ? 0 : (rRow.flags & NEBULA_SETTINGS_ROW_MOD_ON) != 0 ? 1 : -1;
    }

    // The MODS page's two lists show.
    bool hasModLists(const NebulaSettingsView& rView) {
        for (u32 i = 0; i < rView.total_rows; i++) {
            if (modList(rView.rows[i]) >= 0) {
                return true;
            }
        }
        return false;
    }

    // What the first hint is for on the selected row: changing it, pressing its button, picking a mod up, putting it
    // down, a control's binding (the Controls page's binding hints); none for a row that only shows a value.
    enum { HintChange, HintPress, HintPickUp, HintPutDown, HintNone, HintBind };
    s32 firstHint(const NebulaSettingsView& rView) {
        const NebulaSettingsRow* pRow = rowAt(rView, rView.selected);
        if (pRow == nullptr) {
            return HintChange;
        }
        if (hasButtons(pRow)) {
            return HintPress;
        }
        if (modList(*pRow) >= 0) {
            return (pRow->flags & NEBULA_SETTINGS_ROW_HELD) != 0 ? HintPutDown : HintPickUp;
        }
        if ((pRow->flags & NEBULA_SETTINGS_ROW_BINDING) != 0) {
            return HintBind;
        }
        if ((pRow->flags & (NEBULA_SETTINGS_ROW_CHANGES | NEBULA_SETTINGS_ROW_SLIDER)) == 0) {
            return rView.page == rView.controls_page ? HintBind : HintNone;
        }
        return HintChange;
    }

    bool isInside(f32 x, f32 y, f32 cx, f32 cy, f32 w, f32 h) {
        return x >= cx - w * 0.5f && x <= cx + w * 0.5f && y >= cy - h * 0.5f && y <= cy + h * 0.5f;
    }

    // A button `w` x `h` centred on (cx, cy) under the pointer: within `gap` / 2 of its sides (half the room to the
    // next button) and cReach above and below.
    bool isOnButton(f32 x, f32 y, f32 cx, f32 cy, f32 w, f32 h, f32 gap) {
        return isInside(x, y, cx, cy, w + gap, h + cReach * 2.0f);
    }
};  // namespace

// The menu's screen: the dimmed game behind the quit question's white window, the pages as the game's buttons, the
// rows with the selected one's highlight, the line under the page with the hints and the pointer's Apply and Back, and
// a question over it all when the host asks one. GameSystem draws it over the scene, which waits while it is shown.
// The HOME Menu is the same screen without the page: its window is the questions'.
namespace {
    // A graph's shapes (NebulaRunGraph.hpp, NebulaBenchmarkSummary.hpp) over the pane whose matrix is loaded, at its alpha.
    template < class Quads >
    void drawQuads(const Quads& rQuads, u32 alpha) {
        const u32 count = rQuads.count() * 4;
        if (count == 0) {
            return;
        }
        SiteMaterial material;
        material.init(NEBULA_SHADER_VERTEX_COLOR, SiteMaterial::BLEND_ALPHA, NEBULA_COMPARE_ALWAYS, false, NEBULA_CULL_NONE);
        material.constants[0] = 0.0f;
        TypedDraw site = TypedDraw::eyeSpace(material, Ui::detail::GetDrawMtx());
        VertexPC* const pTo = site.vertices< VertexPC >(NEBULA_PRIMITIVE_QUADS, count);
        if (pTo == nullptr) {
            return;
        }
        const NebulaRunGraph::Corner* const pFrom = rQuads.corners();
        for (u32 i = 0; i < count; i++) {
            const NebulaRunGraph::Corner corner = NebulaRunGraph::toPane(pFrom[i]);
            const u32 color = corner.color;
            pTo[i].x = corner.x;
            pTo[i].y = corner.y;
            pTo[i].z = 0.0f;
            pTo[i].color = Rgba8(static_cast< u8 >(color >> 24), static_cast< u8 >(color >> 16), static_cast< u8 >(color >> 8),
                                 static_cast< u8 >((color & 0xFF) * alpha / 255));
        }
    }

    // The running benchmark's line and bars, drawn in their place among the panel's panes.
    class RunGraphPane : public Pane {
    public:
        explicit RunGraphPane(Ui::Layout& rLayout) : Pane(rLayout) {}

        virtual void DrawSelf(const Ui::DrawInfo& rInfo) override {
            LoadMtx(rInfo);
            drawQuads(mQuads, mGlbAlpha);
        }

        NebulaRunGraph::Quads mQuads;
    };

    // The summary's two graphs and the lines between its figures, the same way.
    class SummaryPane : public Pane {
    public:
        explicit SummaryPane(Ui::Layout& rLayout) : Pane(rLayout) {}

        virtual void DrawSelf(const Ui::DrawInfo& rInfo) override {
            LoadMtx(rInfo);
            drawQuads(mQuads, mGlbAlpha);
        }

        NebulaBenchmarkSummary::Quads mQuads;
    };
}  // namespace

class NebulaSettingsScreen : public LayoutActor {
public:
    NebulaSettingsScreen();

    virtual void init(const TableIter& rIter);

    void step(const NebulaSettingsView& rView, s32 homeView);
    void drawMenu() const;
    bool isBuilt() const { return mBuilt; }
    bool isShown() const { return mOpen > 0.0f; }
    void checkFit(const NebulaSettingsView& rView, u32* pCut, u32* pOver);
    void endFitCheck(const NebulaSettingsView& rView);
    bool isOpenFully() const { return mOpen >= 1.0f && !mClosing; }
    bool getWindow(NebulaScreenshotToast::Box* pBox) const;
    s32 getButtons(NebulaScreenshotToast::Box* pBoxes, s32 most) const;
    bool isHome() const { return mHome; }
    bool isPointerHidden() const { return mPointerHidden; }

private:
    bool build();
    bool makeButton(Pane* pParent, Button* pButton, const char* pName);
    bool addRowChip();
    bool addModButtons(s32 count);
    bool addTab();
    bool addRow();
    bool addCellBox();
    void ensureTabs(s32 count);
    void ensureRows(s32 count);
    void arrange(bool narrowest = false);
    void fillTexts(const NebulaSettingsView& rView, const NebulaSettingsView* pShown);
    void fillButton(Button& rButton, const char* pWordId);
    void setQuestion(s32 question);
    void placeJoyCon(f32 top);
    void takeModPicture(const NebulaSettingsView& rView);
    void placeModPicture(bool shown, f32 width, f32 top, f32 bottom);
    const u8* colorPicture(const NebulaSettingsView& rView);
    void placeColorHint(const NebulaSettingsView& rView, bool shown, f32 room, f32 y);
    void pressColorPicture(const NebulaSettingsView& rView, f32 x, f32 y);
    nebula_color::Pick mColorPick;
    u8* mColorPictures[2] = {nullptr, nullptr};
    char mColorState[64] = {};
    s32 mColorPictureShown = -1;
    s32 mColorArea = -1;  // the part a press on the picker began on
    s32 mColorSent = -1;
    void paintJoyCon(u32 budgetMicros, f32* pPixelsX, f32* pPixelsY) const;
    void inkTexts();
    void fillHome(s32 homeView);
    void fillLauncher(s32 view);
    void readPointer(const NebulaSettingsView& rView);
    bool readInput(f32* pX, f32* pY);
    void toMenu(f32 pointerX, f32 pointerY, f32* pX, f32* pY) const;
    void glideList();
    void readHomePointer(f32 x, f32 y);
    bool readNotesPointer(f32 x, f32 y);
    void clickRow(const NebulaSettingsView& rView, s32 row, s32 button);
    void dragSlider(const NebulaSettingsView& rView, f32 x);
    // A drag drawn at the picture's moment (G2.6, P-163): what the pointer or the finger drags at `at` (menu units) on
    // `axis`, held to `lo`..`hi`. False when the menu's units do not follow the pointer's on that axis.
    bool dragMove(NebulaFrameMove* pMove, u32 axis, f32 at, f32 lo, f32 hi) const;
    void edgeScroll(s32 list, f32 y);
    // The pool's button for (row, button), made when none is free; null when no more can be made (the row goes without it).
    RowChip* useRowChip(s32 row, s32 button, u32 version, const char16_t* pWord);
    bool rowChipWanted(const NebulaSettingsView& rView, const RowChip& rPooled) const;
    void placeChip(Chip& rChip, f32 x, f32 y, f32 width, f32 height, bool focused);
    void placeRowBox(RowChip& rPooled, f32 x, f32 y, f32 width, f32 height, f32 radius, bool focused, bool off);
    void placeThumb(RowChip& rPooled, const GameTexture* pTexture, f32 side);
    // An RGBA8 picture within width x height on the pooled box, its middle `up` above the box's; hidden for none.
    void placePicture(RowChip& rPooled, Picture*& rpPicture, Ui::TexMap& rMap, const u8* pImage, u32 wide, u32 tall,
                      f32 width, f32 height, f32 up);
    void placeButton(Button& rButton, f32 x, f32 y, f32 width);
    void placeRowButtons(const NebulaSettingsView& rView);
    void placeCard(const NebulaSettingsView& rView, s32 row);
    void placeRows(const NebulaSettingsView& rView);
    void placeMods(const NebulaSettingsView& rView);
    // The MODS page's buttons: each one's width with `perRow` to a row, and button `i`'s centre (its row's).
    f32 modButtonWidth(s32 perRow) const;
    f32 modButtonY(s32 i) const;
    void showMods(bool shown);
    void readModsPointer(const NebulaSettingsView& rView, f32 x, f32 y, f32 wheel);
    void placeBar(Bar& rBar, f32 x, f32 top, f32 bottom, f32 over, f32 scroll);
    bool readBar(Bar& rBar, f32 x, f32 y, f32 page, f32* pScroll);
    void fillLeave(const NebulaSettingsView& rView, MR::Text16& rText);
    void place(const NebulaSettingsView& rView);
    void placeHome();
    void placeNotes();
    void hideQuestionExtras();
    // A marked ABOUT page drawn styled: laid out (again for another page or width) and its panes filled; false when it
    // has no marks or more pieces than the panes hold (it is then drawn plain).
    bool fillRichPage(const char16_t* pPage, u32 length, f32 width);
    // An update notice's notes, a page of their own style in the well's width: false when the panes cannot hold them.
    bool fillNotes(const char16_t* pNotes, u32 length, f32 well, f32 wellMost);
    bool layRichPage(const char16_t* pPage, u32 length, f32 width, bool notes);
    bool drawRichPage();
    void hideRichPage();
    static NebulaRichPage::f32 richBox(void* pUser, const char16_t* pText, NebulaRichPage::u32 length, NebulaRichPage::f32 size);
    static NebulaRichPage::f32 richWidth(void* pUser, const char16_t* pText, NebulaRichPage::u32 length, NebulaRichPage::f32 size);
    void setOff(Button& rButton, bool off);
    void fillLongQuestion(const NebulaSettingsView& rView, const Question& rQuestion);
    void fillResults(const NebulaSettingsView& rView);
    void readTable(const char* pTable);
    bool addCell(s32 line, s32 column, const char* pBegin, const char* pEnd);
    void readGraph(const NebulaSettingsView& rView);
    f32 measureTable(s32 shape, f32* pWidth, f32* pHeight, f32* pSecondTop);
    void placeResults(f32 panelWidth, f32 height, f32 answersY);
    bool makeGraphWords();
    void hideGraphs();
    template < class Do >
    void eachGraphWord(Do call);
    void placeSummary(f32 middle, f32 width, f32 height, f32 unit);
    void placeGraph(s32 which, const NebulaBenchmarkSummary::Places& rPlaces, f32 middle, f32 unit);
    Picture* readyModPicture(bool shown);
    void fillHdr(const NebulaSettingsView& rView, const Question& rQuestion);
    void placeHdr(const NebulaSettingsView& rView, f32 panelWidth, f32 height);
    void dragHdr(const NebulaSettingsView& rView, f32 x);

    NebulaPaneKit mModalKit;   // SysInfoWindow: the quit question's dimmer, window and shadow
    NebulaPaneKit mTextKit;    // InformationWindow: the game's message font
    NebulaPaneKit mWindowKit;  // SysInfoWindowMini: the window with a ring, repainted for the highlight
    NebulaPaneKit mButtonKit;  // BackButton: the game's button
    Kits mKits;
    bool mBuilt;

    Pane* mRoot;
    Pane* mDim;
    Pane* mMenu;
    Pane* mPage;  // all but the question: the HOME Menu has none of it
    Window* mShadow;
    Window* mPanel;
    TextBox* mTitle;
    TextBox* mCrumb;  // a screen of its own's place, in the pages' buttons' place ("Mods » Log")
    MR::GrowBuffer< Chip > mTabs;  // the page buttons, made as the pages need them
    MR::GrowBuffer< FitLine > mTabLines;  // the page buttons' words
    MR::GrowBuffer< f32 > mTabNeeds;  // and widths
    s32 mTabsMade;
    Pane* mList;
    Window* mHighlight;
    MR::GrowBuffer< Row > mRows;  // one per row of the page, made as the pages need them
    s32 mRowsMade;
    MR::GrowBuffer< RowChip > mRowChips;  // the rows' buttons, made as the rows in sight need them
    s32 mRowChipCount;
    // The MODS page: its two lists (the mods off, the mods on) with their titles and what an empty one says, a line
    // where a dragged mod would land, and the launcher's buttons under them.
    Window* mModPanels[2];
    TextBox* mModTitles[2];
    f32 mModTitleWidths[2];  // each title's width as set, unscaled
    TextBox* mModEmpty[2];
    // A line over both lists that is in neither (a safe start's notice): its box, its text whole, the width it was
    // broken at and the height from its first capitals' tops to its last baseline.
    TextBox* mModNotice;
    MR::Text16 mModNoticeText;
    f32 mModNoticeLimit;
    f32 mModNoticeInk;
    Window* mDropLine;
    MR::GrowBuffer< Chip > mModButtons;  // made as the launcher's row has buttons
    s32 mModButtonsMade;
    u32 mModButtonsVersion;  // the words they show (Row::mButtonsVersion)
    s32 mModButtonCount;
    s32 mModButtonsPerRow;  // all of them, or half (the first row the odd one) when one row narrows a word too far
    s32 mModButtonsRow;  // the buttons' row; -1 none
    MR::GrowBuffer< s32 > mItemList;   // each row's list (-1 none) and place in it, room for every row
    MR::GrowBuffer< s32 > mItemPlace;
    s32 mModCounts[2];
    f32 mModScroll[2];
    f32 mModLeft[2];  // each list's left edge
    f32 mModWidth;
    f32 mModItemsTop;
    f32 mModItemsBottom;
    f32 mModButtonsY;
    s32 mHoverModButton;
    s32 mDragRow;    // the mod held down by the pointer; -1 none
    bool mDragging;  // moved far enough to be dragged
    f32 mDragFromX;
    f32 mDragFromY;
    u64 mEdgeScrollNs;    // the last edge scroll under a dragged mod (NebulaHost::clockNs; 0 none)
    // A mod let go into another place: drawn there until the view the host sends has it there (the frame of the drop
    // still has the order before it).
    MR::GrowBuffer< char > mSettleLabel;
    s32 mSettleList;  // -1 none
    s32 mSettlePlace;
    s32 mSettleFrames;
    s32 mModSwipeList;    // the list the pointer scrolls (-1 none) and its scroll when it was held down
    f32 mModSwipeFrom;
    bool mModFree[2];     // the list stays where a finger left it, until the keys move the selection
    f32 mModFreeScroll[2];
    s32 mDropList;  // where it would land: the list (-1 none) and the place in it
    s32 mDropPlace;
    f32 mClipTop;  // the list's rows are cut to these
    f32 mClipBottom;
    TextBox* mStatus;
    MR::Text16 mStatusText;     // the line under the page, whole
    FitLine mStatusLine;
    FitLine mCrumbLine;
    Bar mBar;         // the page's
    Bar mModBars[2];  // the MODS page's two lists'
    TextBox* mTabMore[2];  // the arrows to the pages that do not fit, before and after
    f32 mTabMoreX[2];
    s32 mHoverTabMore;  // the pointer on one: -1 before, 1 after
    bool mTouchRows;  // arranged for fingers
    bool mCardRows;   // the page's rows are cards, laid in a grid
    NebulaCardGrid::Grid mGrid;
    s32 mGridSent;    // the columns and lines last told to the host, which moves by them; -1 none
    bool mScrollSnap;  // the list is at its target at once (a grid that opens on a card far down)
    // The cards' pictures as textures, by the host's pointer (which holds one picture for as long as the game runs);
    // a choice has at most 64 values.
    struct CardRecord {
        const u8* mFrom;
        u8* mRecord;
        u32 mRoom;
        f32 mCorner;
    };
    CardRecord mCards[64];
    u32 mCardNext;
    // `corner`: the radius its corners are rounded with, in the picture's own texels.
    const u8* cardRecord(const u8* pFrom, u32 width, u32 height, f32 corner);
    f32 mRowHeight;
    f32 mRowButton;  // a row's button's height
    f32 mKnob;       // a row's slider's
    Hint mHints[cHintsMax];
    Button mFooter[FooterNum];
    Pane* mQuestion;
    Pane* mQuestionDim;
    Window* mQuestionShadow;
    Window* mQuestionPanel;
    TextBox* mQuestionText;
    // An update notice's notes in their well: a styled page (mRichRoot), or plain text (mNotes) where that has too many
    // pieces; cut to the well (drawMenu) and scrolled as the settings' list is, with its state (mScroll).
    Window* mNotesWellLine = nullptr;
    Window* mNotesWell = nullptr;
    TextBox* mNotes = nullptr;
    Bar mNotesBar = {};
    NebulaSettingsLayout::Notice mNotice = {};
    bool mNotesShown = false;
    bool mNotesRich = false;
    s32 mNotesSteps = -1;  // the host's steps the scroll has followed (cLauncherNotesShift); -1 none yet
    Window* mProgressTrack;  // a download's bar
    Window* mProgressFill;
    Button mChoices[ChoiceNum];
    s32 mChoiceCount;
    Pane* mJoyCon;  // the Pair Joy-Con picture
    JoyConHalf mHalves[2];
    bool mJoyConPaired;  // the pair's chime played
    s32 mJoyConBits;     // the Pair Joy-Con screen's status_number this frame (NEBULA_JOYCON_*)
    f32 mQuestionInk;    // the question text's height from its first capitals' tops to its last baseline
    // The ABOUT window's picture (a mod's icon or one of its pictures): its pane, made when first shown, and the game's
    // copy of the host's pixels in a texture record of its own (made at the picture's size, larger when a larger
    // picture comes; cModPictureSideMost a side at most).
    Picture* mModPicture;
    Ui::TexMap mModPictureMap;
    u8* mModPictureRecord;
    u32 mModPictureRoom;  // mModPictureRecord's bytes
    const u8* mModPictureFrom;  // the host's pixels last copied (the same pointer: the same picture)
    u32 mModPictureWidth;
    u32 mModPictureHeight;
    bool mModPictureReady;  // copied: shown on an ABOUT page
    bool mModPictureNew;    // copied since the pane last took it
    // The benchmark's questions and the send's screens: their window's size (0 the questions' own) and their text's
    // (its widest line; a block of lines aligned left, centred on the window, or each line centred).
    f32 mAskWidth;
    f32 mAskHeight;
    f32 mAskTextSize;
    f32 mAskTextWidth;
    bool mAskLeft;
    // The question's content (all but its dimmer, shadow and window), one group so another screen of the same window
    // comes in as one: the window as it comes in, from 0 (cQuestionInFrames); the screen as it turns in, from 0
    // (cTurnFrames), dropping into place when it leads on; and the window's size then, which it goes from.
    Pane* mQuestionBody;
    f32 mQuestionIn;
    f32 mTurnIn;
    bool mTurnDrops;
    f32 mTurnFromWidth;
    f32 mTurnFromHeight;
    // The benchmark's results window: the page's number, its table's cells (their boxes made as the pages need them),
    // the lines' kinds, and the arrangement last measured: each column's place and width, each line's place in its list
    // (two a line: the first group's, the second's).
    TextBox* mResultsNumber;
    f32 mResultsNumberWidth;
    f32 mResultsTitleWidth;
    MR::GrowBuffer< TextBox* > mCellBoxes;
    // A styled ABOUT page (MODQA-032): its layout, the page it is of and the width it was made for, and its panes under
    // one group placed where the page's text goes: boxes under the text, the text, lines over it, each a pool.
    NebulaRichPage::Layout* mRichLayout;
    MR::GrowBuffer< char16_t > mRichPage;
    MR::GrowBuffer< char16_t > mRichScratch;
    u32 mRichPageLength;
    f32 mRichWidth;
    bool mRichNotes;     // laid out as an update's notes, not as an ABOUT page
    bool mRichHighInks;  // and with HIGH CONTRAST's inks
    bool mRichDrawn;   // the layout is in the panes
    bool mRichStyled;  // this page is shown styled
    Pane* mRichRoot;
    Pane* mRichUnder;
    Pane* mRichText;
    Pane* mRichOver;
    TextBox* mRichMeasure;
    MR::GrowBuffer< TextBox* > mRichTexts;
    MR::GrowBuffer< Pane* > mRichTextGroups;  // each text's group: it places the text, and slants italic
    MR::GrowBuffer< Window* > mRichBoxes;
    MR::GrowBuffer< Window* > mRichOvers;
    u32 mRichTextsMade;
    u32 mRichBoxesMade;
    u32 mRichOversMade;
    s32 mCellBoxesMade;
    MR::GrowBuffer< TableCell > mCells;
    s32 mCellCount;
    u32 mTableHash = 0;  // the table last read (readTable): another renews its cells' identity
    MR::GrowBuffer< u8 > mLineKinds;
    MR::GrowBuffer< f32 > mLineTops;
    s32 mTableLines;
    s32 mTableColumns;
    s32 mTableSplit;  // the second group's first column; 0: one group
    f32 mColumnX[cTableColumnsMax];
    f32 mColumnWidth[cTableColumnsMax];
    f32 mTableScale;  // the cells' text size as set, of cTableSize
    // The summary's graph: the plot inside the picture (texels), its scale, the stages' first columns, and its labels.
    bool mGraph;
    u32 mGraphColumns;
    f32 mGraphMean[NebulaBenchmarkSummary::cColumnsMost];     // each moment's mean frame time, in milliseconds
    f32 mGraphLongest[NebulaBenchmarkSummary::cColumnsMost];  // and its longest frame's
    NebulaBenchmarkSummary::Axis mGraphAxes[2];               // the frame rate's, the frame time's
    f32 mGraphSide;                                           // the widest word left of a plot
    GraphWords mGraphWords[2];
    SummaryPane* mSummaryPane;  // the graphs, and the lines between the table's rows
    u32 mGraphStageStarts[NebulaBenchmarkSummary::cStagesMost];
    s32 mGraphStageCount;
    // The HDR calibration: the black over the screen at the test box's steps, the title, the level and its keys, the
    // slider's knob (its track and fill are the download's bar); as fillHdr measured them for the screen: the window's
    // size, its text's size and its scale (below 1 only where the screen has no room at the smallest text); where
    // placeHdr put the window and the slider, in the menu's units (the pointer's); the pointer on the slider, holding it.
    Window* mHdrBlack;
    Window* mHdrShade;  // over the window at the black step (cHdrBlackShade)
    TextBox* mHdrTitle;
    TextBox* mHdrValue;
    KeyCap mHdrKey;
    KeyCap mColorKey;     // the colour picker's hint: the key or buttons that move to its next part
    TextBox* mColorHint;  // and the word beside them
    Window* mHdrKnobEdge;
    Window* mHdrKnobFace;
    f32 mHdrWidth;
    f32 mHdrHeight;
    f32 mHdrTextSize;
    f32 mHdrScale;
    f32 mHdrTitleWidth;
    f32 mHdrValueWidth;
    f32 mHdrX;
    f32 mHdrY;
    f32 mHdrSliderLeft;
    f32 mHdrSliderRight;
    f32 mHdrSliderY;
    f32 mHdrKnobFocus;
    bool mHdrHover;
    bool mHdrDragging;

    NebulaSettingsView mRead;   // the host's view this step
    ShownView mShown;           // the host's view as drawn, copied
    f32 mOpen;                  // 0 away, 1 in place
    bool mClosing;
    bool mFading;               // closing for a diagnostics run: faded in place as the screen goes black, not risen away
    bool mFitAll;               // the fit test: every row laid out as if in sight
    s32 mQuestionShown;  // cQuestions' index; -1 none
    bool mHome;          // the HOME Menu, not the settings
    s32 mHomeView;       // the host's NEBULA_HOME_MENU_VIEW as drawn; -1 none
    Button* mFocusButton;  // the HOME Menu's selected answer
    s32 mFrame;
    f32 mScroll;
    f32 mScrollTarget;
    f32 mHighlightY;
    bool mPointerMode;  // the pointer moved last: the row under it is the selected one
    // The keys or a controller moved the selection last: the pointer is not drawn until it moves, presses or a finger
    // touches (the mouse, a remote, the gyro or a touch screen point again at once).
    bool mPointerHidden = false;
    s32 mHomePointed = -1;  // the HOME Menu's answer the pointer asked for last; -1 none
    f32 mPointerX;
    f32 mPointerY;
    f32 mPointerRise = 0.0f;  // the window's place on its way in as mPointerY was read (place's rise)
    s32 mPointerRow;  // the row the pointer asked for
    s32 mHoverRow;
    s32 mHoverTab;
    // The list held down by the pointer: where, what was under it (an arrow, a slider), the scroll then, and whether it
    // drags the list (let go where it was pressed, what is under it is clicked).
    bool mPressing;
    s32 mPressRow;
    s32 mPressArrow;
    bool mPressSlider;
    f32 mPressX;
    f32 mPressY;
    f32 mPressScroll;
    bool mScrollDrag;
    // The drags drawn at the picture's moment (dragMove): a row's slider knob, the rows' list, the HDR slider's knob.
    NebulaFrameMove mKnobMove;
    NebulaFrameMove mListMove;
    NebulaFrameMove mHdrMove;
    s32 mSwipeFrames;  // a finger's swipe just moved the list: the row under it is not chosen yet
    s32 mDraggedAt;  // the selection when the list was last let go; it stays where it was dragged until another is chosen
    s32 mPlacedSelected = -1;  // the selection the rows were last placed for: the list follows the selection only when it moves
    s32 mHoverArrow;    // the hovered row's arrow under the pointer: -1 back, 1 on; 0 none
    bool mHoverSlider;  // the hovered row's slider under the pointer
    s32 mHeldArrow;     // an arrow held down, stepping again while it is (-1, 1; 0 none)
    s32 mHeldFrames;
    s32 mSliderRow;  // the slider held down, following the pointer; -1 none
    s32 mHoverRowButton;  // the hovered row's button under the pointer; -1 none
    Button* mHoverButton;
    s32 mPressButton = -1;  // the row's button under the pointer when the list was held down; -1 none

    // The pointer's input this step (readInput), whichever gives it: A (the remote, a controller's, the mouse's button)
    // where the star pointer is, or a finger (NebulaHost::menuFinger) as itself.
    bool mPressed = false;  // came down this step
    bool mHeld = false;     // down
    bool mTapped = false;   // what the buttons answer: A or a finger let go this step where it went down (within the slop)
    // A (the pointer's) down since this menu saw it go down, and where: let go within cDragStart of there, it taps. A press
    // that opened the menu, or one made before the pointer came onto the picture, taps nothing.
    bool mPointerDown = false;
    f32 mPointerDownX = 0.0f;
    f32 mPointerDownY = 0.0f;
    // The finger, while it is the pointer: the touch taken last, whether this menu has it down, whether it was lifted
    // before this menu saw it down (it is lifted at the next step), whether it went past the touch slop (a drag, never a
    // tap), whether it came down on a gliding list (it stops the list and does nothing else), its speed as it was lifted
    // (the menu's units a second, up positive).
    bool mTouch = false;
    u32 mTouchSeen = 0;
    bool mTouchDown = false;
    bool mTouchLiftDue = false;
    bool mTouchMoved = false;
    bool mTouchCaught = false;
    f32 mTouchSpeedY = 0.0f;
    // The page's list gliding after a flick: its speed (the menu's units a second; more scroll positive) and the time of
    // the last step that moved it; the list's furthest scroll at the last placing.
    f32 mGlide = 0.0f;
    u64 mGlideNs = 0;
    f32 mMaxScroll = 0.0f;
    // The MODS page's lists alike; a mod held by a finger (the frames it has been held still), and whether a finger's
    // swipe on a list moves it yet (past the slop).
    f32 mModGlide[2] = {0.0f, 0.0f};
    f32 mModMaxScroll[2] = {0.0f, 0.0f};
    s32 mModHoldFrames = 0;
    bool mModSwipeLive = false;
    // The MODS page scrolled as a whole when its lists and buttons do not fit (NebulaModsPage, MODQA-071): how far up,
    // where it is going, how far it can; a swipe or drag of it begun off the lists, live once it moved, and its start.
    f32 mModPageShift = 0.0f;
    f32 mModPageTarget = 0.0f;
    f32 mModPageMax = 0.0f;
    bool mModPageSwipe = false;
    bool mModPageSwipeLive = false;
    f32 mModPageSwipeFrom = 0.0f;
    // MODQA-072: a screen of its own opens at its top; its selection is followed only once the keys move it.
    s32 mPlacedButton = -1;

    // The layout, again whenever the screen's shape changes.
    f32 mZoom = 1.0f;  // the menu's size (arrange): every measure below is in its own units
    f32 mScreenWidth = 0.0f;
    f32 mScreenHeight = 0.0f;
    s32 mTextSizeChosen = 0;
    s32 mWindowDp = 0;  // the window's width in density-independent units at the last arrange: a move to a monitor of another density re-arranges
    f32 mWidth;
    f32 mHeight;
    f32 mPanelWidth;
    f32 mPanelHeight;
    f32 mLeft;
    f32 mRight;
    f32 mTitleY;
    f32 mTabY;
    f32 mListTop;
    f32 mListBottom;
    f32 mStatusY;
    f32 mFooterY;
    f32 mValueRight;
};

namespace {
    NebulaSettingsScreen* sScreen = nullptr;
    NebulaSettingsView sView;
    bool sFreezing = false;     // the scene waits: the menu open, dropping in or rising away
    bool sSoundHeld = false;    // its sound is held (sFreezing, and no mod's live pause)
    bool sMusicPaused = false;  // the music stopped once faded, as under the pause menu
};  // namespace

NebulaSettingsScreen::NebulaSettingsScreen()
    : LayoutActor("NebulaSettingsMenu", true), mBuilt(false), mRoot(nullptr), mDim(nullptr), mMenu(nullptr), mPage(nullptr), mShadow(nullptr),
      mPanel(nullptr), mTitle(nullptr), mCrumb(nullptr), mList(nullptr), mHighlight(nullptr), mStatus(nullptr),
      mQuestion(nullptr), mQuestionDim(nullptr), mQuestionShadow(nullptr), mQuestionPanel(nullptr),
      mQuestionText(nullptr), mProgressTrack(nullptr), mProgressFill(nullptr), mChoiceCount(0), mJoyCon(nullptr), mJoyConPaired(false), mJoyConBits(0), mQuestionInk(0.0f), mModPicture(nullptr), mModPictureRecord(nullptr), mModPictureRoom(0), mModPictureFrom(nullptr), mModPictureWidth(0), mModPictureHeight(0), mModPictureReady(false), mModPictureNew(false), mOpen(0.0f), mClosing(false), mFading(false), mQuestionShown(-1), mHome(false), mHomeView(-1),
      mFocusButton(nullptr), mFrame(0), mScroll(0.0f),
      mScrollTarget(0.0f), mHighlightY(0.0f), mPointerMode(false), mPointerX(0.0f), mPointerY(0.0f), mPointerRow(-1), mHoverRow(-1),
      mHoverTab(-1), mPressing(false), mPressRow(-1), mPressArrow(0), mPressSlider(false), mPressX(0.0f), mPressY(0.0f), mPressScroll(0.0f), mScrollDrag(false), mSwipeFrames(0), mDraggedAt(-1), mHoverArrow(0),
      mHoverSlider(false), mHeldArrow(0), mHeldFrames(0), mSliderRow(-1), mHoverRowButton(-1), mHoverButton(nullptr), mWidth(0.0f), mHeight(0.0f), mPanelWidth(0.0f),
      mPanelHeight(0.0f), mLeft(0.0f), mRight(0.0f), mTitleY(0.0f), mTabY(0.0f), mListTop(0.0f), mListBottom(0.0f), mStatusY(0.0f),
      mFooterY(0.0f), mValueRight(0.0f) {
    memset(static_cast< void* >(&mStatusLine), 0, sizeof(mStatusLine));
    memset(static_cast< void* >(&mCrumbLine), 0, sizeof(mCrumbLine));
    memset(&mBar, 0, sizeof(mBar));
    memset(mModBars, 0, sizeof(mModBars));
    memset(mTabMore, 0, sizeof(mTabMore));
    mTabMoreX[0] = mTabMoreX[1] = 0.0f;
    mHoverTabMore = 0;
    mTouchRows = false;
    mCardRows = false;
    memset(&mGrid, 0, sizeof(mGrid));
    mGridSent = -1;
    mScrollSnap = false;
    memset(mCards, 0, sizeof(mCards));
    mCardNext = 0;
    mRowHeight = NebulaSettingsLayout::cRowLeast;
    mRowButton = cRowButtonMost;
    mKnob = cKnobSize;
    memset(&mTabs, 0, sizeof(mTabs));
    mTabsMade = 0;
    memset(mHalves, 0, sizeof(mHalves));
    memset(&mTabLines, 0, sizeof(mTabLines));
    memset(&mTabNeeds, 0, sizeof(mTabNeeds));
    mFitAll = false;
    memset(&mRows, 0, sizeof(mRows));
    mRowsMade = 0;
    memset(&mRowChips, 0, sizeof(mRowChips));
    mRowChipCount = 0;
    memset(mModPanels, 0, sizeof(mModPanels));
    memset(mModTitles, 0, sizeof(mModTitles));
    memset(mModEmpty, 0, sizeof(mModEmpty));
    memset(&mModButtons, 0, sizeof(mModButtons));
    mModButtonsMade = 0;
    memset(&mItemList, 0, sizeof(mItemList));
    memset(&mItemPlace, 0, sizeof(mItemPlace));
    memset(mModCounts, 0, sizeof(mModCounts));
    memset(mModScroll, 0, sizeof(mModScroll));
    memset(mModLeft, 0, sizeof(mModLeft));
    mDropLine = nullptr;
    mModButtonsVersion = ~0u;
    mModButtonCount = 0;
    mModButtonsPerRow = 0;
    mModButtonsRow = -1;
    mModWidth = 0.0f;
    mModItemsTop = 0.0f;
    mModItemsBottom = 0.0f;
    mModButtonsY = 0.0f;
    mHoverModButton = -1;
    mDragRow = -1;
    mDragging = false;
    mDragFromX = 0.0f;
    mDragFromY = 0.0f;
    mEdgeScrollNs = 0u;
    memset(&mSettleLabel, 0, sizeof(mSettleLabel));
    mSettleList = -1;
    mSettlePlace = 0;
    mSettleFrames = 0;
    mModSwipeList = -1;
    mModSwipeFrom = 0.0f;
    mModFree[0] = mModFree[1] = false;
    mModFreeScroll[0] = mModFreeScroll[1] = 0.0f;
    mDropList = -1;
    mDropPlace = 0;
    mClipTop = 0.0f;
    mClipBottom = 0.0f;
    mModNotice = nullptr;
    mModNoticeLimit = -1.0f;
    mModNoticeInk = 0.0f;
    memset(mHints, 0, sizeof(mHints));
    memset(mFooter, 0, sizeof(mFooter));
    memset(mChoices, 0, sizeof(mChoices));
    mAskWidth = 0.0f;
    mAskHeight = 0.0f;
    mAskTextSize = cTextSize + 1.0f;
    mAskTextWidth = 0.0f;
    mAskLeft = false;
    mQuestionBody = nullptr;
    mQuestionIn = 1.0f;
    mTurnIn = 1.0f;
    mTurnDrops = false;
    mTurnFromWidth = 0.0f;
    mTurnFromHeight = 0.0f;
    mResultsNumber = nullptr;
    mResultsNumberWidth = 0.0f;
    mResultsTitleWidth = 0.0f;
    mHdrBlack = nullptr;
    mHdrShade = nullptr;
    mHdrTitle = nullptr;
    mHdrValue = nullptr;
    memset(&mHdrKey, 0, sizeof(mHdrKey));
    memset(&mColorKey, 0, sizeof(mColorKey));
    mColorHint = nullptr;
    mHdrKnobEdge = nullptr;
    mHdrKnobFace = nullptr;
    mHdrWidth = 0.0f;
    mHdrHeight = 0.0f;
    mHdrTextSize = cTextSize + 1.0f;
    mHdrScale = 1.0f;
    mHdrTitleWidth = 0.0f;
    mHdrValueWidth = 0.0f;
    mHdrX = 0.0f;
    mHdrY = 0.0f;
    mHdrSliderLeft = 0.0f;
    mHdrSliderRight = 0.0f;
    mHdrSliderY = 0.0f;
    mHdrKnobFocus = 0.0f;
    mHdrHover = false;
    mHdrDragging = false;
    memset(&mCellBoxes, 0, sizeof(mCellBoxes));
    mCellBoxesMade = 0;
    mRichLayout = nullptr;
    memset(&mRichPage, 0, sizeof(mRichPage));
    memset(&mRichScratch, 0, sizeof(mRichScratch));
    mRichPageLength = 0;
    mRichWidth = 0.0f;
    mRichNotes = false;
    mRichHighInks = false;
    mRichDrawn = false;
    mRichStyled = false;
    mRichRoot = nullptr;
    mRichUnder = nullptr;
    mRichText = nullptr;
    mRichOver = nullptr;
    mRichMeasure = nullptr;
    memset(&mRichTexts, 0, sizeof(mRichTexts));
    memset(&mRichTextGroups, 0, sizeof(mRichTextGroups));
    memset(&mRichBoxes, 0, sizeof(mRichBoxes));
    memset(&mRichOvers, 0, sizeof(mRichOvers));
    mRichTextsMade = 0;
    mRichBoxesMade = 0;
    mRichOversMade = 0;
    memset(&mCells, 0, sizeof(mCells));
    mCellCount = 0;
    memset(&mLineKinds, 0, sizeof(mLineKinds));
    memset(&mLineTops, 0, sizeof(mLineTops));
    mTableLines = 0;
    mTableColumns = 0;
    mTableSplit = 0;
    memset(mColumnX, 0, sizeof(mColumnX));
    memset(mColumnWidth, 0, sizeof(mColumnWidth));
    mTableScale = 1.0f;
    mGraph = false;
    mGraphColumns = 0;
    memset(mGraphMean, 0, sizeof(mGraphMean));
    memset(mGraphLongest, 0, sizeof(mGraphLongest));
    memset(mGraphAxes, 0, sizeof(mGraphAxes));
    mGraphSide = 0.0f;
    memset(mGraphWords, 0, sizeof(mGraphWords));
    mSummaryPane = nullptr;
    memset(mGraphStageStarts, 0, sizeof(mGraphStageStarts));
    mGraphStageCount = 0;
    mShown.reset();
    mKits.mText = &mTextKit;
    mKits.mWindow = &mWindowKit;
    mKits.mButton = &mButtonKit;
}

void NebulaSettingsScreen::init(const TableIter& /*rIter*/) {
    initLayoutManager("SysInfoWindow", 0);
    LayoutManager* pManager = getLayoutManager();
    static const char cLayoutName[] = "NebulaSettingsMenu";
    delete[] pManager->mLayoutName;
    pManager->mLayoutName = new char[sizeof(cLayoutName)];
    memcpy(pManager->mLayoutName, cLayoutName, sizeof(cLayoutName));
    mBuilt = build();
    if (!mBuilt) {
        nebula_log("NebulaSettingsMenu: a layout or pane is missing\n");
    }
    kill();
}

bool NebulaSettingsScreen::makeButton(Pane* pParent, Button* pButton, const char* pName) {
    if (!makeChip(mKits, pParent, &pButton->mChip, pName, false, cButtonSize, ink().mButtonText)) {
        return false;
    }
    return makeKeyCap(mKits, pButton->mChip.mRoot, &pButton->mKey, pName, cButtonSize);
}

// The next button of the pool the rows' own buttons are taken from, unused and hidden.
bool NebulaSettingsScreen::addRowChip() {
    const s32 i = mRowChipCount;
    RowChip& rPooled = mRowChips.room(static_cast< u32 >(i) + 1)[i];
    memset(static_cast< void* >(&rPooled), 0, sizeof(rPooled));
    MR::FormattedName name("NsRowBtn%d", static_cast< int >(i));
    if (!makeChip(mKits, mList, &rPooled.mChip, name.c_str(), false, cRowButtonSize, ink().mButtonText)) {
        return false;
    }
    // The box behind the word.
    name.format("NsRowBtnE%d", static_cast< int >(i));
    rPooled.mEdge = makeWindow(mKits, rPooled.mChip.mRoot, name.c_str());
    name.format("NsRowBtnF%d", static_cast< int >(i));
    rPooled.mFace = makeWindow(mKits, rPooled.mChip.mRoot, name.c_str());
    if (rPooled.mEdge == nullptr || rPooled.mFace == nullptr) {
        return false;
    }
    paint(rPooled.mEdge, cRowButtonEdge, cRowButtonEdge);
    rPooled.mChip.mRoot->RemoveChild(rPooled.mChip.mText);
    rPooled.mChip.mRoot->AppendChild(rPooled.mChip.mText);
    rPooled.mChip.mArt->SetVisible(false);
    rPooled.mRow = -1;
    rPooled.mChip.mRoot->SetVisible(false);
    mRowChipCount++;
    return true;
}

// The launcher's buttons made up to `count`.
bool NebulaSettingsScreen::addModButtons(s32 count) {
    while (mModButtonsMade < count) {
        const s32 i = mModButtonsMade;
        Chip& rChip = mModButtons.room(static_cast< u32 >(i) + 1)[i];
        memset(static_cast< void* >(&rChip), 0, sizeof(rChip));
        const MR::FormattedName name("NsModBtn%d", static_cast< int >(i));
        if (!makeChip(mKits, mPage, &rChip, name.c_str(), false, cButtonSize, ink().mButtonText)) {
            return false;
        }
        mModButtonsMade++;
    }
    return true;
}

// The next page button, hidden until a page needs it.
bool NebulaSettingsScreen::addTab() {
    const s32 i = mTabsMade;
    Chip& rTab = mTabs.room(static_cast< u32 >(i) + 1)[i];
    memset(static_cast< void* >(&rTab), 0, sizeof(rTab));
    memset(static_cast< void* >(&mTabLines.room(static_cast< u32 >(i) + 1)[i]), 0, sizeof(FitLine));
    char name[16];
    nebula_snprintf(name, sizeof(name), "NsTab%d", static_cast< int >(i));
    if (!makeChip(mKits, mPage, &rTab, name, false, cTabSize, ink().mButtonText)) {
        return false;
    }
    setInfluencedAlphaRecursive(rTab.mRoot, 0);
    mTabsMade++;
    return true;
}

// The next row's panes, hidden until a page shows a row there.
bool NebulaSettingsScreen::addRow() {
    const s32 i = mRowsMade;
    char name[16];
    Row& rRow = mRows.room(static_cast< u32 >(i) + 1)[i];
    memset(static_cast< void* >(&rRow), 0, sizeof(rRow));
    nebula_snprintf(name, sizeof(name), "NsRow%d", static_cast< int >(i));
    rRow.mRoot = makeGroup(mList, name);
    if (rRow.mRoot == nullptr) {
        return false;
    }
    nebula_snprintf(name, sizeof(name), "NsFrame%d", static_cast< int >(i));
    rRow.mFrame = makeWindow(mKits, rRow.mRoot, name);
    nebula_snprintf(name, sizeof(name), "NsRule%d", static_cast< int >(i));
    rRow.mRule = makeWindow(mKits, rRow.mRoot, name);
    nebula_snprintf(name, sizeof(name), "NsLabel%d", static_cast< int >(i));
    rRow.mLabel = makeText(mKits, rRow.mRoot, name, 96);
    nebula_snprintf(name, sizeof(name), "NsValue%d", static_cast< int >(i));
    rRow.mValue = makeText(mKits, rRow.mRoot, name, 128);
    nebula_snprintf(name, sizeof(name), "NsTrack%d", static_cast< int >(i));
    rRow.mSliderTrack = makeWindow(mKits, rRow.mRoot, name);
    nebula_snprintf(name, sizeof(name), "NsFill%d", static_cast< int >(i));
    rRow.mSliderFill = makeWindow(mKits, rRow.mRoot, name);
    nebula_snprintf(name, sizeof(name), "NsMark%d", static_cast< int >(i));
    rRow.mMark = makeWindow(mKits, rRow.mRoot, name);
    if (rRow.mFrame == nullptr || rRow.mRule == nullptr || rRow.mLabel == nullptr || rRow.mValue == nullptr ||
        rRow.mSliderTrack == nullptr || rRow.mSliderFill == nullptr || rRow.mMark == nullptr) {
        return false;
    }
    paint(rRow.mRule, cRule, cRule);
    paint(rRow.mSliderTrack, cSliderTrack, cSliderTrack);
    paint(rRow.mSliderFill, cSliderFill, cSliderFill);
    paint(rRow.mMark, ink().mChanged, ink().mChanged);
    setInfluencedAlphaRecursive(rRow.mRoot, 0);
    mRowsMade++;
    return true;
}

// Page buttons for `count` pages. A button that cannot be made leaves the menu unbuilt.
void NebulaSettingsScreen::ensureTabs(s32 count) {
    while (mTabsMade < count) {
        if (!addTab()) {
            nebula_log("NebulaSettingsMenu: a page button could not be made\n");
            mBuilt = false;
            return;
        }
    }
}

// Room for `count` rows: their panes, and each row's list and place. Panes made after the first batch go in front of
// the row buttons and the drop line, as the first ones are. A row that cannot be made leaves the menu unbuilt.
void NebulaSettingsScreen::ensureRows(s32 count) {
    const u32 want = count > 0 ? static_cast< u32 >(count) : 0;
    const u32 hadList = mItemList.mRoom;
    s32* const pList = mItemList.room(want);
    for (u32 i = hadList; i < mItemList.mRoom; i++) {
        pList[i] = 0;
    }
    const u32 hadPlace = mItemPlace.mRoom;
    s32* const pPlace = mItemPlace.room(want);
    for (u32 i = hadPlace; i < mItemPlace.mRoom; i++) {
        pPlace[i] = 0;
    }
    if (mRowsMade >= count) {
        return;
    }
    while (mRowsMade < count) {
        if (!addRow()) {
            nebula_log("NebulaSettingsMenu: a row could not be made\n");
            mBuilt = false;
            return;
        }
    }
    if (mDropLine != nullptr) {
        for (s32 k = 0; k < mRowChipCount && k < cRowChipsFirst; k++) {
            mList->RemoveChild(mRowChips[k].mChip.mRoot);
            mList->AppendChild(mRowChips[k].mChip.mRoot);
        }
        mList->RemoveChild(mDropLine);
        mList->AppendChild(mDropLine);
        for (s32 k = cRowChipsFirst; k < mRowChipCount; k++) {
            mList->RemoveChild(mRowChips[k].mChip.mRoot);
            mList->AppendChild(mRowChips[k].mChip.mRoot);
        }
    }
}

bool NebulaSettingsScreen::build() {
    LayoutManager* pManager = getLayoutManager();
    Pane* pRoot = pManager->mLayout->mpRootPane;
    Ui::Layout* const pInto = pManager->mLayout;
    if (pRoot == nullptr || !mModalKit.init(pManager->mLayoutHolder, "SysInfoWindow", pInto) ||
        !mTextKit.init("InformationWindow", pInto) || !mWindowKit.init("SysInfoWindowMini", pInto) ||
        !mButtonKit.init("BackButton", pInto)) {
        return false;
    }
    // The question window's own panes stay hidden; the menu is built beside them.
    for (Ui::Pane* pChild : pRoot->GetChildList()) {
        pChild->SetVisible(false);
    }
    mRoot = makeScreenRoot(pRoot, "NsRoot");
    mDim = mModalKit.make("BG", "NsDim");
    if (mRoot == nullptr || mDim == nullptr) {
        return false;
    }
    mDim->mBasePosition = 4;
    mRoot->AppendChild(mDim);
    mMenu = makeGroup(mRoot, "NsMenu");
    mPage = mMenu != nullptr ? makeGroup(mMenu, "NsPage") : nullptr;
    mShadow = mModalKit.makeWindow("ShaInfo", "NsShadow");
    mPanel = mModalKit.makeWindow("WinInfo", "NsPanel");
    if (mPage == nullptr || mShadow == nullptr || mPanel == nullptr) {
        return false;
    }
    mShadow->mBasePosition = 4;
    mPanel->mBasePosition = 4;
    mPage->AppendChild(mShadow);
    mPage->AppendChild(mPanel);
    mTitle = makeText(mKits, mPage, "NsTitle", 64);
    if (mTitle == nullptr) {
        return false;
    }
    setTextStyle(mTitle, cTitleSize, ink().mText, ink().mText, 3);
    mCrumb = makeText(mKits, mPage, "NsCrumb", 160);
    if (mCrumb == nullptr) {
        return false;
    }
    setTextStyle(mCrumb, cTabSize, ink().mAccent, ink().mAccent, 3);
    mCrumb->SetVisible(false);
    while (mTabsMade < cTabsFirst) {
        if (!addTab()) {
            return false;
        }
    }

    for (s32 i = 0; i < 2; i++) {
        char name[16];
        nebula_snprintf(name, sizeof(name), "NsModPanel%d", static_cast< int >(i));
        mModPanels[i] = makeWindow(mKits, mPage, name);
        nebula_snprintf(name, sizeof(name), "NsModTitle%d", static_cast< int >(i));
        mModTitles[i] = makeText(mKits, mPage, name, 64);
        mModTitleWidths[i] = 0.0f;
        nebula_snprintf(name, sizeof(name), "NsModEmpty%d", static_cast< int >(i));
        mModEmpty[i] = makeText(mKits, mPage, name, 96);
        if (mModPanels[i] == nullptr || mModTitles[i] == nullptr || mModEmpty[i] == nullptr) {
            return false;
        }
        paint(mModPanels[i], 0xFFFFFF70, cRule);
        setTextStyle(mModTitles[i], cHeadingSize, ink().mAccent, ink().mAccent, 3);
        setTextStyle(mModEmpty[i], cFooterSize, ink().mSubText, ink().mSubText, 4);
    }
    mModNotice = makeText(mKits, mPage, "NsModNotice", 320);
    if (mModNotice == nullptr) {
        return false;
    }
    setTextStyle(mModNotice, cHeadingSize, ink().mAccent, ink().mAccent, 3);
    mList = makeGroup(mPage, "NsList");
    mHighlight = mList != nullptr ? makeWindow(mKits, mList, "NsHighlight") : nullptr;
    if (mHighlight == nullptr) {
        return false;
    }
    paint(mHighlight, cHighlightFill, ink().mHighlightRing);
    while (mRowsMade < cRowsFirst) {
        if (!addRow()) {
            return false;
        }
    }
    while (mRowChipCount < cRowChipsFirst) {
        if (!addRowChip()) {
            return false;
        }
    }
    mDropLine = makeWindow(mKits, mList, "NsDropLine");
    if (mDropLine == nullptr) {
        return false;
    }
    paint(mDropLine, ink().mAccent, ink().mAccent);
    if (!addModButtons(cRowButtonsFirst)) {
        return false;
    }
    showMods(false);
    static const char* const cBars[3][2] = {{"NsTrack", "NsThumb"}, {"NsOffTr", "NsOffTh"}, {"NsOnTr", "NsOnTh"}};
    static const char* const cMore[2] = {"NsTabLess", "NsTabMore"};
    for (s32 i = 0; i < 3; i++) {
        Bar& rBar = i == 0 ? mBar : mModBars[i - 1];
        rBar.mTrack = makeWindow(mKits, mPage, cBars[i][0]);
        rBar.mThumb = makeWindow(mKits, mPage, cBars[i][1]);
        if (rBar.mTrack == nullptr || rBar.mThumb == nullptr) {
            return false;
        }
        paint(rBar.mTrack, cTrack, cTrack);
        paint(rBar.mThumb, ink().mThumb, ink().mThumb);
        placeBar(rBar, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    }
    for (s32 i = 0; i < 2; i++) {
        mTabMore[i] = makeText(mKits, mPage, cMore[i], 2);
        if (mTabMore[i] == nullptr) {
            return false;
        }
        setTextStyle(mTabMore[i], cTabSize, ink().mAccent, ink().mAccent, 4);
        setText(mTabMore[i], u"\u25B2");
        mTabMore[i]->mRotate.z = i == 0 ? 90.0f : -90.0f;
        f32 width = 0.0f;
        f32 height = 0.0f;
        measure(mTabMore[i], 4000.0f, &width, &height);
        mTabMore[i]->SetVisible(false);
    }
    mStatus = makeText(mKits, mPage, "NsStatus", 256);
    if (mStatus == nullptr) {
        return false;
    }
    setTextStyle(mStatus, cFooterSize, ink().mSubText, ink().mSubText, 3);
    for (s32 i = 0; i < cHintsMax; i++) {
        char name[16];
        nebula_snprintf(name, sizeof(name), "NsHint%d", static_cast< int >(i));
        mHints[i].mGroup = makeGroup(mPage, MR::FormattedName("%sG", name).c_str());
        if (mHints[i].mGroup == nullptr || !makeKeyCap(mKits, mHints[i].mGroup, &mHints[i].mKey, name, cFooterSize)) {
            return false;
        }
        nebula_snprintf(name, sizeof(name), "NsHintW%d", static_cast< int >(i));
        mHints[i].mWord = makeText(mKits, mHints[i].mGroup, name, 48);
        if (mHints[i].mWord == nullptr) {
            return false;
        }
        setTextStyle(mHints[i].mWord, cFooterSize, ink().mSubText, ink().mSubText, 3);
    }
    if (!makeButton(mPage, &mFooter[FooterApply], "NsApply") || !makeButton(mPage, &mFooter[FooterBack], "NsBack")) {
        return false;
    }
    mFooter[FooterApply].mAction = NEBULA_SETTINGS_APPLY;
    mFooter[FooterBack].mAction = NEBULA_SETTINGS_CLOSE;

    // A question over the page: leave without applying? keep the new display?
    mQuestion = makeGroup(mMenu, "NsQuestion");
    mQuestionDim = mModalKit.make("BG", "NsQDim");
    mQuestionShadow = mModalKit.makeWindow("ShaInfo", "NsQShadow");
    mQuestionPanel = mModalKit.makeWindow("WinInfo", "NsQPanel");
    if (mQuestion == nullptr || mQuestionDim == nullptr || mQuestionShadow == nullptr || mQuestionPanel == nullptr) {
        return false;
    }
    mQuestionDim->mBasePosition = 4;
    mQuestionShadow->mBasePosition = 4;
    mQuestionPanel->mBasePosition = 4;
    mQuestion->AppendChild(mQuestionDim);
    // The HDR calibration's black, under the window.
    mHdrBlack = makeWindow(mKits, mQuestion, "NsQBlack");
    if (mHdrBlack == nullptr) {
        return false;
    }
    paint(mHdrBlack, 0x000000FF, 0x000000FF);
    mQuestion->AppendChild(mQuestionShadow);
    mQuestion->AppendChild(mQuestionPanel);
    mQuestionBody = makeGroup(mQuestion, "NsQBody");
    if (mQuestionBody == nullptr) {
        return false;
    }
    mQuestionText = makeText(mKits, mQuestionBody, "NsQText", 1536);
    if (mQuestionText == nullptr) {
        return false;
    }
    setTextStyle(mQuestionText, cTextSize + 1.0f, ink().mText, ink().mText, 4);
    mNotesWellLine = makeWindow(mKits, mQuestionBody, "NsNotesL");
    mNotesWell = makeWindow(mKits, mQuestionBody, "NsNotesW");
    mNotes = makeText(mKits, mQuestionBody, "NsNotes", cLauncherNotesUnits + 1);
    mNotesBar.mTrack = makeWindow(mKits, mQuestionBody, "NsNotesTr");
    mNotesBar.mThumb = makeWindow(mKits, mQuestionBody, "NsNotesTh");
    if (mNotesWellLine == nullptr || mNotesWell == nullptr || mNotes == nullptr || mNotesBar.mTrack == nullptr || mNotesBar.mThumb == nullptr) {
        return false;
    }
    paint(mNotesWellLine, cWellLine, cWellLine);
    paint(mNotesWell, cWellFill, cWellFill);
    setTextStyle(mNotes, cTextSize, ink().mText, ink().mText, 0);
    paint(mNotesBar.mTrack, cTrack, cTrack);
    mProgressTrack = makeWindow(mKits, mQuestionBody, "NsQBarTrack");
    mProgressFill = makeWindow(mKits, mQuestionBody, "NsQBarFill");
    if (mProgressTrack == nullptr || mProgressFill == nullptr) {
        return false;
    }
    paint(mProgressTrack, cSliderTrack, cSliderTrack);
    paint(mProgressFill, cSliderFill, cSliderFill);
    // A styled ABOUT page's group, over the page's text and under the answers; its pools fill when a page needs them.
    mRichRoot = makeGroup(mQuestionBody, "NsRich");
    mRichUnder = makeGroup(mRichRoot, "NsRichU");
    mRichText = makeGroup(mRichRoot, "NsRichT");
    mRichOver = makeGroup(mRichRoot, "NsRichO");
    mRichMeasure = makeText(mKits, mRichRoot, "NsRichM", cRichTextRoom);
    mRichLayout = new NebulaRichPage::Layout;
    if (mRichRoot == nullptr || mRichUnder == nullptr || mRichText == nullptr || mRichOver == nullptr || mRichMeasure == nullptr) {
        return false;
    }
    setTextStyle(mRichMeasure, cLicenseTextSize, ink().mText, ink().mText, 3);
    mRichMeasure->SetVisible(false);
    mRichRoot->SetVisible(false);
    for (s32 i = 0; i < ChoiceNum; i++) {
        char name[16];
        nebula_snprintf(name, sizeof(name), "NsChoice%d", static_cast< int >(i));
        if (!makeButton(mQuestionBody, &mChoices[i], name)) {
            return false;
        }
    }
    mJoyCon = makeGroup(mQuestionBody, "NsJoyCon");
    if (mJoyCon == nullptr) {
        return false;
    }
    for (s32 half = 0; half < 2; half++) {
        char name[16];
        nebula_snprintf(name, sizeof(name), "NsJc%dL", static_cast< int >(half));
        mHalves[half].mLetter = makeText(mKits, mJoyCon, name, 4);
        if (mHalves[half].mLetter == nullptr) {
            return false;
        }
        setTextStyle(mHalves[half].mLetter, cTextSize, ink().mText, ink().mText, 4);
        setText(mHalves[half].mLetter, half == 0 ? u"L" : u"R");
        mHalves[half].mPresses = -1;
    }
    mJoyCon->SetVisible(false);
    // The benchmark's results window: the page's number, the graph's labels, the table's first cells.
    mResultsNumber = makeText(mKits, mQuestionBody, "NsResNum", 16);
    if (mResultsNumber == nullptr) {
        return false;
    }
    setTextStyle(mResultsNumber, cResultsNumberSize, ink().mSubText, ink().mSubText, 5);
    // The HDR calibration's title, level and its keys, and the slider's knob (a row's knob: a face over its edge).
    mHdrTitle = makeText(mKits, mQuestionBody, "NsHdrTitle", 64);
    mHdrValue = makeText(mKits, mQuestionBody, "NsHdrValue", 32);
    mHdrKnobEdge = makeWindow(mKits, mQuestionBody, "NsHdrKnobE");
    mHdrKnobFace = makeWindow(mKits, mQuestionBody, "NsHdrKnobF");
    if (mHdrTitle == nullptr || mHdrValue == nullptr || mHdrKnobEdge == nullptr || mHdrKnobFace == nullptr ||
        !makeKeyCap(mKits, mQuestionBody, &mHdrKey, "NsHdrKey", cTextSize)) {
        return false;
    }
    mColorHint = makeText(mKits, mQuestionBody, "NsClrHint", 48);
    if (mColorHint == nullptr || !makeKeyCap(mKits, mQuestionBody, &mColorKey, "NsClrKey", cFooterSize)) {
        return false;
    }
    // Made after the window's body, so drawn over it.
    mHdrShade = makeWindow(mKits, mQuestion, "NsHdrShade");
    if (mHdrShade == nullptr) {
        return false;
    }
    paint(mHdrShade, 0x000000FF, 0x000000FF);
    setTextStyle(mHdrTitle, cResultsTitleSize, ink().mText, ink().mText, 3);
    setTextStyle(mHdrValue, cHdrValueSize, ink().mAccent, ink().mAccent, 3);
    paint(mHdrKnobEdge, cRowButtonEdge, cRowButtonEdge);
    if (!makeGraphWords()) {
        return false;
    }
    while (mCellBoxesMade < cTableCellsFirst) {
        if (!addCellBox()) {
            return false;
        }
    }
    hideQuestionExtras();
    mQuestion->SetVisible(false);
    setInfluencedAlphaRecursive(mRoot, 0);
    return true;
}

// The inks of what build() makes and fill or place never colours again, set once more when HIGH CONTRAST is switched.
// Chips, tabs, row words, hints, key caps and table cells take theirs as they are filled or placed.
void NebulaSettingsScreen::inkTexts() {
    const Inks& k = ink();
    setTextColor(mTitle, k.mText, k.mText);
    setTextColor(mCrumb, k.mAccent, k.mAccent);
    for (s32 i = 0; i < 2; i++) {
        setTextColor(mModTitles[i], k.mAccent, k.mAccent);
        setTextColor(mModEmpty[i], k.mSubText, k.mSubText);
        setTextColor(mTabMore[i], k.mAccent, k.mAccent);
        setTextColor(mHalves[i].mLetter, k.mText, k.mText);
    }
    setTextColor(mModNotice, k.mAccent, k.mAccent);
    paint(mHighlight, cHighlightFill, k.mHighlightRing);
    paint(mDropLine, k.mAccent, k.mAccent);
    paint(mBar.mThumb, k.mThumb, k.mThumb);
    paint(mModBars[0].mThumb, k.mThumb, k.mThumb);
    paint(mModBars[1].mThumb, k.mThumb, k.mThumb);
    setTextColor(mStatus, k.mSubText, k.mSubText);
    for (s32 i = 0; i < cHintsMax; i++) {
        setTextColor(mHints[i].mWord, k.mSubText, k.mSubText);
    }
    setTextColor(mQuestionText, k.mText, k.mText);
    setTextColor(mNotes, k.mText, k.mText);
    paint(mNotesWellLine, sHighInks ? k.mSubText : cWellLine, sHighInks ? k.mSubText : cWellLine);
    setTextColor(mRichMeasure, k.mText, k.mText);
    setTextColor(mResultsNumber, k.mSubText, k.mSubText);
    setTextColor(mHdrTitle, k.mText, k.mText);
    setTextColor(mHdrValue, k.mAccent, k.mAccent);
    eachGraphWord([&](TextBox* pBox, bool name) { setTextColor(pBox, name ? k.mText : k.mSubText, name ? k.mText : k.mSubText); });
    for (s32 i = 0; i < mRowsMade; i++) {
        paint(mRows[i].mMark, k.mChanged, k.mChanged);
    }
    // A pooled row button keeps its style while it shows the same button of the same row (useRowChip): its word is
    // coloured again where it is placed, an arrow only here.
    for (s32 i = 0; i < mRowChipCount; i++) {
        if (mRowChips[i].mButton == ChipLess || mRowChips[i].mButton == ChipMore) {
            setTextColor(mRowChips[i].mChip.mText, k.mAccent, k.mAccent);
        }
    }
}

// The pane of the summary's graphs and the words round them.
bool NebulaSettingsScreen::makeGraphWords() {
    mSummaryPane = mQuestionBody->GetLayout()->NewPane< SummaryPane >();
    mSummaryPane->SetName("NsSummary");
    mSummaryPane->mBasePosition = 4;
    mQuestionBody->AppendChild(mSummaryPane);
    mSummaryPane->SetVisible(false);
    bool made = true;
    const auto make = [&](const char* pName, s32 which, u32 number, u32 room, f32 size, u32 color, s32 anchor) {
        const MR::FormattedName name("NsGr%s%d_%u", pName, static_cast< int >(which), number);
        TextBox* const pBox = makeText(mKits, mQuestionBody, name.c_str(), room);
        made = made && pBox != nullptr;
        if (pBox != nullptr) {
            setTextStyle(pBox, size, color, color, anchor);
            pBox->SetVisible(false);
        }
        return pBox;
    };
    for (s32 g = 0; g < 2; g++) {
        GraphWords& rWords = mGraphWords[g];
        rWords.mName = make("Name", g, 0, 48, cGraphNameSize, ink().mText, 3);
        rWords.mHint = make("Hint", g, 0, 48, cGraphLabelSize, ink().mSubText, 3);
        for (u32 i = 0; i < NebulaBenchmarkSummary::cReferences; i++) {
            rWords.mReferences[i] = make("Ref", g, i, 16, cGraphLabelSize, ink().mSubText, 5);
        }
        for (u32 i = 0; i < NebulaBenchmarkSummary::cTicksMost; i++) {
            rWords.mTicks[i] = make("Tick", g, i, 16, cGraphLabelSize, ink().mSubText, 5);
        }
        rWords.mStageWord = make("Word", g, 0, 24, cGraphLabelSize, ink().mSubText, 5);
        for (u32 i = 0; i < NebulaBenchmarkSummary::cStagesMost; i++) {
            rWords.mStages[i] = make("Stage", g, i, 4, cGraphLabelSize, ink().mSubText, 4);
        }
    }
    return made;
}

// Every word round the graphs, and whether it is a graph's name.
template < class Do >
void NebulaSettingsScreen::eachGraphWord(Do call) {
    for (GraphWords& rWords : mGraphWords) {
        call(rWords.mName, true);
        call(rWords.mHint, false);
        call(rWords.mStageWord, false);
        for (TextBox* const pBox : rWords.mReferences) {
            call(pBox, false);
        }
        for (TextBox* const pBox : rWords.mTicks) {
            call(pBox, false);
        }
        for (TextBox* const pBox : rWords.mStages) {
            call(pBox, false);
        }
    }
}

void NebulaSettingsScreen::hideGraphs() {
    mSummaryPane->SetVisible(false);
    eachGraphWord([](TextBox* pBox, bool) { pBox->SetVisible(false); });
}

// The next box of the pool the results window's cells are drawn with, hidden until a page needs it.
bool NebulaSettingsScreen::addCellBox() {
    const s32 i = mCellBoxesMade;
    const MR::FormattedName name("NsCell%d", static_cast< int >(i));
    TextBox* const pBox = makeText(mKits, mQuestionBody, name.c_str(), 48);
    if (pBox == nullptr) {
        return false;
    }
    setTextStyle(pBox, cTableSize, ink().mText, ink().mText, 3);
    setInfluencedAlphaRecursive(pBox, 0);
    pBox->SetVisible(false);
    mCellBoxes.room(static_cast< u32 >(i) + 1)[i] = pBox;
    mCellBoxesMade++;
    return true;
}

// Where everything goes for the screen's shape: the window as large as the screen allows, at most cMaxWidth wide.
void NebulaSettingsScreen::arrange(bool narrowest) {
    readScreen(&mWidth, &mHeight);
    mTextSizeChosen = static_cast< s32 >(NebulaHost::option(NEBULA_OPTION_MENU_TEXT_SIZE));
    mWindowDp = static_cast< s32 >(NebulaHost::option(NEBULA_OPTION_WINDOW_WIDTH_DP));
    mScreenWidth = mWidth;
    mScreenHeight = mHeight;
    // The menu's size: the player's, or large enough that its text is readable on this screen.
    const s32 chosen = static_cast< s32 >(NebulaHost::option(NEBULA_OPTION_MENU_TEXT_SIZE));
    const s32 wide = static_cast< s32 >(NebulaHost::option(NEBULA_OPTION_WINDOW_WIDTH_DP));
    mZoom = 1.0f;
    if (chosen != 0) {
        mZoom = static_cast< f32 >(chosen) / 100.0f;
    } else if (wide > 0) {
        const f32 textDp = cTextSize * static_cast< f32 >(wide) / mWidth;
        mZoom = textDp < cReadableTextDp ? cReadableTextDp / textDp : 1.0f;
        mZoom = mZoom > cZoomMax ? cZoomMax : mZoom;
    }
    // What is not rows, in the menu's units: the margins, the window's inside, the tabs and the footer. The title goes
    // first on a short screen; whatever size is asked for, rows stay: three for the size the screen chose, two for the player's.
    const f32 titleRoom = cTitleSize + 12.0f;
    const f32 around = NebulaSettingsLayout::around();
    const f32 largest = mHeight / (around + NebulaSettingsLayout::cRowLeast * (chosen != 0 ? 2.0f : NebulaSettingsLayout::cRowsLeast) + 1.0f);
    const f32 widest = mWidth / (cMinWindowWidth + cMargin * 2.0f);
    mZoom = mZoom > largest ? largest : mZoom;
    mZoom = mZoom > widest ? widest : mZoom;
    if (narrowest) {
        // The fit test: the window at its narrowest in the menu's units (a smaller screen or a larger text size scales
        // the whole menu instead).
        mWidth = (cMinWindowWidth + cMargin * 2.0f) * mZoom;
    }
    // The title where the list keeps cTitledRows rows beside it (a picture higher than 16:9's).
    const bool titled = mHeight / mZoom >= around + titleRoom + NebulaSettingsLayout::cRowLeast * NebulaSettingsLayout::cTitledRows;
    const f32 dpUnit = wide > 0 ? static_cast< f32 >(wide) / mScreenWidth * mZoom : 0.0f;
    mTitle->SetVisible(titled);
    mWidth /= mZoom;
    mHeight /= mZoom;
    mRoot->mScale = Vec2f(mZoom, mZoom);
    mPanelWidth = mWidth - cMargin * 2.0f;
    mPanelWidth = mPanelWidth > cMaxWidth ? cMaxWidth : mPanelWidth;
    mPanelHeight = mHeight - cMargin * 2.0f;
    const f32 top = mPanelHeight * 0.5f - NebulaSettingsLayout::cPadY;
    mLeft = -mPanelWidth * 0.5f + NebulaSettingsLayout::cPadX;
    mRight = mPanelWidth * 0.5f - NebulaSettingsLayout::cPadX;
    mTitleY = top - cTitleSize * 0.5f;
    mTabY = top - (titled ? titleRoom : 0.0f) - cTabHeight * 0.5f;
    mListTop = mTabY - cTabHeight * 0.5f - NebulaSettingsLayout::cTabFoot;
    mFooterY = -mPanelHeight * 0.5f + NebulaSettingsLayout::cPadY + cButtonHeight * 0.5f;
    mStatusY = mFooterY + cButtonHeight * 0.5f + NebulaSettingsLayout::cStatusGap + NebulaSettingsLayout::cStatusHeight * 0.5f;
    mListBottom = mStatusY + NebulaSettingsLayout::cStatusHeight * 0.5f + NebulaSettingsLayout::cStatusGap;
    // The list holds whole rows: at rest none is cut at its edges.
    const f32 room = mListTop - mListBottom;
    mTouchRows = mShown.input == NEBULA_SETTINGS_INPUT_TOUCH;
    mRowHeight = NebulaSettingsLayout::rows(room, NebulaSettingsLayout::leastRow(mTouchRows, dpUnit, room)).mHeight;
    mRowButton = NebulaSettingsLayout::rowButton(mRowHeight, cRowButtonLeast, cRowButtonMost);
    mKnob = NebulaSettingsLayout::rowButton(mRowHeight, cRowButtonLeast, cKnobSize);
    mValueRight = mRight - 16.0f;

    mDim->mSize = Ui::Size(mWidth * 1.5f, mHeight * 1.5f);
    mPanel->mSize = Ui::Size(mPanelWidth, mPanelHeight);
    mShadow->mSize = Ui::Size(mPanelWidth, mPanelHeight);
    mShadow->mTranslate = Vec3f(6.0f, -6.0f, 0.0f);
    mQuestionDim->mSize = Ui::Size(mWidth * 1.5f, mHeight * 1.5f);
    if (!mHome) {
        mQuestionPanel->mSize = Ui::Size(cQuestionWidth, cQuestionHeight);
        mQuestionShadow->mSize = Ui::Size(cQuestionWidth, cQuestionHeight);
    }
    mQuestionShadow->mTranslate = Vec3f(6.0f, -6.0f, 0.0f);
}

// The fit test's page (MR::checkSettingsFit): rView's texts in the language NebulaText gives now, laid out in the
// narrowest window the menu takes, every row as if in sight. The lines cut short and those still over their room.
void NebulaSettingsScreen::checkFit(const NebulaSettingsView& rView, u32* pCut, u32* pOver) {
    arrange(true);
    mShown.copyFrom(rView);
    sFitCount = {0, 0};
    fillTexts(mShown, nullptr);
    mFitAll = true;
    place(mShown);
    mFitAll = false;
    *pCut = sFitCount.mCut;
    *pOver = sFitCount.mOver;
}

// The menu as it was before the fit test: the screen's window, rView's texts in the played language.
void NebulaSettingsScreen::endFitCheck(const NebulaSettingsView& rView) {
    arrange();
    mShown.copyFrom(rView);
    fillTexts(mShown, nullptr);
}

void NebulaSettingsScreen::fillButton(Button& rButton, const char* pWordId) {
    MR::Text16 text;
    f32 height = 0.0f;
    getText(text, pWordId);
    setText(rButton.mChip.mText, text.c_str());
    measure(rButton.mChip.mText, 4000.0f, &rButton.mWordWidth, &height);
}

// The texts in the played language, again for whatever changed from `pShown` (all of them when it is null): the page
// names, the rows, the line under the page, the hints and the question.
__attribute__((noinline)) void NebulaSettingsScreen::fillTexts(const NebulaSettingsView& rView, const NebulaSettingsView* pShown) {
    MR::Text16 text;
    f32 width = 0.0f;
    f32 height = 0.0f;
    if (pShown == nullptr) {
        getText(text, "SettingsTitle");
        setText(mTitle, text.c_str());
        measure(mTitle, 4000.0f, &width, &height);
    }
    ensureTabs(static_cast< s32 >(rView.page_count));
    ensureRows(static_cast< s32 >(rView.total_rows));
    if (!mBuilt) {
        return;
    }
    // The page names, when they are new.
    bool samePages = pShown != nullptr && pShown->page_count == rView.page_count;
    for (u32 i = 0; samePages && i < rView.page_count; i++) {
        samePages = MR::isEqualString(pShown->pages[i], rView.pages[i]);
    }
    if (!samePages) {
        for (s32 i = 0; i < mTabsMade; i++) {
            Chip& rTab = mTabs[i];
            rTab.mRoot->SetVisible(i < static_cast< s32 >(rView.page_count));
            if (i >= static_cast< s32 >(rView.page_count)) {
                continue;
            }
            translateLine(text, rView.pages[i], false);
            setLine(rTab.mText, mTabLines[i], text.c_str());
        }
    }
    // A screen of its own's place: its parts in the played language, joined ("Mods » Mod Name"); the last one a name
    // shown as is when the view says so.
    if (rView.crumb_count > 0 && (pShown == nullptr || !isSameCrumbs(*pShown, rView) || pShown->input != rView.input)) {
        MR::Text16 joined[2];
        s32 at = 0;
        const u32 count = rView.crumb_count < NEBULA_SETTINGS_CRUMBS_MAX ? rView.crumb_count : NEBULA_SETTINGS_CRUMBS_MAX;
        for (u32 i = 0; i < count; i++) {
            // Which part is a name: 1 the last, 2 the one before it.
            const bool name = rView.crumb_last_name != 0 && i + rView.crumb_last_name == count;
            if (i == 0) {
                translateLine(joined[0], rView.crumbs[i], name);
                continue;
            }
            MR::Text16 part;
            translateLine(part, rView.crumbs[i], name);
            const char16_t* const args[] = {joined[at].c_str(), part.c_str()};
            getExpanded(joined[1 - at], "SettingsJoinCrumb", args, 2);
            at = 1 - at;
        }
        setLine(mCrumb, mCrumbLine, joined[at].c_str());
    }
    const bool samePage = pShown != nullptr && pShown->page == rView.page && pShown->input == rView.input;
    s32 onPlace = 0;  // the mods on, counted
    const bool modLists = hasModLists(rView);
    for (s32 i = 0; i < mRowsMade; i++) {
        Row& rRow = mRows[i];
        const bool modOn = i < static_cast< s32 >(rView.total_rows) && modList(rView.rows[i]) == 1 &&
                           (rView.rows[i].flags & NEBULA_SETTINGS_ROW_HEADING) == 0;
        onPlace += modOn ? 1 : 0;
        const s32 place = modOn ? onPlace : 0;
        const bool shown = i < static_cast< s32 >(rView.total_rows);
        rRow.mRoot->SetVisible(shown);
        // A row whose data is unchanged keeps its text unless its number moved (a mod above it left the list).
        if (!shown || (samePage && rRow.mOnPlace == place && i < static_cast< s32 >(pShown->total_rows) &&
                       isSameRow(rView.rows[i], pShown->rows[i]))) {
            continue;
        }
        const NebulaSettingsRow& rData = rView.rows[i];
        const bool heading = (rData.flags & NEBULA_SETTINGS_ROW_HEADING) != 0;
        rRow.mOnPlace = place;
        // A mod's own option ("  NAME") keeps its indent.
        rRow.mIndented = rData.label[0] == ' ' && rData.label[1] == ' ';
        translateLine(text, rRow.mIndented ? rData.label + 2 : rData.label, (rData.flags & NEBULA_SETTINGS_ROW_LABEL_NAME) != 0);
        if (heading && modList(rData) >= 0) {
            TextBox* const pTitle = mModTitles[modList(rData)];
            f32 height = 0.0f;
            setText(pTitle, text.c_str());
            measure(pTitle, 4000.0f, &mModTitleWidths[modList(rData)], &height);
        }
        if (heading && modList(rData) < 0 && modLists) {
            // The line over the lists (a safe start's notice): broken to the window's width where the lists are placed.
            const u32 units = static_cast< u32 >(MR::textLength(text.c_str())) + 1;
            MR::copyText(mModNoticeText.room(units), text.c_str(), units);
            mModNoticeLimit = -1.0f;
        }
        if (modOn) {
            // Its place before its name, as the launcher's list numbers it: the name moves on, the digits take its place.
            const MR::FormattedName digits("%d   ", static_cast< int >(onPlace));
            const u32 digitsLength = static_cast< u32 >(strlen(digits.c_str()));
            const u32 nameLength = static_cast< u32 >(MR::textLength(text.c_str()));
            char16_t* const pText = text.grow(nameLength + 1, digitsLength + nameLength + 1);
            for (u32 k = nameLength + 1; k > 0; k--) {
                pText[digitsLength + k - 1] = pText[k - 1];
            }
            for (u32 k = 0; k < digitsLength; k++) {
                pText[k] = static_cast< char16_t >(digits.c_str()[k]);
            }
        }
        const u32 labelColor = heading                                          ? ink().mAccent
                               : (rData.flags & NEBULA_SETTINGS_ROW_OFF) != 0  ? ink().mDisabled
                                                                               : ink().mText;
        // A card's label stands centred under its picture.
        setTextStyle(rRow.mLabel, heading ? cHeadingSize : cTextSize, labelColor, labelColor,
                     (rData.flags & NEBULA_SETTINGS_ROW_CARD) != 0 ? 4 : 3);
        setLine(rRow.mLabel, rRow.mLabelLine, text.c_str());
        rRow.mLabelWidth = rRow.mLabelLine.mFullWidth;
        rRow.mRule->SetVisible(heading);
        rRow.mFrame->SetVisible(!heading && !(hasButtons(&rData) && rData.label[0] == '\0'));
        const bool key = !heading && NebulaRowButtons::isKey((rData.flags & NEBULA_SETTINGS_ROW_BINDING) != 0, rView.page == rView.controls_page);
        rRow.mValue->SetVisible(!heading && !hasButtons(&rData) && !key);
        rRow.mValueWidth = 0.0f;
        rRow.mValueLine.mFullWidth = 0.0f;
        rRow.mValueLine.mWidth = 0.0f;
        rRow.mMark->SetVisible(!heading && (rData.flags & NEBULA_SETTINGS_ROW_CHANGED) != 0);
        rRow.mButtonCount = 0;
        rRow.mButtonsVersion++;
        const auto addWord = [&](const MR::Text16& rWord, bool off) {
            RowButton& rButton = addRowButton(rRow);
            rButton.mOff = off;
            const u32 units = static_cast< u32 >(MR::textLength(rWord.c_str())) + 1;
            MR::copyText(rButton.mWord.room(units), rWord.c_str(), units);
            // A button's text is the same font at cRowButtonSize (makeChip; useRowChip measures it the same way).
            rButton.mWordWidth = richBox(this, rWord.c_str(), units - 1, cRowButtonSize);
        };
        if (key) {
            // The key's name whole (one of them is '-'), none, or that the row waits for one.
            translateLine(text, rData.value, (rData.flags & NEBULA_SETTINGS_ROW_NAME) != 0);
            addWord(text, (rData.flags & NEBULA_SETTINGS_ROW_OFF) != 0);
            continue;
        }
        if (hasButtons(&rData)) {
            // Their words, '|' between them, each as a value in the played language ('-' before one: unavailable).
            const char* pWord = rData.value;
            while (*pWord != 0) {
                const char* pEnd = strchr(pWord, '|');
                const bool off = *pWord == '-';
                if (off) {
                    pWord++;
                }
                const s32 length = pEnd != nullptr ? static_cast< s32 >(pEnd - pWord) : static_cast< s32 >(strlen(pWord));
                const MR::FormattedName word("%.*s", static_cast< int >(length), pWord);
                MR::Text16 translated;
                translateLine(translated, word.c_str(), false);
                addWord(translated, off);
                pWord = pEnd != nullptr ? pEnd + 1 : pWord + length;
            }
            continue;
        }
        if (heading) {
            continue;
        }
        // A binding whose input another control shares is red: both act together.
        const u32 valueColor = (rData.flags & NEBULA_SETTINGS_ROW_OFF) != 0       ? ink().mDisabled
                               : (rData.flags & NEBULA_SETTINGS_ROW_SHARED) != 0  ? ink().mWarning
                               : (rData.flags & NEBULA_SETTINGS_ROW_CHANGES) != 0 ? ink().mText
                                                                                  : ink().mDisabled;
        translateLine(text, rData.value, (rData.flags & NEBULA_SETTINGS_ROW_NAME) != 0);
        if ((rData.flags & NEBULA_SETTINGS_ROW_ACTIVE) != 0) {
            // Two spaces and the word for it after the value.
            MR::Text16 inUse;
            getText(inUse, "SettingsInUse");
            const u32 valueLength = static_cast< u32 >(MR::textLength(text.c_str()));
            const u32 inUseLength = static_cast< u32 >(MR::textLength(inUse.c_str()));
            char16_t* const pText = text.grow(valueLength + 1, valueLength + 2 + inUseLength + 1);
            pText[valueLength] = u' ';
            pText[valueLength + 1] = u' ';
            for (u32 k = 0; k <= inUseLength; k++) {
                pText[valueLength + 2 + k] = inUse.c_str()[k];
            }
        }
        // Between its arrows, centred; else at the row's end.
        setTextStyle(rRow.mValue, cTextSize, valueColor, valueColor, hasArrows(rData) ? 4 : 5);
        setLine(rRow.mValue, rRow.mValueLine, text.c_str());
        rRow.mValueWidth = rRow.mValueLine.mFullWidth;
    }

    const s32 hint = firstHint(rView);
    if (pShown != nullptr && pShown->status == rView.status && pShown->status_number == rView.status_number && pShown->help_as_is == rView.help_as_is &&
        MR::isEqualString(pShown->help, rView.help) && MR::isEqualString(pShown->status_text, rView.status_text) &&
        MR::isEqualString(pShown->long_text, rView.long_text) && pShown->page == rView.page && pShown->input == rView.input && firstHint(*pShown) == hint &&
        isSameChrome(*pShown, rView)) {
        return;
    }

    // The line under the page: what is happening, or the selected row's description.
    const char* pStatusId = nullptr;
    const char* pStatusText = rView.help;
    u32 statusColor = ink().mAccent;
    switch (rView.status) {
    case NEBULA_SETTINGS_STATUS_CAPTURE_KEY:
        // (A binding on CONTROLS takes one more input; a page's row has one key.)
        pStatusId = rView.page == rView.controls_page ? "SettingsCaptureKey" : "SettingsCaptureOneKey";
        break;
    case NEBULA_SETTINGS_STATUS_CAPTURE_PAD:
        pStatusId = "SettingsCapturePad";
        break;
    case NEBULA_SETTINGS_STATUS_MESSAGE:
        pStatusText = rView.status_text;
        statusColor = ink().mWarning;
        break;
    case NEBULA_SETTINGS_STATUS_DLSS_FAILED:
        pStatusId = "SettingsDlssFailed";
        statusColor = ink().mWarning;
        break;
    case NEBULA_SETTINGS_STATUS_XESS_FAILED:
        pStatusId = "SettingsXessFailed";
        statusColor = ink().mWarning;
        break;
    case NEBULA_SETTINGS_STATUS_SAVE_FAILED:
        pStatusId = "SettingsSaveFailed";
        statusColor = ink().mWarning;
        break;
    case NEBULA_SETTINGS_STATUS_PENDING:
        pStatusId = rView.status_number == 1 ? "SettingsPendingOne" : "SettingsPending";
        break;
    case NEBULA_SETTINGS_STATUS_APPLIED:
        pStatusId = "SettingsApplied";
        break;
    case NEBULA_SETTINGS_STATUS_PREPARING:
        pStatusId = "SettingsPreparing";
        break;
    case NEBULA_SETTINGS_STATUS_LANGUAGE_RESTART:
        pStatusId = "SettingsLanguageRestart";
        break;
    case NEBULA_SETTINGS_STATUS_MODS_RESTART:
        pStatusId = "SettingsModsRestart";
        break;
    case NEBULA_SETTINGS_STATUS_GPU_RESTART:
        pStatusId = "SettingsGpuRestart";
        break;
    case NEBULA_SETTINGS_STATUS_RENDERER_RESTART:
        pStatusId = "SettingsRendererRestart";
        break;
    default:
        statusColor = ink().mSubText;
        break;
    }
    if (pStatusId != nullptr) {
        getNumbered(mStatusText, pStatusId, rView.status_number);
    } else if (rView.status == NEBULA_SETTINGS_STATUS_HELP && rView.help_as_is != 0) {
        fromUtf8(mStatusText, 0, pStatusText);  // already in the played language (a mod's refusal)
    } else {
        translateLine(mStatusText, pStatusText, false);
    }
    setTextColor(mStatus, statusColor, statusColor);
    setLine(mStatus, mStatusLine, mStatusText.c_str());

    // The hints: changing (pressing, on a row of buttons; moving a mod), the page's own key, the pages.
    static const s32 cPageKeys[cHintsMax] = {KeyChange, KeyUndo, KeyPage};
    static const char* const cPageWords[cHintsMax] = {"SettingsHintChange", "SettingsHintUndo", "SettingsHintPage"};
    static const s32 cControlsKeys[cHintsMax] = {KeyBind, KeyUndo, KeyPage};
    static const char* const cControlsWords[cHintsMax] = {"SettingsHintBind", "SettingsHintClear", "SettingsHintPage"};
    static const char* const cFirstWords[] = {nullptr, "SettingsHintPress", "SettingsHintPickUp", "SettingsHintPutDown"};
    for (s32 i = 0; i < cHintsMax; i++) {
        Hint& rHint = mHints[i];
        const bool binding = hint == HintBind;
        s32 key = binding ? cControlsKeys[i] : cPageKeys[i];
        const char* pWord = binding ? cControlsWords[i] : cPageWords[i];
        if (i == 0 && binding && rView.page != rView.controls_page) {
            pWord = cPageWords[0];  // one key, changed and not added to
        }
        if (i == 0 && hint == HintNone) {
            key = -1;
            pWord = nullptr;
        } else if (i == 0 && hint != HintChange && !binding) {
            key = KeyPress;
            pWord = cFirstWords[hint];
        } else if (i > 0 && rView.locked != 0) {
            // A question or a screen of its own: no page is turned, nothing behind it undone.
            key = -1;
            pWord = nullptr;
        }
        fillKeyCap(rHint.mKey, key, rView.input);
        const bool faint = i == 1 && !binding && rView.pending == 0;  // nothing to undo
        dimKeyCap(rHint.mKey, faint);
        setTextColor(rHint.mWord, faint ? ink().mDisabled : ink().mSubText, faint ? ink().mDisabled : ink().mSubText);
        text.room(1);
        if (pWord != nullptr && rView.input != NEBULA_SETTINGS_INPUT_TOUCH) {
            getText(text, pWord);
        }
        setText(rHint.mWord, text.c_str());
        measure(rHint.mWord, 4000.0f, &rHint.mWordWidth, &height);
    }
    // The footer: Apply and Back on a page; on a screen of its own one button, its word the screen's (Done with Apply's
    // key, a question's safe no or Back with Back's), or none.
    const bool ownWord = rView.footer_word != nullptr && rView.footer_word[0] != '\0';
    for (s32 i = 0; i < FooterNum; i++) {
        Button& rButton = mFooter[i];
        const bool screenWord = ownWord && rView.footer != NEBULA_SETTINGS_FOOTER_PAGE;
        if (screenWord) {
            translateLine(text, rView.footer_word, false);
            setText(rButton.mChip.mText, text.c_str());
            measure(rButton.mChip.mText, 4000.0f, &rButton.mWordWidth, &height);
        } else {
            fillButton(rButton, i == FooterApply ? "SettingsApply" : "SettingsBack");
        }
        fillKeyCap(rButton.mKey, i == FooterApply ? KeyApply : KeyBack, rView.input);
        setOff(rButton, i == FooterApply && rView.footer == NEBULA_SETTINGS_FOOTER_PAGE && rView.pending == 0);
    }

    // A question over the page.
    s32 question = -1;
    if (mHome) {
        return;
    }
    for (s32 i = 0; i < cQuestionNum; i++) {
        const Question& rAsked = cQuestions[i];
        if (rView.status == rAsked.mStatus && picks(rAsked.mWhen, rView.status_number)) {
            question = i;
        }
    }
    if (question != mQuestionShown) {
        if (question >= 0 && mQuestionShown < 0) {
            mQuestionIn = 0.0f;
            mTurnIn = 1.0f;
        } else if (question >= 0) {
            // Leading on drops in; back to the results window it only fades in.
            mTurnIn = 0.0f;
            mTurnDrops = cQuestions[question].mStatus != NEBULA_SETTINGS_STATUS_BENCHMARK_RESULTS;
            mTurnFromWidth = mQuestionPanel->mSize.width;
            mTurnFromHeight = mQuestionPanel->mSize.height;
        }
        mQuestionShown = question;
        setQuestion(question);
        if (question >= 0) {
            MR::startSystemSE("SE_SY_TALK_FOCUS_ITEM");
        }
    }
    if (question < 0) {
        return;
    }
    const Question& rQuestion = cQuestions[question];
    if (rView.status == NEBULA_SETTINGS_STATUS_BENCHMARK_RESULTS) {
        fillResults(rView);
        for (s32 i = 0; i < mChoiceCount; i++) {
            fillKeyCap(mChoices[i].mKey, rQuestion.mKeys[i], rView.input);
        }
        return;
    }
    if (rView.status == NEBULA_SETTINGS_STATUS_BENCHMARK_ASK || rView.status == NEBULA_SETTINGS_STATUS_LEAVE || isSendScreen(rView.status)) {
        fillLongQuestion(rView, rQuestion);
        return;
    }
    if (rView.status == NEBULA_SETTINGS_STATUS_HDR_CALIBRATION) {
        fillHdr(rView, rQuestion);
        return;
    }
    if (rView.status == NEBULA_SETTINGS_STATUS_LICENSE || rView.status == NEBULA_SETTINGS_STATUS_MOD_ABOUT ||
        rView.status == NEBULA_SETTINGS_STATUS_RETRO_PHONE) {
        static MR::GrowBuffer< char16_t > shown;
        MR::Text16 pageText;
        if (rView.status == NEBULA_SETTINGS_STATUS_RETRO_PHONE) {
            fromUtf8(pageText, 0, rView.long_text);
        } else if (rView.status_number > 0) {
            // Its number, then the page.
            getNumbered(pageText, "SettingsLicensePage", rView.status_number);
            u32 used = static_cast< u32 >(MR::textLength(pageText.c_str()));
            char16_t* const pNumber = pageText.grow(used + 1, used + 3);
            pNumber[used++] = u'\n';
            pNumber[used++] = u'\n';
            pNumber[used] = 0;
            fromUtf8(pageText, used, rView.long_text);
        } else if (rView.status == NEBULA_SETTINGS_STATUS_MOD_ABOUT) {
            // A picture page without its picture: its number, its caption (when it has one), then why (it loads,
            // can't be read, is missing).
            const s32 code = -rView.status_number;
            const char* const pState = code % 4 == 3   ? "SettingsModPictureMissing"
                                       : code % 4 == 2 ? "SettingsModPictureFailed"
                                                       : "SettingsModPictureLoading";
            if (code / 4 > 0) {
                MR::Text16 state;
                getText(state, pState);
                getNumbered(pageText, "SettingsLicensePage", code / 4);
                u32 used = static_cast< u32 >(MR::textLength(pageText.c_str()));
                if (rView.long_text != nullptr && rView.long_text[0] != 0) {
                    char16_t* const pGap = pageText.grow(used + 1, used + 3);
                    pGap[used++] = u'\n';
                    pGap[used++] = u'\n';
                    pGap[used] = 0;
                    fromUtf8(pageText, used, rView.long_text);
                    used = static_cast< u32 >(MR::textLength(pageText.c_str()));
                }
                const u32 stateLength = static_cast< u32 >(MR::textLength(state.c_str()));
                char16_t* const pText = pageText.grow(used + 1, used + stateLength + 3);
                pText[used++] = u'\n';
                pText[used++] = u'\n';
                for (u32 i = 0; i < stateLength; i++) {
                    pText[used++] = state.c_str()[i];
                }
                pText[used] = 0;
            } else {
                getText(pageText, pState);
            }
        } else {
            getText(pageText, rView.status_number == -2 ? "SettingsLicenseFailed" : "SettingsLicenseLoading");
        }
        const char16_t* page = pageText.c_str();
        u32 pageLength = 0;
        while (page[pageLength] != 0) {
            pageLength++;
        }
        const f32 pageRoom = mPanelWidth - cLicenseInset * 2.0f - cQuestionMargin * 2.0f;
        // A mod's description styled (MODQA-032): its headings, cards, marks and badges drawn as they read.
        if (rView.status == NEBULA_SETTINGS_STATUS_MOD_ABOUT && fillRichPage(page, pageLength, pageRoom)) {
            for (s32 i = 0; i < mChoiceCount; i++) {
                fillKeyCap(mChoices[i].mKey, rQuestion.mKeys[i], rView.input);
            }
            return;
        }
        hideRichPage();
        if (NebulaRichPage::marked(page, pageLength)) {
            // Too many pieces for the panes: drawn plain, its marks left out.
            char16_t* const pPlain = mRichScratch.room(pageLength * 2 + 1);
            pageLength = NebulaRichPage::unmark(page, pageLength, pPlain);
            pPlain[pageLength] = 0;
            page = pPlain;
        }
        setAnchor(mQuestionText, 3);
        setTextSize(mQuestionText, cLicenseTextSize);
        mQuestionText->GrowTextRoom(pageLength);
        // Lines broken at the last space that fits, measured once for a page: the box alone would break inside a word.
        static u32 shownLength = 0;
        static f32 shownRoom = 0.0f;  // the width they were broken for
        char16_t* const pShown = shown.room(static_cast< u32 >(pageLength) + 1);
        bool samePage = shownLength == pageLength && shownRoom == pageRoom;
        for (u32 i = 0; samePage && i < pageLength; i++) {
            samePage = page[i] == pShown[i] || (page[i] == u' ' && pShown[i] == u'\n');
        }
        if (!samePage) {
            memcpy(pShown, page, pageLength * sizeof(char16_t));
            pShown[pageLength] = 0;
            shownLength = pageLength;
            shownRoom = pageRoom;
            u32 lineStart = 0;
            u32 lastSpace = 0;
            for (u32 i = 0; i <= pageLength; i++) {
                if (i != pageLength && pShown[i] != u' ' && pShown[i] != u'\n') {
                    continue;
                }
                mQuestionText->SetString(pShown + lineStart, i - lineStart);
                measure(mQuestionText, 4000.0f, &width, &height);
                if (width > pageRoom && lastSpace > lineStart) {
                    pShown[lastSpace] = u'\n';
                    lineStart = lastSpace + 1;
                }
                if (i != pageLength) {
                    if (pShown[i] == u'\n') {
                        lineStart = i + 1;
                    } else {
                        lastSpace = i;
                    }
                }
            }
        }
        mQuestionText->SetString(pShown, shownLength);
        measure(mQuestionText, pageRoom, &width, &height);
        mQuestionInk = height;
        for (s32 i = 0; i < mChoiceCount; i++) {
            fillKeyCap(mChoices[i].mKey, rQuestion.mKeys[i], rView.input);
        }
        return;
    }
    setAnchor(mQuestionText, 4);
    const char* pText = rView.status_number == 1 ? rQuestion.mTextOne : rQuestion.mText;
    if (rView.status == NEBULA_SETTINGS_STATUS_JOYCON) {
        // Paired, both halves here (hold L and R), or one missing (connect them).
        const s32 halves = NEBULA_JOYCON_LEFT | NEBULA_JOYCON_RIGHT;
        pText = (rView.status_number & NEBULA_JOYCON_PAIRED) != 0 ? "SettingsJoyConPaired"
                : (rView.status_number & halves) == halves     ? "SettingsJoyConPress"
                                                               : "SettingsJoyConConnect";
    }
    getNumbered(text, pText, rView.status_number);
    if (rView.status == NEBULA_SETTINGS_STATUS_MOD_COLOR && rView.status_text != nullptr) {
        fromUtf8(text, 0, rView.status_text);
    }
    if ((rView.status == NEBULA_SETTINGS_STATUS_MODS_CODE_ASK || rView.status == NEBULA_SETTINGS_STATUS_MOD_FORGET_ASK ||
         rView.status == NEBULA_SETTINGS_STATUS_MOD_RESET_ASK) &&
        rView.status_text != nullptr && rView.status_text[0] != 0) {
        // The mod's name above the question: more than one can wait for an answer (a removed mod's: its id).
        MR::Text16 asked;
        getNumbered(asked, pText, rView.status_number);
        fromUtf8(text, 0, rView.status_text);
        u32 used = static_cast< u32 >(MR::textLength(text.c_str()));
        const u32 askedLength = static_cast< u32 >(MR::textLength(asked.c_str()));
        char16_t* const pNamed = text.grow(used, used + askedLength + 3);
        pNamed[used++] = u'\n';
        pNamed[used++] = u'\n';
        for (u32 i = 0; i < askedLength; i++) {
            pNamed[used++] = asked.c_str()[i];
        }
        pNamed[used] = 0;
    }
    setTextSize(mQuestionText, cTextSize + 1.0f);
    setText(mQuestionText, text.c_str());
    // Too long for its window: broken at its spaces (or, written without spaces, between characters), then smaller if need be.
    const f32 room = cQuestionWidth - 48.0f;
    measure(mQuestionText, 4000.0f, &width, &height);
    if (width > room) {
        bool spaced = false;
        for (const char16_t* p = text.c_str(); *p != 0; p++) {
            spaced = spaced || *p == u' ';
        }
        if (spaced) {
            wrapWords(mQuestionText, text.c_str(), room, &width, &height);
        } else {
            breakLines(mQuestionText, text.c_str(), room, &width, &height);
        }
    }
    // Still too wide (a word longer than the window): smaller, down to cLeastScale of its size, as the long questions.
    f32 size = cTextSize + 1.0f;
    if (width > room) {
        size *= clamp(room / width, cLeastScale, 1.0f);
        setTextSize(mQuestionText, size);
        measure(mQuestionText, 4000.0f, &width, &height);
        if (width > room) {
            sFitCount.mOver++;
        }
    }
    mQuestionInk = height - (cCapTop + 1.0f - cBaseline) * size;
    // The answers' keys follow what the player last used.
    for (s32 i = 0; i < mChoiceCount; i++) {
        Button& rChoice = mChoices[i];
        fillKeyCap(rChoice.mKey, rQuestion.mKeys[i], rView.input);
    }
}

// The question's answers as the game's buttons, for the pointer; the keys and controllers answer through the host.
void NebulaSettingsScreen::setQuestion(s32 question) {
    hideQuestionExtras();
    mChoiceCount = question >= 0 ? cQuestions[question].mChoiceCount : 0;
    for (s32 i = 0; i < ChoiceNum; i++) {
        Button& rChoice = mChoices[i];
        rChoice.mChip.mRoot->SetVisible(i < mChoiceCount);
        rChoice.mChip.mFocusLevel = 0.0f;
        // Another question's answer: never drawn moving from the last question's button in its place.
        rChoice.mChip.mRoot->RenewDrawIdentity();
        if (i < mChoiceCount) {
            fillButton(rChoice, cQuestions[question].mWords[i]);
            rChoice.mAction = cQuestions[question].mActions[i];
        }
    }
    mQuestion->SetVisible(question >= 0);
    const bool bar = question >= 0 && isDownloading(cQuestions[question].mStatus);
    mProgressTrack->SetVisible(bar);
    mProgressFill->SetVisible(bar);
    mJoyCon->SetVisible(question >= 0 && cQuestions[question].mStatus == NEBULA_SETTINGS_STATUS_JOYCON);
    mJoyConPaired = false;
    for (s32 half = 0; half < 2; half++) {
        mHalves[half].mPresses = -1;
        mHalves[half].mPop = 0.0f;
    }
}

// The HOME Menu as the host has it: its title and rows, or "are you sure?" and its answers; the selected one focused.
void NebulaSettingsScreen::fillHome(s32 homeView) {
    if ((homeView & cLauncherView) != 0) {
        fillLauncher(homeView);
        return;
    }
    if (mHomeView >= 0 && (mHomeView & cLauncherView) != 0) {
        mHomeView = -1;  // the HOME Menu opened over the launcher's screen: its texts all again
    }
    // HOME reuses the modal, but never its progress bar or controller-pairing illustration.
    mProgressTrack->SetVisible(false);
    mProgressFill->SetVisible(false);
    mJoyCon->SetVisible(false);
    hideQuestionExtras();
    mQuestionText->SetVisible(true);
    setAnchor(mQuestionText, 4);
    const s32 asking = homeView >> 8 & 0xFF;
    if (mHomeView < 0 || asking != (mHomeView >> 8 & 0xFF)) {
        MR::Text16 text;
        f32 width = 0.0f;
        f32 height = 0.0f;
        if (asking == 0) {
            getText(text, "HomeMenuTitle");
            setTextSize(mQuestionText, cTitleSize);
        } else {
            // The question, then what it costs, a blank line between.
            const u32 length = static_cast< u32 >(getText(text, asking == 1 ? "QuitQuestion" : "ResetQuestion"));
            MR::Text16 cost;
            const u32 costLength = static_cast< u32 >(getText(cost, "UnsavedLost"));
            char16_t* const pText = text.grow(length + 1, length + 2 + costLength + 1);
            pText[length] = u'\n';
            pText[length + 1] = u'\n';
            for (u32 k = 0; k <= costLength; k++) {
                pText[length + 2 + k] = cost.c_str()[k];
            }
            setTextSize(mQuestionText, cTextSize + 1.0f);
        }
        setText(mQuestionText, text.c_str());
        measure(mQuestionText, (asking == 0 ? cHomeWidth : cQuestionWidth) - 48.0f, &width, &height);
        mChoiceCount = asking == 0 ? cHomeRowNum : cHomeAnswerNum;
        for (s32 i = 0; i < ChoiceNum; i++) {
            Button& rChoice = mChoices[i];
            rChoice.mChip.mRoot->SetVisible(i < mChoiceCount);
            rChoice.mChip.mFocusLevel = 0.0f;
            if (i < mChoiceCount) {
                fillButton(rChoice, asking == 0 ? cHomeRows[i] : cHomeAnswers[i]);
                fillKeyCap(rChoice.mKey, -1, 0);
            }
        }
        const f32 panelWidth = asking == 0 ? cHomeWidth : cQuestionWidth;
        const f32 panelHeight = asking == 0 ? cPad * 2.0f + cTitleSize + 18.0f + cButtonHeight * cHomeRowNum + cHomeGap * (cHomeRowNum - 1)
                                            : cQuestionHeight;
        mQuestionPanel->mSize = Ui::Size(panelWidth, panelHeight);
        mQuestionShadow->mSize = Ui::Size(panelWidth, panelHeight);
        mQuestion->SetVisible(true);
    }
    mHomeView = homeView;
    const s32 selected = homeView & 0xFF;
    mFocusButton = selected < mChoiceCount ? &mChoices[selected] : nullptr;
}

// Launcher mode's home screen as the host has it: its title over its rows, or an update's notice over its answers; the
// selected one focused. Placed as the HOME Menu (placeHome: page 0 its list, the notice a question).
void NebulaSettingsScreen::fillLauncher(s32 view) {
    mProgressTrack->SetVisible(false);
    mProgressFill->SetVisible(false);
    mJoyCon->SetVisible(false);
    hideQuestionExtras();
    mQuestionText->SetVisible(true);
    setAnchor(mQuestionText, 4);
    const s32 page = view >> 8 & 0xFF;
    const bool notice = page != 0;
    const bool threeRows = (view & cLauncherNoBenchmark) != 0;
    const char* const* const pRows = threeRows ? cLauncherRowsNoBenchmark : cLauncherRows;
    const s32 rowNum = threeRows ? cLauncherRowNum - 1 : cLauncherRowNum;
    const s32 steps = view >> cLauncherNotesShift;
    if (mHomeView < 0 || (view & cLauncherScreen) != (mHomeView & cLauncherScreen)) {
        MR::Text16 text;
        f32 width = 0.0f;
        f32 height = 0.0f;
        if (!notice) {
            getText(text, "LauncherTitle");
            setTextSize(mQuestionText, cTitleSize);
        } else {
            // "Nebula {v} is available". The text is a language pack's to replace: as much of it, every "{v}" the version,
            // as fits its room, whatever the text says.
            MR::Text16 pattern;
            const s32 patternLength = getText(pattern, "LauncherUpdate");
            char16_t version[cLauncherVersionUnits + 1];
            const s32 versionLength = NebulaLauncher::readText(0, version, cLauncherVersionUnits + 1);
            const s32 headRoom = (patternLength > 0 ? patternLength : 0) + versionLength;
            char16_t* const pText = text.room(static_cast< u32 >(headRoom) + 1);
            s32 length = 0;
            for (const char16_t* p = pattern.c_str(); *p != 0 && length < headRoom; p++) {
                if (p[0] == u'{' && p[1] == u'v' && p[2] == u'}') {
                    for (s32 k = 0; k < versionLength && length < headRoom; k++) {
                        pText[length++] = version[k];
                    }
                    p += 2;
                    continue;
                }
                pText[length++] = *p;
            }
            pText[length] = 0;
            setTextSize(mQuestionText, cNoticeHeadSize);
        }
        const f32 panelWidth = notice ? NebulaSettingsLayout::noticeWidth(mWidth) : cHomeWidth;
        if (notice) {
            mPointerMode = false;  // it opens on the host's answer until the pointer moves
            const f32 room = panelWidth - cPad * 2.0f;
            breakLines(mQuestionText, text.c_str(), room, &width, &height);
            // A head (a language pack's) that leaves its notes too little of this screen: smaller, step by step, down to
            // cLeastScale (the menu's floor for any narrowed text).
            const f32 most = mHeight - cMargin * 2.0f;
            for (f32 size = cNoticeHeadSize * 0.92f; height > most * 0.4f && size >= cNoticeHeadSize * cLeastScale; size *= 0.92f) {
                setTextSize(mQuestionText, size);
                breakLines(mQuestionText, text.c_str(), room, &width, &height);
            }
            MR::Text16 notes;
            const s32 units = NebulaLauncher::readText(1, notes.room(cLauncherNotesUnits + 1), cLauncherNotesUnits + 1);
            const f32 answers = cQuestionMargin + cButtonHeight;
            const f32 well = panelWidth - cQuestionMargin * 2.0f;
            const f32 wellMost = NebulaSettingsLayout::noticeWellMost(most, cQuestionMargin, height, answers);
            f32 content = 0.0f;
            mNotesRich = units > 0 && fillNotes(notes.c_str(), static_cast< u32 >(units), well, wellMost);
            if (mNotesRich) {
                content = mRichLayout->mHeight + cWellPadY * 2.0f;
            } else if (units > 0) {
                f32 notesWidth = 0.0f;
                f32 notesHeight = 0.0f;
                for (bool scrolls = false;; scrolls = true) {
                    breakLines(mNotes, notes.c_str(), NebulaSettingsLayout::noticeTextWidth(well, scrolls), &notesWidth, &notesHeight);
                    content = static_cast< f32 >(countLines(notesHeight, cTextSize)) * cNotesPitch + cWellPadY * 2.0f;
                    if (scrolls || content <= wellMost) {
                        break;
                    }
                }
            }
            mNotice = NebulaSettingsLayout::notice(cQuestionHeight, most, cQuestionMargin, height, answers, content);
        } else {
            setText(mQuestionText, text.c_str());
            measure(mQuestionText, cHomeWidth - 48.0f, &width, &height);
        }
        const s32 noUpdate = (view & cLauncherNoticeInstall) != 0 ? 0 : 1;
        mChoiceCount = notice ? cLauncherNoticeNum - noUpdate : rowNum;
        for (s32 i = 0; i < ChoiceNum; i++) {
            Button& rChoice = mChoices[i];
            rChoice.mChip.mRoot->SetVisible(i < mChoiceCount);
            rChoice.mChip.mFocusLevel = 0.0f;
            if (i < mChoiceCount) {
                fillButton(rChoice, notice ? cLauncherNotice[i + noUpdate] : pRows[i]);
                fillKeyCap(rChoice.mKey, -1, 0);
            }
        }
        const f32 panelHeight = notice ? mNotice.mHeight
                                       : cPad * 2.0f + cTitleSize + 18.0f + cButtonHeight * rowNum +
                                             cHomeGap * (rowNum - 1);
        mQuestionPanel->mSize = Ui::Size(panelWidth, panelHeight);
        mQuestionShadow->mSize = Ui::Size(panelWidth, panelHeight);
        mQuestion->SetVisible(true);
    }
    mNotesShown = notice && mNotice.mBottom < mNotice.mTop;
    mNotesWellLine->SetVisible(mNotesShown);
    mNotesWell->SetVisible(mNotesShown);
    mNotes->SetVisible(mNotesShown && !mNotesRich);
    if (mNotesShown && mNotesRich) {
        mRichRoot->SetVisible(true);
    }
    if (mNotesShown && mNotesSteps >= 0 && steps != mNotesSteps) {
        mGlide = 0.0f;
        mScrollTarget = NebulaSettingsLayout::noticeScroll(
            mScrollTarget + static_cast< f32 >(static_cast< s8 >(steps - mNotesSteps)) * cNotesStep, mNotice.mOver);
    }
    mNotesSteps = notice ? steps : -1;
    mHomeView = view;
    const s32 selected = view & 0xFF;
    mFocusButton = selected < mChoiceCount ? &mChoices[selected] : nullptr;
}

// The benchmark's panes and the ones a question may have changed, back as the other questions want them.
// A piece's box as the page's text writer measures it at `size` (NebulaRichPage::WriterBox).
NebulaRichPage::f32 NebulaSettingsScreen::richBox(void* pUser, const char16_t* pText, NebulaRichPage::u32 length,
                                                  NebulaRichPage::f32 size) {
    NebulaSettingsScreen* const pScreen = static_cast< NebulaSettingsScreen* >(pUser);
    const u32 shown = length < cRichTextRoom ? length : cRichTextRoom;
    char16_t* const pCopy = pScreen->mRichScratch.room(shown + 1);
    memcpy(pCopy, pText, shown * sizeof(char16_t));
    pCopy[shown] = 0;
    setTextSize(pScreen->mRichMeasure, size);
    setText(pScreen->mRichMeasure, pCopy);
    f32 width = 0.0f;
    f32 height = 0.0f;
    measure(pScreen->mRichMeasure, 100000.0f, &width, &height);
    return width;
}

// A piece's advance (NebulaRichPage's measure): its box and the writer's letter gap (setTextSize).
NebulaRichPage::f32 NebulaSettingsScreen::richWidth(void* pUser, const char16_t* pText, NebulaRichPage::u32 length,
                                                    NebulaRichPage::f32 size) {
    const NebulaRichPage::WriterBox writer = {pUser, richBox, cCharSpace};
    return NebulaRichPage::writerAdvance(writer, pText, length, size);
}

// `pPage` laid out `width` wide and in the panes, again only when it changed; false when they cannot hold it.
bool NebulaSettingsScreen::layRichPage(const char16_t* pPage, u32 length, f32 width, bool notes) {
    bool same = mRichPageLength == length && mRichWidth == width && mRichNotes == notes && mRichHighInks == sHighInks &&
                mRichPage.mItems != nullptr;
    for (u32 i = 0; same && i < length; i++) {
        same = mRichPage[i] == pPage[i];
    }
    if (!same) {
        char16_t* const pCopy = mRichPage.room(length + 1);
        memcpy(pCopy, pPage, length * sizeof(char16_t));
        pCopy[length] = 0;
        mRichPageLength = length;
        mRichWidth = width;
        mRichNotes = notes;
        mRichHighInks = sHighInks;
        const NebulaRichPage::Measure measuring = {this, richWidth, notes ? isBreakBetween : nullptr};
        NebulaRichPage::lay(mRichPage.mItems, length, width, notes ? cTextSize : cLicenseTextSize, measuring, mRichLayout);
        mRichDrawn = drawRichPage();
    }
    return mRichDrawn;
}

bool NebulaSettingsScreen::fillNotes(const char16_t* pNotes, u32 length, f32 well, f32 wellMost) {
    if (mRichLayout == nullptr) {
        return false;
    }
    MR::Text16 page;
    char16_t* const pPage = page.room(length * 4 + 8);
    const u32 pageLength = NebulaRichPage::fromNotes(pNotes, length, pPage);
    // The whole well's width, or where they scroll what their scroll bar leaves.
    for (bool scrolls = false;; scrolls = true) {
        if (!layRichPage(pPage, pageLength, NebulaSettingsLayout::noticeTextWidth(well, scrolls), true)) {
            return false;
        }
        if (scrolls || mRichLayout->mHeight + cWellPadY * 2.0f <= wellMost) {
            return true;
        }
    }
}

bool NebulaSettingsScreen::fillRichPage(const char16_t* pPage, u32 length, f32 width) {
    if (mRichLayout == nullptr || !NebulaRichPage::marked(pPage, length) || !layRichPage(pPage, length, width, false)) {
        return false;
    }
    mQuestionText->SetVisible(false);
    mRichRoot->SetVisible(true);
    mRichStyled = true;
    mQuestionInk = mRichLayout->mHeight;
    return true;
}

// The layout into the panes, made as far as it needs; false when it needs more than the pools may hold.
bool NebulaSettingsScreen::drawRichPage() {
    const NebulaRichPage::Layout& rLayout = *mRichLayout;
    if (rLayout.mFull || rLayout.mTexts > cRichTextsMost || rLayout.mBoxes > cRichBoxesMost || rLayout.mOvers > cRichOversMost) {
        return false;
    }
    while (mRichTextsMade < rLayout.mTexts) {
        const MR::FormattedName groupName("NsRichG%d", static_cast< int >(mRichTextsMade));
        Pane* const pGroup = makeGroup(mRichText, groupName.c_str());
        const MR::FormattedName name("NsRichT%d", static_cast< int >(mRichTextsMade));
        TextBox* const pBox = pGroup != nullptr ? makeText(mKits, pGroup, name.c_str(), cRichTextRoom) : nullptr;
        if (pBox == nullptr) {
            return false;
        }
        setInfluencedAlphaRecursive(pGroup, 0);
        mRichTextGroups.room(mRichTextsMade + 1)[mRichTextsMade] = pGroup;
        mRichTexts.room(mRichTextsMade + 1)[mRichTextsMade] = pBox;
        mRichTextsMade++;
    }
    while (mRichBoxesMade < rLayout.mBoxes || mRichOversMade < rLayout.mOvers) {
        const bool over = mRichBoxesMade >= rLayout.mBoxes;
        const u32 i = over ? mRichOversMade : mRichBoxesMade;
        const MR::FormattedName name(over ? "NsRichO%d" : "NsRichB%d", static_cast< int >(i));
        Window* const pBox = makeWindow(mKits, over ? mRichOver : mRichUnder, name.c_str());
        if (pBox == nullptr) {
            return false;
        }
        setInfluencedAlphaRecursive(pBox, 0);
        if (over) {
            mRichOvers.room(i + 1)[i] = pBox;
            mRichOversMade++;
        } else {
            mRichBoxes.room(i + 1)[i] = pBox;
            mRichBoxesMade++;
        }
    }
    u32 texts = 0;
    u32 boxes = 0;
    u32 overs = 0;
    for (u32 i = 0; i < rLayout.mCount; i++) {
        const NebulaRichPage::Item& rItem = rLayout.mItems[i];
        // An update's notes are the menu's own text, in its inks; an ABOUT page has its own colours.
        const u32 color = mRichNotes && (rItem.mColor == NebulaRichPage::cBody || sHighInks) ? ink().mText : rItem.mColor;
        if (rItem.mKind == NebulaRichPage::Item::Box) {
            Window* const pBox = rItem.mOver ? mRichOvers[overs++] : mRichBoxes[boxes++];
            paint(pBox, color, mRichNotes ? color : rItem.mRing);
            shape(pBox, rItem.mX, -rItem.mY, rItem.mW, rItem.mH, rItem.mRadius);
            pBox->SetVisible(true);
            continue;
        }
        u32 length = rItem.mEnd - rItem.mBegin;
        length = length < cRichTextRoom ? length : cRichTextRoom;
        char16_t* const pCopy = mRichScratch.room(length + 1);
        memcpy(pCopy, mRichPage.mItems + rItem.mBegin, length * sizeof(char16_t));
        pCopy[length] = 0;
        // Bold: the same letters again a little to the right. Italic: slanted about the text's left middle by its group
        // (NebulaRichPage::cSlant).
        const bool italic = (rItem.mFlags & NebulaRichPage::FlagItalic) != 0;
        for (s32 pass = 0; pass < (rItem.mBold ? 2 : 1); pass++) {
            Pane* const pGroup = mRichTextGroups[texts];
            TextBox* const pBox = mRichTexts[texts++];
            setTextStyle(pBox, rItem.mSize, color, color, 3);
            setText(pBox, pCopy);
            f32 width = 0.0f;
            f32 height = 0.0f;
            measure(pBox, 100000.0f, &width, &height);
            const f32 y = textCentre(-rItem.mY, rItem.mSize);
            pGroup->mTranslate = Vec3f(rItem.mX + static_cast< f32 >(pass) * rItem.mSize * NebulaRichPage::cBoldShift, y, 0.0f);
            pGroup->mRotate.z = italic ? NebulaRichPage::cSlantOuter : 0.0f;
            pGroup->mScale = italic ? Vec2f(NebulaRichPage::cSlantScaleX, NebulaRichPage::cSlantScaleY) : Vec2f(1.0f, 1.0f);
            pBox->mTranslate = Vec3f(0.0f, 0.0f, 0.0f);
            pBox->mRotate.z = italic ? NebulaRichPage::cSlantInner : 0.0f;
            pGroup->SetVisible(true);
            pBox->SetVisible(true);
        }
    }
    for (u32 i = texts; i < mRichTextsMade; i++) {
        mRichTextGroups[i]->SetVisible(false);
    }
    for (u32 i = boxes; i < mRichBoxesMade; i++) {
        mRichBoxes[i]->SetVisible(false);
    }
    for (u32 i = overs; i < mRichOversMade; i++) {
        mRichOvers[i]->SetVisible(false);
    }
    return true;
}

// The page's text drawn as any page's again.
void NebulaSettingsScreen::hideRichPage() {
    if (mRichRoot != nullptr) {
        mRichRoot->SetVisible(false);
        mRichRoot->mpMove = nullptr;  // an update's notes under a drag
    }
    if (mRichStyled) {
        mRichStyled = false;
        mQuestionText->SetVisible(true);
    }
}

void NebulaSettingsScreen::hideQuestionExtras() {
    mNotesWellLine->SetVisible(false);
    mNotesWell->SetVisible(false);
    mNotes->SetVisible(false);
    mNotesBar.mTrack->SetVisible(false);
    mNotesBar.mThumb->SetVisible(false);
    mNotesShown = false;
    mResultsNumber->SetVisible(false);
    mHdrBlack->SetVisible(false);
    mHdrShade->SetVisible(false);
    mHdrTitle->SetVisible(false);
    mHdrValue->SetVisible(false);
    mHdrKey.mWord->SetVisible(false);
    for (s32 i = 0; i < 2; i++) {
        mHdrKey.mBadges[i]->SetVisible(false);
        mHdrKey.mLabels[i]->SetVisible(false);
    }
    mHdrKnobEdge->SetVisible(false);
    mHdrKnobFace->SetVisible(false);
    mHdrDragging = false;
    mHdrHover = false;
    mQuestion->mTranslate = Vec3f(0.0f, 0.0f, 0.0f);
    mQuestion->mScale = Vec2f(1.0f, 1.0f);
    for (s32 i = 0; i < mCellBoxesMade; i++) {
        mCellBoxes[i]->SetVisible(false);
    }
    hideGraphs();
    if (mModPicture != nullptr) {
        mModPicture->SetVisible(false);
    }
    mQuestionText->mScale = Vec2f(1.0f, 1.0f);
    hideRichPage();
    mAskWidth = 0.0f;
    mAskHeight = 0.0f;
    mAskTextWidth = 0.0f;
    mAskLeft = false;
    mCellCount = 0;
    mTableLines = 0;
    mGraph = false;
    for (s32 i = 0; i < ChoiceNum; i++) {
        setOff(mChoices[i], false);
    }
}

void NebulaSettingsScreen::setOff(Button& rButton, bool off) {
    rButton.mOff = off;
    setTextColor(rButton.mChip.mText, off ? ink().mButtonOffText : ink().mButtonText, off ? ink().mButtonOffText : ink().mButtonText);
    // The word keeps its contrast (NebulaSettingsPalette.hpp), so its plate and its key tell that it does nothing now.
    rButton.mChip.mArt->SetAlpha(off ? cOffPlate : 1.0f);
    dimKeyCap(rButton.mKey, off);
}

// The benchmark's questions and the send's screens, longer than the others: what is asked, then what it means (what the
// run does, and the unsaved progress a file in play loses; what a report holds and never holds), or how the send went
// (why it failed and the error), one under the other, in a window as wide as cLongQuestionWidth and as tall as its text,
// or in the results window's place when asked from it; the text smaller, down to cLeastScale of its size, when the
// screen is too short for it. Each part is a paragraph, a blank line between two. The send's question, its failure and the
// list of changes have their lines aligned left in a block centred on the window; the others are short, each line centred.
void NebulaSettingsScreen::fillLongQuestion(const NebulaSettingsView& rView, const Question& rQuestion) {
    static const char* const cReasons[] = {nullptr, "Diag.NoConnection", "Diag.TooMany", "Diag.ServerBusy", "Diag.Refused",
                                           "Diag.NotMade"};
    const u32 status = rView.status;
    const char* pParts[3] = {nullptr, nullptr, nullptr};
    s32 parts = 0;
    bool left = false;
    const char* pDetail = nullptr;
    if (status == NEBULA_SETTINGS_STATUS_BENCHMARK_ASK) {
        pParts[0] = "SettingsBenchmarkAsk";
        pParts[1] = "SettingsBenchmarkAbout";
        pParts[2] = "UnsavedLost";
        parts = rView.status_number == 1 ? 3 : 2;
    } else if (status == NEBULA_SETTINGS_STATUS_LEAVE) {
        pParts[0] = (rView.status_number & 0xFFFF) == 1 ? rQuestion.mTextOne : rQuestion.mText;
        parts = rView.long_text != nullptr && rView.long_text[0] != 0 ? 2 : 1;
        left = true;
    } else if (status == NEBULA_SETTINGS_STATUS_BENCHMARK_SEND_ASK) {
        pParts[0] = "Diag.Question";
        pParts[1] = "Diag.WhatSent";
        pParts[2] = "Diag.NeverSent";
        parts = 3;
        left = true;
    } else if (status == NEBULA_SETTINGS_STATUS_BENCHMARK_SENDING) {
        pParts[0] = "Diag.Sending";
        parts = 1;
    } else if (status == NEBULA_SETTINGS_STATUS_BENCHMARK_SENT) {
        pParts[0] = "Diag.Sent";
        pParts[1] = "Diag.SentThanks";
        parts = 2;
    } else {
        // Failed: that it failed, why, and the error as the sending reported it.
        const s32 why = rView.status_number & 0xFF;
        pParts[0] = "Diag.Failed";
        parts = 1;
        if (why > 0 && why < static_cast< s32 >(sizeof(cReasons) / sizeof(cReasons[0]))) {
            pParts[parts++] = cReasons[why];
        }
        if (rView.status_text != nullptr && rView.status_text[0] != 0) {
            pDetail = rView.status_text;
        }
        left = true;
    }
    MR::Text16 text;
    text.room(1)[0] = 0;
    u32 used = 0;
    for (s32 i = 0; i < parts + (pDetail != nullptr ? 1 : 0); i++) {
        MR::Text16 part;
        if (status == NEBULA_SETTINGS_STATUS_LEAVE) {
            if (i == 0) {
                getNumbered(part, pParts[0], rView.status_number & 0xFFFF);
            } else {
                fillLeave(rView, part);
            }
        } else if (i < parts) {
            (void)getText(part, pParts[i]);
        } else {
            fromUtf8(part, 0, pDetail);
        }
        const u32 partLength = static_cast< u32 >(MR::textLength(part.c_str()));
        char16_t* const pText = text.grow(used, used + partLength + 3);
        if (i > 0) {
            pText[used++] = u'\n';
            pText[used++] = u'\n';
        }
        for (u32 k = 0; k < partLength; k++) {
            pText[used++] = part.c_str()[k];
        }
        pText[used] = 0;
    }
    mAskLeft = left;
    setAnchor(mQuestionText, left ? 3 : 4);
    const f32 widest = mPanelWidth - cLicenseInset * 2.0f;
    f32 tallest = mPanelHeight - cLicenseInset * 2.0f;
    if (isSendScreen(status) && (rView.status_number & NEBULA_BENCHMARK_FROM_RESULTS) != 0) {
        tallest = resultsHeight(widest, tallest);  // as place has it
    }
    mAskWidth = widest < cLongQuestionWidth ? widest : cLongQuestionWidth;
    const f32 room = mAskWidth - cQuestionMargin * 2.0f;
    // The text, the answers under it and the window's margins above, between and below them.
    const f32 around = cQuestionMargin * 3.0f + cButtonHeight;
    const f32 fullSize = cTextSize + 1.0f;
    const f32 smallest = fullSize * cLeastScale;
    f32 size = fullSize;
    f32 width = 0.0f;
    f32 height = 0.0f;
    for (;;) {
        setTextSize(mQuestionText, size);
        breakLines(mQuestionText, text.c_str(), room, &width, &height);
        if (height + around <= tallest || size <= smallest) {
            break;
        }
        size = size * 0.92f > smallest ? size * 0.92f : smallest;
    }
    mAskTextSize = size;
    mAskTextWidth = width;
    mQuestionInk = height - (cCapTop + 1.0f - cBaseline) * size;
    mAskHeight = height + around < tallest ? height + around : tallest;
    for (s32 i = 0; i < mChoiceCount; i++) {
        fillKeyCap(mChoices[i].mKey, rQuestion.mKeys[i], rView.input);
    }
}

// The leave question's list: each change on its line, its setting with its value before and now, in the played language;
// under it, when it has more pages than this one, which page it is between the keys that turn it.
void NebulaSettingsScreen::fillLeave(const NebulaSettingsView& rView, MR::Text16& rText) {
    rText.room(1)[0] = 0;
    u32 used = 0;
    const auto add = [&](const char16_t* pText) {
        const u32 length = static_cast< u32 >(MR::textLength(pText));
        char16_t* const pTo = rText.grow(used + 1, used + length + 1);
        for (u32 i = 0; i <= length; i++) {
            pTo[used + i] = pText[i];
        }
        used += length;
    };
    for (const char* pLine = rView.long_text; pLine != nullptr && *pLine != 0;) {
        const char* const pEnd = strchr(pLine, '\n');
        const s32 length = pEnd != nullptr ? static_cast< s32 >(pEnd - pLine) : static_cast< s32 >(strlen(pLine));
        const MR::FormattedName line("%.*s", static_cast< int >(length), pLine);
        MR::Text16 cells[3];
        const char* pCell = line.c_str();
        const s32 words = static_cast< s32 >(strtol(pCell, nullptr, 10));
        for (s32 c = 0; c < 3; c++) {
            const char* const pTab = strchr(pCell, '\t');
            if (pTab == nullptr) {
                break;
            }
            pCell = pTab + 1;
            const char* const pNext = strchr(pCell, '\t');
            const MR::FormattedName cell("%.*s", static_cast< int >(pNext != nullptr ? pNext - pCell : static_cast< s32 >(strlen(pCell))), pCell);
            const bool name = (words & (c == 0 ? NEBULA_SETTINGS_LEAVE_LABEL_NAME : NEBULA_SETTINGS_LEAVE_VALUE_NAME)) != 0;
            const char* pWords = cell.c_str();
            while (*pWords == ' ') {
                pWords++;  // a mod's own option's indent
            }
            translateLine(cells[c], pWords, name);
        }
        MR::Text16 change;
        const char16_t* const args[] = {cells[0].c_str(), cells[1].c_str(), cells[2].c_str()};
        getExpanded(change, "SettingsLeaveChange", args, 3);
        if (used > 0) {
            add(u"\n");
        }
        add(change.c_str());
        pLine = pEnd != nullptr ? pEnd + 1 : nullptr;
    }
    if (leavePages(rView) > 1) {
        const MR::FormattedName page("%d / %d", static_cast< int >((rView.status_number >> 16 & 0xFF) + 1), static_cast< int >(leavePages(rView)));
        MR::Text16 number;
        fromUtf8(number, 0, page.c_str());
        add(u"\n\n\u2190   ");
        add(number.c_str());
        add(u"   \u2192");
    }
}

// The HDR calibration's step from the host's view (NEBULA_HDR_*): its title and number, what to do, the level and the
// keys that move it; the window's size and place for the room under the test box, its text as large as fits there.
void NebulaSettingsScreen::fillHdr(const NebulaSettingsView& rView, const Question& rQuestion) {
    static const char* const cHow[cHdrSteps] = {"SettingsHdrPeakHow", "SettingsHdrBlackHow", "SettingsHdrPaperHow"};
    const s32 step = rView.status_number & NEBULA_HDR_STEP_MASK;
    const s32 shown = step >= 1 && step <= cHdrSteps ? step : 1;
    MR::Text16 text;
    f32 width = 0.0f;
    f32 height = 0.0f;
    getText(text, rQuestion.mText);
    setText(mHdrTitle, text.c_str());
    measure(mHdrTitle, 4000.0f, &mHdrTitleWidth, &height);
    mHdrTitle->SetVisible(true);
    const MR::FormattedName number("%d / %d", static_cast< int >(shown), static_cast< int >(cHdrSteps));
    fromUtf8(text, 0, number.c_str());
    setText(mResultsNumber, text.c_str());
    measure(mResultsNumber, 4000.0f, &mResultsNumberWidth, &height);
    mResultsNumber->SetVisible(true);
    translateLine(text, rView.status_text, false);
    setText(mHdrValue, text.c_str());
    measure(mHdrValue, 4000.0f, &mHdrValueWidth, &height);
    mHdrValue->SetVisible(true);
    fillKeyCap(mHdrKey, KeyChange, rView.input);

    // The window: in the room between the test box's foot and the screen's (y up from the middle), at its foot and the same
    // at every step, so it stays put and the paper white's scene (Mario at the picture's middle) shows above it.
    const f32 shorter = mWidth < mHeight ? mWidth : mHeight;
    const f32 boxFoot = mHeight * (0.5f - NEBULA_HDR_BOX_CENTRE_Y) - shorter * NEBULA_HDR_BOX_SIDE * 0.5f;
    const f32 roomTop = boxFoot - cMargin;
    const f32 roomFoot = -mHeight * 0.5f + cMargin;
    const f32 roomWidth = mWidth - cMargin * 2.0f;
    const f32 tallest = roomTop - roomFoot;
    mHdrWidth = roomWidth < cHdrWidth ? roomWidth : cHdrWidth;
    mHdrX = 0.0f;
    // Everything but what to do: the margins, the title, the level, the slider, the answers and the gaps between.
    const f32 around = cQuestionMargin * 2.0f + cResultsTitleSize * cCapHeight + cHdrValueSize + cKnobSize + cButtonHeight +
                       cHdrGap * 3.0f;
    getText(text, cHow[shown - 1]);
    setAnchor(mQuestionText, 4);
    const f32 room = mHdrWidth - cQuestionMargin * 2.0f;
    const f32 fullSize = cTextSize + 1.0f;
    const f32 smallest = fullSize * cLeastScale;
    f32 size = fullSize;
    for (;;) {
        setTextSize(mQuestionText, size);
        breakLines(mQuestionText, text.c_str(), room, &width, &height);
        mQuestionInk = height - (cCapTop + 1.0f - cBaseline) * size;
        if (mQuestionInk + around <= tallest || size <= smallest) {
            break;
        }
        size = size * 0.92f > smallest ? size * 0.92f : smallest;
    }
    mHdrTextSize = size;
    mHdrHeight = mQuestionInk + around;
    mHdrScale = mHdrHeight > tallest && mHdrHeight > 0.0f ? tallest / mHdrHeight : 1.0f;
    mHdrY = roomFoot + mHdrHeight * mHdrScale * 0.5f;
    for (s32 i = 0; i < mChoiceCount; i++) {
        fillKeyCap(mChoices[i].mKey, rQuestion.mKeys[i], rView.input);
    }
}

// The HDR calibration's window `panelWidth` x `height` laid out from its top: the title with the step's number at its
// right, what to do, the level after its keys, the slider (the answers along the foot are place's); the black over the
// rest of the screen at the test box's steps, the game as it is at the paper white's. Where the window and the slider
// are, for the pointer.
void NebulaSettingsScreen::placeHdr(const NebulaSettingsView& rView, f32 panelWidth, f32 height) {
    const s32 step = rView.status_number & NEBULA_HDR_STEP_MASK;
    const s32 place = rView.status_number >> NEBULA_HDR_PLACE_SHIFT & NEBULA_HDR_FIELD_MASK;
    const s32 last = rView.status_number >> NEBULA_HDR_LAST_SHIFT & NEBULA_HDR_FIELD_MASK;
    mQuestion->mTranslate = Vec3f(mHdrX, mHdrY, 0.0f);
    mQuestion->mScale = Vec2f(mHdrScale, mHdrScale);
    // Black at the test box's steps; at the paper white's, the game held still under it (or the last write's still).
    const bool black = step == NEBULA_HDR_STEP_PEAK || step == NEBULA_HDR_STEP_BLACK;
    mHdrBlack->SetVisible(black);
    if (black) {
        // As large as the screen three times over wherever the window is: its corners never show.
        mHdrBlack->mSize = Ui::Size(mWidth * 3.0f / mHdrScale, mHeight * 3.0f / mHdrScale);
        mHdrBlack->mTranslate = Vec3f(-mHdrX / mHdrScale, -mHdrY / mHdrScale, 0.0f);
    } else {
        mDim->SetAlphaByte(0);
    }
    // The shade covers the screen as the black does (only black is around the window then); the test box is drawn
    // after the menu, by the last write, so it is never shaded.
    const bool shade = step == NEBULA_HDR_STEP_BLACK;
    mHdrShade->SetVisible(shade);
    if (shade) {
        mHdrShade->mSize = mHdrBlack->mSize;
        mHdrShade->mTranslate = mHdrBlack->mTranslate;
        mHdrShade->SetAlpha(1.0f - cHdrBlackShade);
    }

    const f32 top = height * 0.5f - cQuestionMargin;
    const f32 titleY = top - cResultsTitleSize * cCapHeight * 0.5f;
    const f32 numberRoom = mResultsNumberWidth + cResultsGap;
    const f32 titleRoom = panelWidth - cQuestionMargin * 2.0f - numberRoom;
    const f32 squeeze = scaleOf(mHdrTitleWidth, titleRoom);
    mHdrTitle->mScale = uniform(squeeze);
    mHdrTitle->mTranslate = Vec3f(-panelWidth * 0.5f + cQuestionMargin, textCentre(titleY, cResultsTitleSize), 0.0f);
    mResultsNumber->mTranslate = Vec3f(panelWidth * 0.5f - cQuestionMargin, textCentre(titleY, cResultsNumberSize), 0.0f);
    const f32 textTop = top - cResultsTitleSize * cCapHeight - cHdrGap;
    mQuestionText->mTranslate = Vec3f(0.0f, textCentre(textTop - mQuestionInk * 0.5f, mHdrTextSize), 0.0f);

    // The level after the keys that move it, centred together.
    const f32 valueY = textTop - mQuestionInk - cHdrGap - cHdrValueSize * 0.5f;
    const f32 key = mHdrKey.mWidth;
    const f32 gap = key > 0.0f ? cKeyGap * 1.5f : 0.0f;
    const f32 valueRoom = panelWidth - cQuestionMargin * 2.0f - key - gap;
    const f32 valueSqueeze = scaleOf(mHdrValueWidth, valueRoom);
    const f32 line = key + gap + mHdrValueWidth * valueSqueeze;
    placeKeyCap(mHdrKey, -line * 0.5f, valueY);
    mHdrValue->mScale = uniform(valueSqueeze);
    mHdrValue->mTranslate = Vec3f(-line * 0.5f + key + gap, textCentre(valueY, cHdrValueSize), 0.0f);

    // The slider: a row's, across the window.
    const f32 sliderY = valueY - cHdrValueSize * 0.5f - cHdrGap * 0.5f - cKnobSize * 0.5f;
    const f32 left = -panelWidth * 0.5f + cQuestionMargin + cKnobSize * 0.5f;
    const f32 right = panelWidth * 0.5f - cQuestionMargin - cKnobSize * 0.5f;
    const f32 at = last > 0 ? clamp(static_cast< f32 >(place) / static_cast< f32 >(last), 0.0f, 1.0f) : 0.0f;
    const f32 knob = left + (right - left) * at;
    const f32 trackLeft = left - cSliderHeight * 0.5f;
    mProgressTrack->SetVisible(true);
    mProgressFill->SetVisible(true);
    shape(mProgressTrack, (trackLeft + right + cSliderHeight * 0.5f) * 0.5f, sliderY, right - left + cSliderHeight, cSliderHeight,
          cSliderHeight * 0.5f);
    shape(mProgressFill, (trackLeft + knob) * 0.5f, sliderY, knob - trackLeft, cSliderHeight, cSliderHeight * 0.5f);
    mHdrKnobFocus += ((mHdrDragging || mHdrHover ? 1.0f : 0.0f) - mHdrKnobFocus) * 0.35f;
    mHdrKnobEdge->SetVisible(true);
    mHdrKnobFace->SetVisible(true);
    shape(mHdrKnobEdge, knob, sliderY - cEdgeDrop * 0.5f, cKnobSize, cKnobSize, cKnobSize * 0.5f);
    shape(mHdrKnobFace, knob, sliderY + cEdgeDrop * 0.5f, cKnobSize, cKnobSize, cKnobSize * 0.5f);
    paint(mHdrKnobFace, mix(cRowButtonFill, cRowButtonLit, mHdrKnobFocus), mix(cRowButtonRing, ink().mHighlightRing, mHdrKnobFocus));
    mHdrSliderLeft = mHdrX + left * mHdrScale;
    mHdrSliderRight = mHdrX + right * mHdrScale;
    mHdrSliderY = mHdrY + sliderY * mHdrScale;
    // The knob being dragged follows the pointer or the finger at the picture's moment (P-163), on its track.
    mHdrKnobEdge->mpMove = nullptr;
    mHdrKnobFace->mpMove = nullptr;
    if (mHdrDragging && mHeld &&
        dragMove(&mHdrMove, NEBULA_MOVE_ACROSS, mHdrX + knob * mHdrScale, mHdrSliderLeft, mHdrSliderRight)) {
        mHdrKnobEdge->mpMove = &mHdrMove;
        mHdrKnobFace->mpMove = &mHdrMove;
    }
}

// The HDR calibration's slider held by the pointer set to the place under it.
void NebulaSettingsScreen::dragHdr(const NebulaSettingsView& rView, f32 x) {
    const s32 place = rView.status_number >> NEBULA_HDR_PLACE_SHIFT & NEBULA_HDR_FIELD_MASK;
    const s32 last = rView.status_number >> NEBULA_HDR_LAST_SHIFT & NEBULA_HDR_FIELD_MASK;
    const f32 length = mHdrSliderRight - mHdrSliderLeft;
    if (rView.status != NEBULA_SETTINGS_STATUS_HDR_CALIBRATION || length <= 0.0f || last <= 0) {
        mHdrDragging = false;
        return;
    }
    const s32 to = static_cast< s32 >(clamp((x - mHdrSliderLeft) / length, 0.0f, 1.0f) * static_cast< f32 >(last) + 0.5f);
    if (to != place) {
        NebulaHost::settingsInput(NEBULA_SETTINGS_SET_VALUE, to);
    }
}

// The results window's page from the host's view: its title and number, its table (readTable) and on the summary its
// graphs (readGraph); placeResults lays them out for the window.
void NebulaSettingsScreen::fillResults(const NebulaSettingsView& rView) {
    MR::Text16 text;
    f32 height = 0.0f;
    setAnchor(mQuestionText, 4);
    setTextSize(mQuestionText, cResultsTitleSize);
    translateLine(text, rView.status_text, false);
    setText(mQuestionText, text.c_str());
    measure(mQuestionText, 4000.0f, &mResultsTitleWidth, &height);
    const s32 page = rView.status_number >> 8 & 0xFF;
    const s32 pages = rView.status_number & 0xFF;
    const MR::FormattedName number("%d / %d", static_cast< int >(page + 1), static_cast< int >(pages));
    fromUtf8(text, 0, number.c_str());
    setText(mResultsNumber, text.c_str());
    measure(mResultsNumber, 4000.0f, &mResultsNumberWidth, &height);
    mResultsNumber->SetVisible(pages > 1);
    // Previous on the first page and Next on the last have no page to turn to; Send to developer, once sent, nothing
    // to send.
    setOff(mChoices[0], page <= 0);
    setOff(mChoices[1], page + 1 >= pages);
    if (mChoiceCount == 4) {
        setOff(mChoices[2], (rView.status_number & (NEBULA_BENCHMARK_RESULTS_SENT | NEBULA_BENCHMARK_RESULTS_EXPORTED)) != 0);
    }
    readTable(rView.long_text);
    readGraph(rView);
}

// The page's table (settings_benchmark_page.h): its cells, each in the played language in a box of its own and measured
// at cTableSize; the lines' kinds; two groups or one.
void NebulaSettingsScreen::readTable(const char* pTable) {
    // Another table (another page of the results): its cells are new things, never drawn moving from the last one's.
    u32 hash = 2166136261u;
    for (const char* p = pTable != nullptr ? pTable : ""; *p != 0; p++) {
        hash = (hash ^ static_cast< u8 >(*p)) * 16777619u;
    }
    const bool another = hash != mTableHash;
    mTableHash = hash;
    for (s32 i = 0; i < mCellBoxesMade; i++) {
        mCellBoxes[i]->SetVisible(false);
        if (another) {
            mCellBoxes[i]->RenewDrawIdentity();
        }
    }
    mCellCount = 0;
    mTableLines = 0;
    mTableColumns = 0;
    mTableSplit = 0;
    mTableScale = 1.0f;
    const char* p = pTable != nullptr ? pTable : "";
    while (mTableLines < cTableLinesMax) {
        const char* pLineEnd = p;
        while (*pLineEnd != 0 && *pLineEnd != '\n') {
            pLineEnd++;
        }
        mLineKinds.room(static_cast< u32 >(mTableLines) + 1)[mTableLines] = 0;
        s32 column = 0;
        const char* pCell = p;
        while (column < cTableColumnsMax) {
            const char* pCellEnd = pCell;
            while (pCellEnd < pLineEnd && *pCellEnd != '\t') {
                pCellEnd++;
            }
            if (pCellEnd > pCell && !addCell(mTableLines, column, pCell, pCellEnd)) {
                break;
            }
            column++;
            if (pCellEnd >= pLineEnd) {
                break;
            }
            pCell = pCellEnd + 1;
        }
        mTableColumns = column > mTableColumns ? column : mTableColumns;
        mTableLines++;
        if (*pLineEnd == 0) {
            break;
        }
        p = pLineEnd + 1;
    }
    // What each cell covers: on to the column before the next cell of its line, else to its group's last; a cell that
    // spans is read from its first column.
    for (s32 i = 0; i < mCellCount; i++) {
        TableCell& rCell = mCells[i];
        const bool second = mTableSplit > 0 && rCell.mColumn >= mTableSplit;
        const s32 groupLast = mTableSplit > 0 && !second ? mTableSplit - 1 : mTableColumns - 1;
        const bool nextOnLine = i + 1 < mCellCount && mCells[i + 1].mLine == rCell.mLine;
        s32 last = nextOnLine ? mCells[i + 1].mColumn - 1 : groupLast;
        last = last > groupLast ? groupLast : last;
        rCell.mLast = last > rCell.mColumn ? last : rCell.mColumn;
        rCell.mLeft = rCell.mLeft || rCell.mColumn == 0 || rCell.mLast > rCell.mColumn || (second && rCell.mColumn == mTableSplit);
        setAnchor(mCellBoxes[i], rCell.mLeft ? 3 : 5);
        u8& rKind = mLineKinds[rCell.mLine];
        rKind |= second ? LineSecond : LineFirst;
        if (rCell.mHeading) {
            rKind |= second ? LineSecondHeading : LineFirstHeading;
        }
    }
}

// A cell from `pBegin` to `pEnd`: its marks ('|' the second group's first column, '*' the shown run, '#' a heading, '<'
// left aligned), then a stage's id
// ('@'), a name as it is ('"') or the host's capitals, translated as the rows are. False when no box is left for it.
bool NebulaSettingsScreen::addCell(s32 line, s32 column, const char* pBegin, const char* pEnd) {
    if (mCellCount >= cTableCellsMax || (mCellCount >= mCellBoxesMade && !addCellBox())) {
        return false;
    }
    TableCell& rCell = mCells.room(static_cast< u32 >(mCellCount) + 1)[mCellCount];
    rCell.mLine = line;
    rCell.mColumn = column;
    rCell.mLast = column;
    if (pBegin < pEnd && *pBegin == '|') {
        mTableSplit = column;
        pBegin++;
    }
    rCell.mShown = pBegin < pEnd && *pBegin == '*';
    pBegin += rCell.mShown ? 1 : 0;
    rCell.mHeading = pBegin < pEnd && *pBegin == '#';
    pBegin += rCell.mHeading ? 1 : 0;
    rCell.mLeft = pBegin < pEnd && *pBegin == '<';
    pBegin += rCell.mLeft ? 1 : 0;
    const char kind = pBegin < pEnd ? *pBegin : 0;
    pBegin += kind == '@' || kind == '"' ? 1 : 0;
    const MR::FormattedName cellText("%.*s", static_cast< int >(pEnd - pBegin), pBegin);
    MR::Text16 text;
    if (kind == '@') {
        getStageName(text, cellText.c_str());
    } else if (kind == '"') {
        fromUtf8(text, 0, cellText.c_str());
    } else {
        translateLine(text, cellText.c_str(), false);
    }
    TextBox* const pBox = mCellBoxes[mCellCount];
    const u32 cellInk = rCell.mShown ? ink().mAccent : rCell.mHeading ? ink().mSubText : ink().mText;
    setTextSize(pBox, cTableSize);
    setTextColor(pBox, cellInk, cellInk);
    setText(pBox, text.c_str());
    f32 height = 0.0f;
    measure(pBox, 4000.0f, &rCell.mWidth, &height);
    mCellCount++;
    return true;
}

// The summary's graphs from the host's view: the run's moments, each graph's scale, and the words round them in the
// played language.
void NebulaSettingsScreen::readGraph(const NebulaSettingsView& rView) {
    hideGraphs();
    mGraphStageCount = 0;
    mGraphSide = 0.0f;
    mGraph = rView.graph_columns > 1 && rView.graph_mean_ms != nullptr && rView.graph_longest_ms != nullptr &&
             rView.graph_stage_starts != nullptr && rView.graph_stage_count > 0;
    if (!mGraph) {
        return;
    }
    using namespace NebulaBenchmarkSummary;
    mGraphColumns = rView.graph_columns < cColumnsMost ? rView.graph_columns : cColumnsMost;
    memcpy(mGraphMean, rView.graph_mean_ms, mGraphColumns * sizeof(f32));
    memcpy(mGraphLongest, rView.graph_longest_ms, mGraphColumns * sizeof(f32));
    mGraphStageCount = static_cast< s32 >(rView.graph_stage_count < cStagesMost ? rView.graph_stage_count : cStagesMost);
    memcpy(mGraphStageStarts, rView.graph_stage_starts, static_cast< u32 >(mGraphStageCount) * sizeof(u32));
    mGraphAxes[0] = fpsAxis(mGraphMean, mGraphColumns);
    mGraphAxes[1] = msAxis(mGraphLongest, mGraphColumns);

    MR::Text16 text;
    f32 high = 0.0f;
    const auto show = [&](TextBox* pBox) {
        f32 width = 0.0f;
        setText(pBox, text.c_str());
        measure(pBox, 4000.0f, &width, &high);
        return width;
    };
    const auto say = [&](TextBox* pBox, const char* pHostText) {
        translateLine(text, pHostText, false);
        return show(pBox);
    };
    const auto figure = [&](TextBox* pBox, const char* pDigits) {
        fromUtf8(text, 0, pDigits);
        return show(pBox);
    };
    const auto widen = [&](f32 width) { mGraphSide = width > mGraphSide ? width : mGraphSide; };
    static const char* const cNames[2] = {"FRAME RATE (FPS)", "FRAME TIME (MS)"};
    static const char* const cHints[2] = {"HIGHER IS BETTER", "LOWER IS BETTER"};
    static const char* const cLines[2][cReferences] = {{"60", "30"}, {"16.7", "33.3"}};
    for (s32 g = 0; g < 2; g++) {
        GraphWords& rWords = mGraphWords[g];
        rWords.mNameWidth = say(rWords.mName, cNames[g]);
        rWords.mHintWidth = say(rWords.mHint, cHints[g]);
        for (u32 i = 0; i < cReferences; i++) {
            rWords.mReferenceWidths[i] = figure(rWords.mReferences[i], cLines[g][i]);
        }
        for (u32 i = 0; i < mGraphAxes[g].ticks() && i < cTicksMost; i++) {
            const MR::FormattedName value("%d", static_cast< int >(mGraphAxes[g].mStep * static_cast< f32 >(i) + 0.5f));
            widen(figure(rWords.mTicks[i], value.c_str()));
        }
        widen(say(rWords.mStageWord, "STAGE"));
        for (s32 i = 0; i < mGraphStageCount; i++) {
            const MR::FormattedName number("%d", static_cast< int >(i + 1));
            rWords.mStageWidths[i] = figure(rWords.mStages[i], number.c_str());
        }
    }
}

// The table in `shape` (0 one list; two groups: 1 side by side, 2 the second under the first) at cTableSize: each
// column's place and width (mColumnX, mColumnWidth: side by side the second group's columns follow the first's, else they
// stand under them), each line's top in its list (mLineTops), its size, and where the second list starts under the first.
f32 NebulaSettingsScreen::measureTable(s32 shape, f32* pWidth, f32* pHeight, f32* pSecondTop) {
    const s32 split = mTableSplit;
    const s32 all = mTableColumns < cTableColumnsMax ? mTableColumns : cTableColumnsMax;
    const s32 columns = shape != 2 ? all : all - split > split ? all - split : split;
    for (s32 c = 0; c < cTableColumnsMax; c++) {
        mColumnWidth[c] = 0.0f;
    }
    const auto shiftOf = [&](const TableCell& rCell) { return shape == 2 && rCell.mColumn >= split ? split : 0; };
    // A column is as wide as its widest cell that does not span.
    for (s32 i = 0; i < mCellCount; i++) {
        const TableCell& rCell = mCells[i];
        const s32 column = rCell.mColumn - shiftOf(rCell);
        if (rCell.mLast == rCell.mColumn && column < cTableColumnsMax && rCell.mWidth > mColumnWidth[column]) {
            mColumnWidth[column] = rCell.mWidth;
        }
    }
    // The columns' places: the second group's after the first's when side by side; then a cell that spans wider than
    // its columns widens its last.
    const auto placeColumns = [&]() {
        f32 x = 0.0f;
        for (s32 c = 0; c < columns; c++) {
            // The groups' gap only between two: a first group with no cells takes no room.
            if (shape == 1 && c == split && x > 0.0f) {
                x += cTableGroupGap - cTableGap;
            }
            mColumnX[c] = x;
            x += mColumnWidth[c] + (mColumnWidth[c] > 0.0f ? cTableGap : 0.0f);
        }
    };
    placeColumns();
    for (s32 i = 0; i < mCellCount; i++) {
        const TableCell& rCell = mCells[i];
        if (rCell.mLast == rCell.mColumn) {
            continue;
        }
        const s32 first = rCell.mColumn - shiftOf(rCell);
        const s32 last = rCell.mLast - shiftOf(rCell);
        if (last >= columns) {
            continue;
        }
        const f32 covered = mColumnX[last] + mColumnWidth[last] - mColumnX[first];
        if (rCell.mWidth > covered) {
            mColumnWidth[last] += rCell.mWidth - covered;
            placeColumns();
        }
    }
    f32 width = 0.0f;
    for (s32 c = 0; c < columns; c++) {
        const f32 right = mColumnX[c] + mColumnWidth[c];
        width = right > width ? right : width;
    }
    // The lists, line by line: a heading that is not its list's first line has a little room over it.
    f32 tops[2] = {0.0f, 0.0f};
    bool started[2] = {false, false};
    f32* const pTops = mLineTops.room(static_cast< u32 >(mTableLines) * 2 + 2);
    for (s32 line = 0; line < mTableLines; line++) {
        const u8 kind = mLineKinds[line];
        for (s32 list = 0; list < 2; list++) {
            const bool has = (kind & (list == 0 ? LineFirst : LineSecond)) != 0;
            const bool heading = (kind & (list == 0 ? LineFirstHeading : LineSecondHeading)) != 0;
            if (!has) {
                continue;
            }
            if (started[list] && heading) {
                tops[list] += cTableHeadingGap;
            }
            pTops[line * 2 + list] = tops[list];
            tops[list] += cTableLine;
            started[list] = true;
        }
    }
    *pWidth = width;
    *pSecondTop = shape == 2 && started[0] ? tops[0] + cTableGroupGap * 0.5f : 0.0f;
    *pHeight = shape == 0 ? tops[0] : shape == 1 ? (tops[0] > tops[1] ? tops[0] : tops[1]) : *pSecondTop + tops[1];
    return width;
}

// The results window laid out for a window `panelWidth` x `height`, its answers' middle at `answersY`: the title
// centred over the page with the page's number at the window's right; under it, between the title and the answers, the
// page: the summary's graphs and figures (placeSummary), else the table on the room's middle. The table takes the
// arrangement whose text can be largest and is made smaller when the window is. Two groups side by side have a half of
// the room each, or, when one needs more, what it needs; a thin line divides each two rows.
void NebulaSettingsScreen::placeResults(f32 panelWidth, f32 height, f32 answersY) {
    const f32 top = height * 0.5f - cQuestionMargin;
    const f32 titleY = top - cResultsTitleSize * cCapHeight * 0.5f;
    const f32 numberRoom = mResultsNumber->IsVisible() ? mResultsNumberWidth + cResultsGap : 0.0f;
    const f32 titleRoom = panelWidth - cQuestionMargin * 2.0f - numberRoom * 2.0f;
    const f32 squeeze = scaleOf(mResultsTitleWidth, titleRoom);
    mQuestionText->mScale = uniform(squeeze);
    mQuestionText->mTranslate = Vec3f(0.0f, textCentre(titleY, cResultsTitleSize), 0.0f);
    mResultsNumber->mTranslate = Vec3f(panelWidth * 0.5f - cQuestionMargin, textCentre(titleY, cResultsNumberSize), 0.0f);

    const f32 roomTop = top - cResultsTitleSize * cCapHeight - cResultsGap;
    const f32 roomBottom = answersY + cButtonHeight * 0.5f + cResultsGap;
    const f32 roomWidth = panelWidth - cQuestionMargin * 2.0f;
    const f32 roomHeight = roomTop - roomBottom;
    const f32 middle = (roomTop + roomBottom) * 0.5f;
    const u32 lines = NebulaHost::layer2DLines();
    const f32 unit = mHeight / (lines != 0u ? static_cast< f32 >(lines) : 1368.0f);  // one of the screen's lines
    mSummaryPane->mQuads.clear();
    mSummaryPane->SetVisible(true);
    if (mGraph) {
        placeSummary(middle, roomWidth, roomHeight, unit);
        return;
    }

    // The arrangement: one list, or two groups side by side or one under the other.
    f32 tableWidth = 0.0f;
    f32 tableHeight = 0.0f;
    f32 secondTop = 0.0f;
    s32 shape = 0;
    f32 scale = 1.0f;
    const s32 firstTried = mTableSplit > 0 ? 1 : 0;
    for (s32 tried = firstTried; tried <= firstTried * 2; tried++) {
        f32 w = 0.0f;
        f32 h = 0.0f;
        f32 second = 0.0f;
        measureTable(tried, &w, &h, &second);
        f32 s = 1.0f;
        s = w > 0.0f && roomWidth / w < s ? roomWidth / w : s;
        s = h > 0.0f && roomHeight / h < s ? roomHeight / h : s;
        s = s > 0.05f ? s : 0.05f;
        if (tried == firstTried || s > scale + 0.001f) {
            shape = tried;
            scale = s;
        }
    }
    measureTable(shape, &tableWidth, &tableHeight, &secondTop);
    if (__builtin_fabsf(scale - mTableScale) > 0.001f) {
        mTableScale = scale;
        for (s32 i = 0; i < mCellCount; i++) {
            setTextSize(mCellBoxes[i], cTableSize * scale);
        }
    }

    // Each group's left, and how much wider than its columns it is: its first column at its left, the others at its right.
    f32 lefts[2] = {-tableWidth * scale * 0.5f, -tableWidth * scale * 0.5f};
    f32 widths[2] = {tableWidth * scale, tableWidth * scale};
    f32 naturals[2] = {widths[0], widths[1]};
    const f32 secondX = shape == 1 ? mColumnX[mTableSplit] : 0.0f;
    if (shape == 1 && secondX > 0.0f) {
        const f32 gap = cTableGroupGap * scale;
        naturals[0] = secondX * scale - gap;
        naturals[1] = (tableWidth - secondX) * scale;
        const f32 half = (roomWidth - gap) * 0.5f;
        widths[0] = naturals[1] > half ? roomWidth - gap - naturals[1] : naturals[0] > half ? naturals[0] : half;
        widths[1] = roomWidth - gap - widths[0];
        lefts[0] = -roomWidth * 0.5f;
        lefts[1] = lefts[0] + widths[0] + gap;
    }

    // The cells: each at its column's left (left aligned) or its last column's right, on its line's middle; between each
    // two lines a thin one.
    const f32 tableTop = middle + tableHeight * scale * 0.5f;
    const f32 size = cTableSize * scale;
    const auto lineTopOf = [&](s32 line, s32 group) {
        return tableTop - (mLineTops[line * 2 + group] + (shape == 2 && group == 1 ? secondTop : 0.0f)) * scale;
    };
    for (s32 i = 0; i < mCellCount; i++) {
        const TableCell& rCell = mCells[i];
        const s32 group = mTableSplit > 0 && rCell.mColumn >= mTableSplit ? 1 : 0;
        const s32 shift = shape == 2 && group == 1 ? mTableSplit : 0;
        const s32 first = rCell.mColumn - shift;
        const s32 last = rCell.mLast - shift;
        TextBox* const pBox = mCellBoxes[i];
        if (first < 0 || last >= cTableColumnsMax) {
            pBox->SetVisible(false);
            continue;
        }
        const f32 start = shape == 1 && group == 1 ? secondX : 0.0f;
        const f32 x = (rCell.mLeft ? mColumnX[first] : mColumnX[last] + mColumnWidth[last]) - start;
        const bool lead = rCell.mLeft && rCell.mColumn == (group == 1 ? mTableSplit : 0);
        const f32 y = lineTopOf(rCell.mLine, group) - cTableLine * scale * 0.5f;
        pBox->mTranslate = Vec3f(lefts[group] + x * scale + (lead ? 0.0f : widths[group] - naturals[group]), textCentre(y, size), 0.0f);
        pBox->SetVisible(true);
    }
    for (s32 group = 0; group < (mTableSplit > 0 ? 2 : 1); group++) {
        bool before = false;
        for (s32 line = 0; line < mTableLines; line++) {
            if ((mLineKinds[line] & (group == 0 ? LineFirst : LineSecond)) == 0) {
                continue;
            }
            if (before && (mLineKinds[line] & (group == 0 ? LineFirstHeading : LineSecondHeading)) == 0) {
                NebulaBenchmarkSummary::levelLine(mSummaryPane->mQuads, lefts[group], lefts[group] + widths[group],
                                                  lineTopOf(line, group), unit, NebulaBenchmarkSummary::cRule);
            }
            before = true;
        }
    }
}

// The summary in a room `width` x `height` round `middle`: the graphs and the figures where NebulaBenchmarkSummary puts
// them for the room's shape, the figures' names at their column's left, their values at its right.
void NebulaSettingsScreen::placeSummary(f32 middle, f32 width, f32 height, f32 unit) {
    using namespace NebulaBenchmarkSummary;
    Room room = {width, height, mGraphSide, 0, 0.0f};
    for (s32 line = 0; line < mTableLines; line++) {
        f32 wide = 0.0f;
        for (s32 i = 0; i < mCellCount; i++) {
            wide += mCells[i].mLine == line ? mCells[i].mWidth + (wide > 0.0f ? cTableGap : 0.0f) : 0.0f;
        }
        room.mRowWidth = wide > room.mRowWidth ? wide : room.mRowWidth;
    }
    room.mRows = static_cast< u32 >(mTableLines);
    const Places places = NebulaBenchmarkSummary::arrange(room, true);
    if (__builtin_fabsf(places.mScale - mTableScale) > 0.001f) {
        mTableScale = places.mScale;
        for (s32 i = 0; i < mCellCount; i++) {
            setTextSize(mCellBoxes[i], cTableSize * places.mScale);
        }
    }
    const f32 size = cTableSize * places.mScale;
    for (s32 i = 0; i < mCellCount; i++) {
        const f32 y = middle + places.mFirst - places.mPitch * static_cast< f32 >(mCells[i].mLine);
        const bool name = mCells[i].mColumn == 0;
        setAnchor(mCellBoxes[i], name ? 3 : 5);
        mCellBoxes[i]->mTranslate = Vec3f(name ? places.mTable.mLeft : places.mTable.right(), textCentre(y, size), 0.0f);
        mCellBoxes[i]->SetVisible(true);
    }
    for (u32 row = 1; row < room.mRows; row++) {
        levelLine(mSummaryPane->mQuads, places.mTable.mLeft, places.mTable.right(),
                  middle + places.mFirst - places.mPitch * (static_cast< f32 >(row) - 0.5f), unit, NebulaBenchmarkSummary::cRule);
    }
    if (places.mShape == ShapeTable) {
        eachGraphWord([](TextBox* pBox, bool) { pBox->SetVisible(false); });
        return;
    }
    for (s32 g = 0; g < 2; g++) {
        placeGraph(g, places, middle, unit);
    }
}

// One of the summary's graphs (0 the frame rate, 1 the frame time) and its words: the name at its left, what its broken
// lines stand for at its right, which way is better between them where there is room; each value by its line, the stages'
// numbers under their parts (one too narrow for its number has none).
void NebulaSettingsScreen::placeGraph(s32 which, const NebulaBenchmarkSummary::Places& rPlaces, f32 middle, f32 unit) {
    using namespace NebulaBenchmarkSummary;
    GraphWords& rWords = mGraphWords[which];
    const Axis& rAxis = mGraphAxes[which];
    Box panel = rPlaces.mPanels[which];
    Box room = rPlaces.mPlots[which];
    panel.mTop += middle;
    room.mTop += middle;
    // On the screen's lines, so that the plot's edges are as sharp as its values' lines.
    const f32 foot = snap(room.bottom(), unit);
    room.mTop = snap(room.mTop, unit);
    room.mHeight = room.mTop - foot;
    plot(mSummaryPane->mQuads, room, rAxis, which == 0, mGraphMean, mGraphLongest, mGraphColumns, mGraphStageStarts,
         static_cast< u32 >(mGraphStageCount), unit);

    const auto put = [&](TextBox* pBox, f32 x, f32 y, f32 size, f32 scale, bool shown) {
        pBox->mScale = uniform(scale);
        pBox->mTranslate = Vec3f(x, textCentre(y, size), 0.0f);
        pBox->SetVisible(shown);
    };
    const f32 headY = panel.mTop - cHeadRow * 0.5f;
    // From the right: the second line's value and sample, then the first's.
    f32 right = room.right();
    for (s32 i = static_cast< s32 >(cReferences) - 1; i >= 0; i--) {
        put(rWords.mReferences[i], right, headY, cGraphLabelSize, 1.0f, true);
        right -= rWords.mReferenceWidths[i] + cGraphSwatchGap;
        dashes(mSummaryPane->mQuads, static_cast< u32 >(i), right - cGraphSwatch, right, headY, unit);
        right -= cGraphSwatch + cGraphSwatchGap * 2.5f;
    }
    const f32 nameScale = scaleOf(rWords.mNameWidth, right - panel.mLeft);
    put(rWords.mName, panel.mLeft, headY, cGraphNameSize, nameScale, true);
    const f32 hintX = panel.mLeft + rWords.mNameWidth * nameScale + cGraphSwatchGap * 2.0f;
    put(rWords.mHint, hintX, headY, cGraphLabelSize, 1.0f, hintX + rWords.mHintWidth <= right);

    const f32 valueX = room.mLeft - cTickGap;
    for (u32 i = 0; i < cTicksMost; i++) {
        const f32 y = NebulaRunGraph::lineY(room, rAxis.mStep * static_cast< f32 >(i), rAxis.mTop);
        put(rWords.mTicks[i], valueX, y, cGraphLabelSize, 1.0f, i < rAxis.ticks());
    }
    const f32 stageY = panel.bottom() + cStageRow * 0.5f;
    put(rWords.mStageWord, valueX, stageY, cGraphLabelSize, 1.0f, true);
    const f32 step = room.mWidth / static_cast< f32 >(mGraphColumns);
    for (s32 i = 0; i < static_cast< s32 >(cStagesMost); i++) {
        const bool known = i < mGraphStageCount;
        const f32 from = known ? static_cast< f32 >(mGraphStageStarts[i]) * step : 0.0f;
        const f32 to = known && i + 1 < mGraphStageCount ? static_cast< f32 >(mGraphStageStarts[i + 1]) * step : room.mWidth;
        put(rWords.mStages[i], room.mLeft + (from + to) * 0.5f, stageY, cGraphLabelSize, 1.0f,
            known && to - from >= rWords.mStageWidths[i] + 2.0f);
    }
}

// A place on the picture as the pointer gives it (-1 to 1 each way, left and top -1) in the menu's units.
void NebulaSettingsScreen::toMenu(f32 pointerX, f32 pointerY, f32* pX, f32* pY) const {
    Vec2f screen;
    screen.x = (pointerX + 1.0f) * MR::getScreenWidth() * 0.5f;
    screen.y = (pointerY + 1.0f) * static_cast< s32 >(NebulaFrameClock::cScreenLines) * 0.5f;
    Vec2f layout;
    MR::convertScreenPosToLayoutPos(&layout, screen);
    *pX = layout.x / mZoom;
    *pY = layout.y / mZoom - mMenu->mTranslate.y;
}

bool NebulaSettingsScreen::dragMove(NebulaFrameMove* pMove, u32 axis, f32 at, f32 lo, f32 hi) const {
    // The menu's units are the pointer's moved and scaled on each axis (toMenu): one picture unit's worth from 0.
    f32 x0, y0, x1, y1;
    toMenu(0.0f, 0.0f, &x0, &y0);
    toMenu(1.0f, 1.0f, &x1, &y1);
    const u32 k = axis == NEBULA_MOVE_ACROSS ? 0 : 1;
    const f32 base = k == 0 ? x0 : y0;
    const f32 per = (k == 0 ? x1 : y1) - base;
    if (!(__builtin_fabsf(per) > 1e-6f)) {
        return false;
    }
    // The layout's units per picture unit, as toMenu's screen and layout steps give them.
    Vec2f screen0(MR::getScreenWidth() * 0.5f, static_cast< s32 >(NebulaFrameClock::cScreenLines) * 0.5f);
    Vec2f screen1(MR::getScreenWidth() * 1.0f, static_cast< f32 >(static_cast< s32 >(NebulaFrameClock::cScreenLines)));
    Vec2f layout0, layout1;
    MR::convertScreenPosToLayoutPos(&layout0, screen0);
    MR::convertScreenPosToLayoutPos(&layout1, screen1);
    f32 least = (lo - base) / per;
    f32 most = (hi - base) / per;
    if (least > most) {
        const f32 swap = least;
        least = most;
        most = swap;
    }
    pMove->source = mTouch ? NEBULA_MOVE_FINGER : NEBULA_MOVE_POINTER;
    pMove->axes = axis;
    pMove->from[0] = 0.0f;
    pMove->from[1] = 0.0f;
    pMove->least[0] = 0.0f;
    pMove->least[1] = 0.0f;
    pMove->most[0] = 0.0f;
    pMove->most[1] = 0.0f;
    pMove->from[k] = (at - base) / per;
    pMove->least[k] = least;
    pMove->most[k] = most;
    pMove->units[0] = layout1.x - layout0.x;
    pMove->units[1] = layout1.y - layout0.y;
    return true;
}

// The pointer's input this step, in the menu's units: false while there is none on the picture.
// A finger is taken as itself, not as a pointer with A: down at the place it landed, so what it pressed is what it
// touched however fast it moves on; past the display's touch slop it drags and never taps, however short the drag; let
// go, the buttons answer only a finger that never moved (a tap), and a flick's speed is the list's glide. A touch that
// came and went between two steps is pressed at this one and lifted at the next. A finger that lands on a gliding list
// only stops it. The pointer's A acts as a finger does, as buttons on every desktop do: what it is let go on is chosen,
// so a press can still be taken back by moving off before letting go (C-35); an arrow held down still steps as it is.
bool NebulaSettingsScreen::readInput(f32* pX, f32* pY) {
    mPressed = false;
    mTapped = false;
    NebulaMenuFinger finger;
    mTouch = NebulaHost::menuFinger(&finger);
    if (mTouch) {
        mPointerDown = false;
        f32 fingerX = finger.x;
        f32 fingerY = finger.y;
        if (finger.touch != mTouchSeen) {
            mTouchSeen = finger.touch;
            mTouchDown = true;
            mTouchLiftDue = finger.down == 0;
            mTouchMoved = false;
            mTouchCaught = mGlide != 0.0f || mModGlide[0] != 0.0f || mModGlide[1] != 0.0f;
            mGlide = 0.0f;
            mModGlide[0] = 0.0f;
            mModGlide[1] = 0.0f;
            mPressed = true;
            fingerX = finger.land_x;
            fingerY = finger.land_y;
        } else if (mTouchDown && (mTouchLiftDue || finger.down == 0)) {
            mTouchDown = false;
            mTouchLiftDue = false;
            mTouchMoved = mTouchMoved || finger.moved != 0;
            mTapped = !mTouchMoved && !mTouchCaught;
            f32 x0, y0, x1, y1;
            toMenu(finger.x, finger.y, &x0, &y0);
            toMenu(finger.x + finger.vx * 0.01f, finger.y + finger.vy * 0.01f, &x1, &y1);
            mTouchSpeedY = (y1 - y0) * 100.0f;
        } else if (mTouchDown && !mPressed) {
            mTouchMoved = mTouchMoved || finger.moved != 0;
        }
        mHeld = mTouchDown;
        toMenu(fingerX, fingerY, pX, pY);
        return true;
    }
    mTouchDown = false;
    mTouchLiftDue = false;
    if (!MR::isPointerInScreen(PLAYER_1)) {
        mHeld = false;
        mPointerDown = false;
        return false;
    }
    // The player's pointer as StarPointerController maps it to the screen.
    Vec2f pointer;
    MR::getPointerPastPos(&pointer, 0, PLAYER_1);
    toMenu(pointer.x, pointer.y, pX, pY);
    mPressed = MR::isPressedJump(PLAYER_1);
    mHeld = MR::isHeldJump(PLAYER_1);
    if (mPressed) {
        mPointerDown = true;
        mPointerDownX = *pX;
        mPointerDownY = *pY;
    } else if (mPointerDown && !mHeld) {
        mPointerDown = false;
        mTapped = __builtin_fabsf(*pX - mPointerDownX) <= cDragStart && __builtin_fabsf(*pY - mPointerDownY) <= cDragStart;
    }
    return true;
}

// One glide's step: the distance it goes in `seconds`, its speed slowed for them (0 once it stops).
static f32 glideStep(f32* pSpeed, f32 seconds) {
    if (*pSpeed == 0.0f || seconds <= 0.0f) {
        return 0.0f;
    }
    // e^(-kt) by its series: kt is at most 0.2 (a step counts 0.1 s at most), where five terms are exact to 1e-6. The
    // game has no C library to call.
    const f32 x = cGlideDecay * seconds;
    const f32 fall = 1.0f - x * (1.0f - x * (0.5f - x * (1.0f / 6.0f - x * (1.0f / 24.0f))));
    // The distance is the speed's integral over the step: v (1 - e^(-kt)) / k.
    const f32 distance = *pSpeed * (1.0f - fall) / cGlideDecay;
    *pSpeed *= fall;
    if (__builtin_fabsf(*pSpeed) < cGlideStop) {
        *pSpeed = 0.0f;
    }
    return distance;
}

// A flick's speed as a list takes it: none under cGlideMin, at most cGlideMax.
static f32 glideOf(f32 speed) {
    if (__builtin_fabsf(speed) < cGlideMin) {
        return 0.0f;
    }
    return clamp(speed, -cGlideMax, cGlideMax);
}

// The lists gliding after a flick, by the time since the last step: alike at any frame rate. Each stops at its ends.
void NebulaSettingsScreen::glideList() {
    const u64 now = NebulaHost::clockNs();
    f32 seconds = mGlideNs != 0u && now > mGlideNs ? static_cast< f32 >(now - mGlideNs) * 1.0e-9f : 0.0f;
    seconds = seconds < 0.1f ? seconds : 0.1f;
    mGlideNs = now;
    if (mGlide != 0.0f) {
        mScrollTarget += glideStep(&mGlide, seconds);
        if (mScrollTarget <= 0.0f || mScrollTarget >= mMaxScroll) {
            mScrollTarget = clamp(mScrollTarget, 0.0f, mMaxScroll);
            mGlide = 0.0f;
        }
        mDraggedAt = static_cast< s32 >(mShown.selected);
    }
    for (s32 l = 0; l < 2; l++) {
        if (mModGlide[l] == 0.0f) {
            continue;
        }
        if (!mModFree[l]) {
            mModFree[l] = true;
            mModFreeScroll[l] = mModScroll[l];
        }
        mModFreeScroll[l] += glideStep(&mModGlide[l], seconds);
        if (mModFreeScroll[l] <= 0.0f || mModFreeScroll[l] >= mModMaxScroll[l]) {
            mModFreeScroll[l] = clamp(mModFreeScroll[l], 0.0f, mModMaxScroll[l]);
            mModGlide[l] = 0.0f;
        }
    }
}

// The pointer, in the menu's units: over a page's button, a row (its buttons, its arrows, its slider), the footer's
// buttons or the question's. A mouse or a remote moving picks the row under it, and A chooses what it is over. A finger
// picks nothing on its way: held and moved it scrolls the list (a slider's row, moved along the slider, takes the
// slider), let go it glides on, and a tap chooses what it touched. A row the pointer picks never scrolls the list: it is
// in sight under the pointer already.
void NebulaSettingsScreen::readPointer(const NebulaSettingsView& rView) {
    mHoverRow = -1;
    mHoverTab = -1;
    mHoverTabMore = 0;
    mHoverRowButton = -1;
    mHoverArrow = 0;
    mHoverSlider = false;
    mHoverButton = nullptr;
    mHoverModButton = -1;
    mBar.mHover = false;
    mModBars[0].mHover = false;
    mModBars[1].mHover = false;
    glideList();
    if (mSwipeFrames > 0) {
        mSwipeFrames--;
    }
    // The wheel's (and a touchpad's) turn, in the menu's units: a notch, a tenth of the screen's height. It scrolls the
    // list (an update notice's notes), never the selection, and the list stops at its ends.
    f32 wheel = 0.0f;
    const s32 turn = NebulaHost::pointerWheel();
    if (turn != 0 && mFrame > 1 && (mHome ? mNotesShown : mQuestionShown < 0)) {
        Vec2f edge, top, bottom;
        edge.x = 0.0f;
        edge.y = 0.0f;
        MR::convertScreenPosToLayoutPos(&top, edge);
        edge.y = static_cast< s32 >(NebulaFrameClock::cScreenLines);
        MR::convertScreenPosToLayoutPos(&bottom, edge);
        wheel = static_cast< f32 >(turn) * (mHome ? cNotesStep / 120.0f : __builtin_fabsf(bottom.y - top.y) / 1200.0f);
        if (mHome || !hasModLists(rView)) {
            mGlide = 0.0f;
            mScrollTarget -= wheel;
            mDraggedAt = static_cast< s32 >(rView.selected);
            mSwipeFrames = cSwipeHoverFrames;
        }
    }
    f32 x = mPointerX;
    f32 y = mPointerY;
    // A binding that waits for an input takes the mouse's buttons itself, wherever the pointer is.
    if (!readInput(&x, &y) || rView.status == NEBULA_SETTINGS_STATUS_CAPTURE_KEY ||
        rView.status == NEBULA_SETTINGS_STATUS_CAPTURE_PAD) {
        mDragRow = -1;
        mDragging = false;
        mModSwipeList = -1;
        mModPageSwipe = false;
        mModPageSwipeLive = false;
        mPressing = false;
        mScrollDrag = false;
        mHeldArrow = 0;
        mSliderRow = -1;
        return;
    }
    // An update's notice drops in past a pointer that rests: no move of the pointer, which would choose the answer passing
    // under it (Skip this version, in the middle), and a press on the way in is not meant for an answer either.
    const bool notice = mHome && isLauncherNotice(mHomeView);
    const f32 rise = mMenu->mTranslate.y;
    const f32 fromY = notice ? mPointerY + mPointerRise - rise : mPointerY;
    mPointerRise = rise;
    if (notice && mOpen < 1.0f) {
        mPointerX = x;
        mPointerY = y;
        mPointerDown = false;
        mTouchCaught = true;
        return;
    }
    // A mouse or a remote moving takes the selection; a finger only by what it presses.
    if (mTouch ? mPressed : (__builtin_fabsf(x - mPointerX) > 0.5f || __builtin_fabsf(y - fromY) > 0.5f)) {
        mPointerMode = true;
        mPointerHidden = false;
    }
    if (mPressed) {
        mPointerHidden = false;
    }
    mPointerX = x;
    mPointerY = y;
    if (mHome) {
        readHomePointer(x, y);
        return;
    }

    if (mQuestionShown >= 0) {
        // The leave question's list of changes: the wheel and a click on it turn its pages.
        if (rView.status == NEBULA_SETTINGS_STATUS_LEAVE && leavePages(rView) > 1) {
            const s32 notches = NebulaHost::pointerWheel();
            const bool onList = mTapped && __builtin_fabsf(x) <= mQuestionPanel->mSize.width * 0.5f &&
                                y <= mQuestionPanel->mSize.height * 0.5f &&
                                y >= -mQuestionPanel->mSize.height * 0.5f + cQuestionMargin + cButtonHeight + cReach;
            if (notches != 0 || onList) {
                NebulaHost::settingsInput(NEBULA_SETTINGS_CHANGE, notches > 0 ? -1 : 1);
            }
        }
        // The HDR calibration's window is moved and scaled: the pointer in its own units.
        const bool hdr = rView.status == NEBULA_SETTINGS_STATUS_HDR_CALIBRATION;
        const f32 scale = hdr ? mHdrScale : 1.0f;
        const f32 qx = hdr ? (x - mHdrX) / scale : x;
        const f32 qy = hdr ? (y - mHdrY) / scale : y;
        for (s32 i = 0; i < mChoiceCount; i++) {
            const Chip& rChip = mChoices[i].mChip;
            if (!mChoices[i].mOff && isOnButton(qx, qy, rChip.mX, rChip.mRoot->mTranslate.y, rChip.mWidth, cButtonHeight, cButtonGap)) {
                mHoverButton = &mChoices[i];
            }
        }
        pressColorPicture(rView, x, y);
        mHdrHover = hdr && mHoverButton == nullptr && x >= mHdrSliderLeft - cKnobSize * 0.5f * scale &&
                    x <= mHdrSliderRight + cKnobSize * 0.5f * scale && __builtin_fabsf(y - mHdrSliderY) <= cKnobSize * 0.5f * scale + cReach;
        if (mHdrDragging) {
            if (hdr && mHeld) {
                dragHdr(rView, x);
                return;
            }
            mHdrDragging = false;
        }
        if (mHdrHover && mPressed) {
            mPointerMode = true;
            mHdrDragging = true;
            dragHdr(rView, x);
            return;
        }
    } else {
        for (u32 i = 0; i < rView.page_count && rView.locked == 0; i++) {
            if (i != rView.page && isOnButton(x, y, mTabs[i].mX, mTabY, mTabs[i].mWidth, cTabHeight, cTabGap)) {
                mHoverTab = static_cast< s32 >(i);
            }
        }
        for (s32 i = 0; i < 2 && rView.locked == 0; i++) {
            if (mTabMore[i]->IsVisible() && isOnButton(x, y, mTabMoreX[i], mTabY, cTabArrow, cTabHeight, cTabGap)) {
                mHoverTabMore = i == 0 ? -1 : 1;
            }
        }
        // The scroll bars before what is under them.
        const bool lists = hasModLists(rView);
        if (!mScrollDrag && mSliderRow < 0 && !mDragging && !mPressing) {
            f32 scroll = lists ? mModPageTarget : mScrollTarget;
            if (readBar(mBar, x, y, (mListTop - mListBottom) - mRowHeight, &scroll)) {
                mGlide = 0.0f;
                (lists ? mModPageTarget : mScrollTarget) = scroll;
                mDraggedAt = static_cast< s32 >(rView.selected);
                return;
            }
            for (s32 l = 0; l < 2 && lists; l++) {
                scroll = mModFree[l] ? mModFreeScroll[l] : mModScroll[l];
                if (readBar(mModBars[l], x, y, mModBars[l].mHigh - mRowHeight, &scroll)) {
                    mModGlide[l] = 0.0f;
                    mModFree[l] = true;
                    mModFreeScroll[l] = scroll;
                    mDragRow = -1;
                    mModSwipeList = -1;
                    return;
                }
            }
        }
        for (s32 i = 0; i < FooterNum; i++) {
            if (footerShown(rView, i) && !mFooter[i].mOff &&
                isOnButton(x, y, mFooter[i].mChip.mX, mFooterY, mFooter[i].mChip.mWidth, cButtonHeight, cButtonGap)) {
                mHoverButton = &mFooter[i];
            }
        }
        if (hasModLists(rView)) {
            readModsPointer(rView, x, y, wheel);
        } else if (x >= mLeft && x <= mRight && y <= mListTop && y >= mListBottom && !mScrollDrag && mSwipeFrames == 0) {
            s32 row = static_cast< s32 >((mListTop - y + mScroll) / mRowHeight);
            if (mCardRows) {
                // The card under the pointer; none in the gaps between them.
                const f32 across = x - mLeft;
                const f32 down = mListTop - y + mScroll;
                const s32 column = static_cast< s32 >(across / (mGrid.width + NebulaCardGrid::cGap));
                const s32 line = static_cast< s32 >(down / mGrid.line);
                const bool gap = across - column * (mGrid.width + NebulaCardGrid::cGap) > mGrid.width ||
                                 down - line * mGrid.line > mGrid.line - NebulaCardGrid::cGap;
                row = gap || column >= mGrid.columns ? -1 : line * mGrid.columns + column;
            }
            const NebulaSettingsRow* pData = row >= 0 ? rowAt(rView, static_cast< u32 >(row)) : nullptr;
            if (pData != nullptr && (pData->flags & NEBULA_SETTINGS_ROW_HEADING) == 0) {
                mHoverRow = row;
                const Row& rRow = mRows[row];
                // A row's buttons and arrows reach the whole row's height, and half the room to what is beside them.
                for (s32 i = 0; i < rRow.mButtonCount; i++) {
                    if (__builtin_fabsf(x - rRow.mButtons[i].mX) <= (rRow.mButtons[i].mWidth + cRowButtonGap) * 0.5f) {
                        mHoverRowButton = i;
                    }
                }
                for (s32 i = 0; i < 2 && rRow.mArrows; i++) {
                    if (__builtin_fabsf(x - rRow.mArrowX[i]) <= (cArrowWidth + cRowButtonGap) * 0.5f) {
                        mHoverArrow = i == 0 ? -1 : 1;
                    }
                }
                mHoverSlider = rRow.mSliderRight > rRow.mSliderLeft && x >= rRow.mSliderLeft - mKnob &&
                               x <= rRow.mSliderRight + mKnob;
            }
        }
    }

    // A finger lifted points at nothing: what it last touched does not stay lit.
    if (mTouch && !mHeld && !mTapped) {
        mHoverRow = -1;
        mHoverTab = -1;
        mHoverRowButton = -1;
        mHoverArrow = 0;
        mHoverSlider = false;
        mHoverButton = nullptr;
        mHoverModButton = -1;
        mHdrHover = false;
    }
    // A slider held down follows the pointer along it; an arrow held down steps again and again, stopping at the end.
    if (mSliderRow >= 0) {
        if (mHeld) {
            dragSlider(rView, x);
            return;
        }
        mSliderRow = -1;
    }
    if (mHeldArrow != 0) {
        if (mHeld && !(mTouch && mTouchMoved)) {
            mHeldFrames++;
            if (mHoverArrow == mHeldArrow && mHoverRow == static_cast< s32 >(rView.selected) && mHeldFrames >= cRepeatDelay &&
                (mHeldFrames - cRepeatDelay) % cRepeatEvery == 0) {
                NebulaHost::settingsInput(NEBULA_SETTINGS_CHANGE, mHeldArrow);
            }
            return;
        }
        mHeldArrow = 0;
    }
    if (!mTouch && mPointerMode && mHoverRow >= 0 && mHoverRow != static_cast< s32 >(rView.selected)) {
        mPointerRow = mHoverRow;
        mDraggedAt = mHoverRow;
        NebulaHost::settingsInput(NEBULA_SETTINGS_SELECT_ROW, mHoverRow);
    }
    // The list held down: what the press does waits, so a swipe over an arrow or a slider changes nothing. Moved up or
    // down (a finger: past its slop), the list follows; along a slider, the slider follows; held still on an arrow, it
    // steps and goes on stepping. Let go without moving, what was pressed is clicked: an arrow steps (going round at its
    // ends), a slider takes the step under the pointer, a row its own. A finger let go while it drags the list leaves it
    // gliding.
    if (mPressing) {
        if (mHeld) {
            const f32 across = __builtin_fabsf(x - mPressX);
            const f32 along = __builtin_fabsf(y - mPressY);
            const bool moved = mTouch ? mTouchMoved : across > cDragStart || along > cDragStart;
            if (!mScrollDrag && moved && mPressSlider && across >= along) {
                mPressing = false;
                mSliderRow = mPressRow;
                dragSlider(rView, x);
                return;
            }
            if (!mScrollDrag && (mTouch ? moved : along > cDragStart)) {
                mScrollDrag = true;
                if (mTouch) {
                    // The list takes the finger from here, not from where it landed: it does not jump by the slop.
                    mPressY = y;
                    mPressScroll = mScroll;
                }
            }
            if (mScrollDrag) {
                mScrollTarget = mPressScroll + (y - mPressY);
                mDraggedAt = static_cast< s32 >(rView.selected);
                return;
            }
            if (mPressArrow != 0 && !moved && ++mHeldFrames >= cRepeatDelay) {
                mPressing = false;
                if (mTouch) {
                    mPointerRow = mPressRow;
                    mDraggedAt = mPressRow;
                    NebulaHost::settingsInput(NEBULA_SETTINGS_SELECT_ROW, mPressRow);
                }
                NebulaHost::settingsInput(NEBULA_SETTINGS_CHANGE, mPressArrow * 2);
                mHeldArrow = mPressArrow;
                mHeldFrames = cRepeatDelay;
            }
            return;
        }
        mPressing = false;
        if (mScrollDrag || (mTouch && mTouchMoved)) {
            if (mTouch) {
                mGlide = glideOf(mTouchSpeedY);
            }
            mDraggedAt = static_cast< s32 >(rView.selected);
        } else if (mPressRow >= 0 && (mTouch ? mTapped : mPressRow == mHoverRow)) {
            if (mTouch) {
                mPointerRow = mPressRow;
                mDraggedAt = mPressRow;
                NebulaHost::settingsInput(NEBULA_SETTINGS_SELECT_ROW, mPressRow);
            }
            if (mPressArrow != 0) {
                if (mTouch || mHoverArrow == mPressArrow) {
                    NebulaHost::settingsInput(NEBULA_SETTINGS_CHANGE, mPressArrow * 2);
                }
            } else if (mPressSlider) {
                mSliderRow = mPressRow;
                dragSlider(rView, mPressX);
                mSliderRow = -1;
            } else {
                clickRow(rView, mPressRow, mPressButton);
            }
        }
        mScrollDrag = false;
        return;
    }
    if (mTapped && mHoverButton != nullptr) {
        NebulaHost::settingsInput(mHoverButton->mAction, 0);
    } else if (mTapped && mHoverTab >= 0 && rView.locked == 0) {
        NebulaHost::settingsInput(NEBULA_SETTINGS_SELECT_PAGE, mHoverTab);
    } else if (mTapped && mHoverTabMore != 0 && rView.locked == 0) {
        // The next page that way that does not show.
        s32 page = static_cast< s32 >(rView.page);
        while (page + mHoverTabMore >= 0 && page + mHoverTabMore < static_cast< s32 >(rView.page_count) && mTabs[page].mWidth > 0.0f) {
            page += mHoverTabMore;
        }
        NebulaHost::settingsInput(NEBULA_SETTINGS_SELECT_PAGE, page);
    } else if (mPressed && !hasModLists(rView) && mQuestionShown < 0 && x >= mLeft && x <= mRight && y <= mListTop &&
               y >= mListBottom) {
        mPressing = true;
        mPressRow = mHoverRow;
        mPressArrow = mHoverRow >= 0 ? mHoverArrow : 0;
        mPressSlider = mHoverRow >= 0 && mHoverSlider;
        mPressButton = mHoverRow >= 0 ? mHoverRowButton : -1;
        mPressX = x;
        mPressY = y;
        mPressScroll = mScroll;
        mScrollTarget = mScroll;  // a list still settling holds under the pointer
        mHeldFrames = 0;
        if (!mTouch && (mPressArrow != 0 || mPressSlider)) {
            mPointerMode = true;
            mPointerRow = mHoverRow;
            mDraggedAt = mHoverRow;
            NebulaHost::settingsInput(NEBULA_SETTINGS_SELECT_ROW, mHoverRow);
        }
        // A touch lifted before this step saw it down is let go at the next: nothing more now.
    }
}

// A row clicked: its button `button` (a row with one anywhere along it), or a setting stepped on as its right arrow
// does (a binding waits for an input). A slider's row takes the slider itself.
void NebulaSettingsScreen::clickRow(const NebulaSettingsView& rView, s32 row, s32 button) {
    const NebulaSettingsRow* pData = rowAt(rView, static_cast< u32 >(row));
    if (pData == nullptr) {
        return;
    }
    const Row& rRow = mRows[row];
    mPointerMode = true;
    mPointerRow = row;
    mDraggedAt = row;
    if (hasButtons(pData) && (button >= 0 || rRow.mButtonCount == 1)) {
        NebulaHost::settingsInput(NEBULA_SETTINGS_SELECT_ROW, row);
        NebulaHost::settingsInput(NEBULA_SETTINGS_PRESS, button >= 0 ? button : 0);
    } else if ((pData->flags & NEBULA_SETTINGS_ROW_CHANGES) != 0 && !hasSlider(*pData)) {
        NebulaHost::settingsInput(NEBULA_SETTINGS_SELECT_ROW, row);
        // A setting with arrows changes by its arrows (or left and right): a click or a tap on its name only selects it,
        // so a finger that lands on a row on its way never changes it. One without arrows (on or off) changes.
        if (!hasArrows(*pData)) {
            NebulaHost::settingsInput(NEBULA_SETTINGS_CHANGE, 1);
        }
    }
}

// The slider held down set to the step under the pointer.
void NebulaSettingsScreen::dragSlider(const NebulaSettingsView& rView, f32 x) {
    const NebulaSettingsRow* pData = rowAt(rView, static_cast< u32 >(mSliderRow));
    if (pData == nullptr || !hasSlider(*pData)) {
        mSliderRow = -1;
        return;
    }
    const Row& rRow = mRows[mSliderRow];
    const f32 length = rRow.mSliderRight - rRow.mSliderLeft;
    if (length <= 0.0f) {
        return;
    }
    const s32 step = static_cast< s32 >(clamp((x - rRow.mSliderLeft) / length, 0.0f, 1.0f) * pData->slider_steps + 0.5f);
    const bool selected = mSliderRow == static_cast< s32 >(rView.selected);
    if (!selected) {
        NebulaHost::settingsInput(NEBULA_SETTINGS_SELECT_ROW, mSliderRow);
    }
    if (!selected || step != static_cast< s32 >(pData->slider_at)) {
        NebulaHost::settingsInput(NEBULA_SETTINGS_SET_VALUE, step);
    }
}

// The pointer over the MODS page's lists and buttons. A mod under a mouse or a remote is selected; held down and moved,
// it is dragged at once. A finger's touch on a mod selects it; held still on it (cPickUpFrames), the mod is picked up
// and then follows the finger; moved sooner, the finger scrolls the list. Let go over a list, a dragged mod lands there
// (the line shows where). Held at a list's top or bottom edge, the list scrolls under it. Held down on a list's free space
// and moved, the list scrolls (a finger's flick leaves it gliding); the wheel scrolls the list under the pointer. A click
// on a button presses it.
void NebulaSettingsScreen::readModsPointer(const NebulaSettingsView& rView, f32 x, f32 y, f32 wheel) {
    const Row* const pButtonsRow = mModButtonsRow >= 0 ? &mRows[mModButtonsRow] : nullptr;
    for (s32 i = 0; i < mModButtonCount; i++) {
        if (!(pButtonsRow != nullptr && pButtonsRow->mButtons[i].mOff) && mModButtons[i].mRoot->IsVisible() &&
            isOnButton(x, y, mModButtons[i].mX, modButtonY(i), mModButtons[i].mWidth, cButtonHeight, 8.0f)) {
            mHoverModButton = i;
        }
    }
    // The list and the place under the pointer.
    s32 overList = -1;
    for (s32 i = 0; i < 2; i++) {
        if (x >= mModLeft[i] - cModsGap * 0.5f && x <= mModLeft[i] + mModWidth + cModsGap * 0.5f && y <= mClipTop + cReach &&
            y >= mClipBottom - cReach) {
            overList = i;
        }
    }
    // The wheel scrolls the list under the pointer; away from both lists, the page when it scrolls (MODQA-071), else the
    // list that holds the selection.
    if (wheel != 0.0f && overList < 0 && mModPageMax > 0.0f && !mDragging) {
        mModPageTarget = clamp(mModPageTarget - wheel, 0.0f, mModPageMax);
        mPointerMode = true;  // the page stays where the wheel left it until the keys move the selection
        wheel = 0.0f;
    }
    s32 wheelList = overList;
    if (wheelList < 0 && rView.selected < rView.total_rows) {
        wheelList = mItemList[rView.selected];
    }
    if (wheel != 0.0f && wheelList >= 0 && wheelList < 2 && !mDragging) {
        mModGlide[wheelList] = 0.0f;
        if (!mModFree[wheelList]) {
            mModFree[wheelList] = true;
            mModFreeScroll[wheelList] = mModScroll[wheelList];
        }
        mModFreeScroll[wheelList] -= wheel;
        mPointerMode = true;  // the list stays where the wheel left it until the keys move the selection
    }
    s32 hovered = -1;
    if (overList >= 0 && y <= mClipTop && y >= mClipBottom) {
        const s32 place = static_cast< s32 >((mModItemsTop - y + mModScroll[overList]) / mRowHeight);
        for (s32 i = 0; i < static_cast< s32 >(rView.total_rows); i++) {
            if (mItemList[i] == overList && mItemPlace[i] == place) {
                hovered = i;
            }
        }
    }
    if (!mDragging) {
        mHoverRow = hovered;
    }
    // A page that scrolls (MODQA-071): held down off the lists, a mouse's drag or a finger's swipe moves it; a finger's
    // only once it moved past the slop (a tap on a button still presses it), and once it moved it presses nothing.
    if (mPressed && mModPageMax > 0.0f && overList < 0 && mModSwipeList < 0 && mDragRow < 0 && y <= mListTop &&
        y >= mListBottom && x >= mLeft && x <= mRight + 18.0f && (mTouch || mHoverModButton < 0)) {
        mModPageSwipe = true;
        mModPageSwipeLive = !mTouch;
        mModPageSwipeFrom = mModPageShift;
        mDragFromY = y;
    }
    if (mModPageSwipe) {
        if (mHeld) {
            if (!mModPageSwipeLive && mTouchMoved) {
                mModPageSwipeLive = true;  // from here, not from where the finger landed: no jump by the slop
                mModPageSwipeFrom = mModPageShift;
                mDragFromY = y;
            }
            if (mModPageSwipeLive) {
                mPointerMode = true;
                mHoverModButton = -1;
                mModPageTarget = clamp(mModPageSwipeFrom + (y - mDragFromY), 0.0f, mModPageMax);
                return;
            }
        } else {
            const bool swiped = mModPageSwipeLive;
            mModPageSwipe = false;
            mModPageSwipeLive = false;
            if (swiped) {
                return;
            }
        }
    }
    // The pointer moving on a list's free space (or a finger's swipe begun on a mod) scrolls that list; let go, it stays
    // there, or glides on after a finger's flick.
    if (mModSwipeList >= 0) {
        if (mHeld) {
            if (mTouch && !mModSwipeLive) {
                if (!mTouchMoved) {
                    return;
                }
                // The list takes the finger from here, not from where it landed: it does not jump by the slop.
                mModSwipeLive = true;
                mModSwipeFrom = mModScroll[mModSwipeList];
                mDragFromY = y;
            }
            mModFree[mModSwipeList] = true;
            mModFreeScroll[mModSwipeList] = mModSwipeFrom + (y - mDragFromY);
            return;
        }
        if (mTouch && mTouchMoved) {
            mModFree[mModSwipeList] = true;
            mModGlide[mModSwipeList] = glideOf(mTouchSpeedY);
        }
        mModSwipeList = -1;
        mModSwipeLive = false;
        return;
    }
    if (mDragRow >= 0) {
        const s32 index = mDragRow;
        if (mTouch && !mDragging) {
            const s32 list = index >= 0 && index < static_cast< s32 >(rView.total_rows) ? mItemList[index] : -1;
            if (mHeld && mTouchMoved) {
                // Moved before it was picked up: the swipe scrolls the mod's list.
                mDragRow = -1;
                if (list >= 0) {
                    mModSwipeList = list;
                    mModSwipeLive = true;
                    mModSwipeFrom = mModScroll[list];
                    mDragFromY = y;
                }
                return;
            }
            if (!mHeld) {
                // Let go without moving: a tap, which selects the mod (a tap that stopped a gliding list does nothing).
                if (mTapped) {
                    mPointerRow = index;
                    NebulaHost::settingsInput(NEBULA_SETTINGS_SELECT_ROW, index);
                }
                mDragRow = -1;
                return;
            }
            if (++mModHoldFrames < cPickUpFrames) {
                return;
            }
            // Held still: picked up, and moved from here.
            mPointerRow = index;
            NebulaHost::settingsInput(NEBULA_SETTINGS_SELECT_ROW, index);
            mDragging = true;
            mDragFromX = x;
            mDragFromY = y;
            mEdgeScrollNs = 0u;
            MR::startSystemSE("SE_SY_TALK_FOCUS_ITEM");
        }
        const bool moved = __builtin_fabsf(x - mDragFromX) > cDragStart || __builtin_fabsf(y - mDragFromY) > cDragStart;
        if (!mDragging && moved) {
            mDragging = true;
            mEdgeScrollNs = 0u;
            MR::startSystemSE("SE_SY_TALK_FOCUS_ITEM");
        }
        mDropList = mDragging ? overList : -1;
        if (mDropList >= 0) {
            edgeScroll(mDropList, y);
        } else {
            mEdgeScrollNs = 0u;
        }
        if (mDropList >= 0) {
            const s32 place = static_cast< s32 >((mModItemsTop - y + mModScroll[mDropList]) / mRowHeight + 0.5f);
            mDropPlace = place < 0 ? 0 : place > mModCounts[mDropList] ? mModCounts[mDropList] : place;
        }
        if (!mHeld) {
            // Let go: into the list under the pointer at the line's place (counted without the mod itself).
            if (mDragging && mDropList >= 0 && index >= 0 && index < static_cast< s32 >(rView.total_rows)) {
                s32 place = mDropPlace;
                if (mDropList == mItemList[index] && place > mItemPlace[index]) {
                    place--;
                }
                if (mDropList != mItemList[index] || place != mItemPlace[index]) {
                    NebulaHost::settingsInput(NEBULA_SETTINGS_SELECT_ROW, mDragRow);
                    NebulaHost::settingsInput(NEBULA_SETTINGS_MOVE_MOD, (mDropList + 1) << 16 | place);
                    MR::startSystemSE("SE_SY_SELECT_PAUSE_ITEM");
                    const char* pLabel = rView.rows[index].label;
                    u32 length = 0;
                    while (pLabel[length] != '\0') {
                        length++;
                    }
                    char* const pSettle = mSettleLabel.room(length + 1);
                    for (u32 i = 0; i <= length; i++) {
                        pSettle[i] = pLabel[i];
                    }
                    mSettleList = mDropList;
                    mSettlePlace = place;
                    mSettleFrames = 4;
                }
            }
            if (mDragging) {
                // The dropped mod stays selected: the row under the pointer (the drop line rounds to the nearest gap,
                // so it can be a neighbour) is picked again only once the pointer moves.
                mPointerMode = false;
            }
            mDragRow = -1;
            mDragging = false;
            mDropList = -1;
            mEdgeScrollNs = 0u;
        }
        return;
    }
    if (mHoverModButton >= 0 && mModButtonsRow >= 0) {
        if (mTapped) {
            NebulaHost::settingsInput(NEBULA_SETTINGS_SELECT_ROW, mModButtonsRow);
            NebulaHost::settingsInput(NEBULA_SETTINGS_PRESS, mHoverModButton);
        }
        return;
    }
    if (!mPressed) {
        return;
    }
    if (hovered >= 0) {
        // Held down: a mouse's or a remote's mod is selected and dragged once it moves; a finger's waits (above).
        mPointerMode = true;
        if (!mTouch) {
            mPointerRow = hovered;
            NebulaHost::settingsInput(NEBULA_SETTINGS_SELECT_ROW, hovered);
        }
        mDragRow = hovered;
        mDragFromX = x;
        mDragFromY = y;
        mModHoldFrames = 0;
    } else if (overList >= 0) {
        // Held down on the list's free space: moved, the list follows.
        mPointerMode = true;
        mModSwipeList = overList;
        mModSwipeLive = !mTouch;
        mModSwipeFrom = mModScroll[overList];
        mDragFromY = y;
    }
}

// A dragged mod at the top or bottom edge of the list under it (a row's height in from it, or past it): the list scrolls
// toward that edge, faster the further in, by the time since the last frame so at any frame rate alike.
void NebulaSettingsScreen::edgeScroll(s32 list, f32 y) {
    const u64 now = NebulaHost::clockNs();
    const f32 seconds = mEdgeScrollNs != 0u && now > mEdgeScrollNs ? static_cast< f32 >(now - mEdgeScrollNs) * 1.0e-9f : 0.0f;
    mEdgeScrollNs = now;
    // > 0 toward the top, < 0 toward the bottom: from the middle of the first or last row in sight (0) to the edge (1).
    const f32 band = mRowHeight * 0.5f;
    f32 depth = 0.0f;
    if (y > mClipTop - band) {
        depth = (y - (mClipTop - band)) / band;
    } else if (y < mClipBottom + band) {
        depth = (y - (mClipBottom + band)) / band;
    }
    depth = clamp(depth, -1.0f, 1.0f);
    if (depth == 0.0f || seconds <= 0.0f) {
        return;
    }
    const f32 step = depth * cEdgeScrollRows * mRowHeight * (seconds < 0.1f ? seconds : 0.1f);
    if (!mModFree[list]) {
        mModFree[list] = true;
        mModFreeScroll[list] = mModScroll[list];
    }
    // The top edge shows earlier mods (less scroll), the bottom later ones; the layout keeps it in the list's range.
    mModFreeScroll[list] -= step;
    mModScroll[list] = mModFreeScroll[list];
}

// The pointer over the HOME Menu's answers: a mouse or a remote moving onto one selects it (the host's selection, as the
// keys move it), A let go on it chooses it; a finger's tap chooses it. The host's menu plays its sounds.
void NebulaSettingsScreen::readHomePointer(f32 x, f32 y) {
    if (mNotesShown && readNotesPointer(x, y)) {
        return;
    }
    if (mTouch && !mHeld && !mTapped) {
        return;  // a finger lifted points at nothing
    }
    s32 hovered = -1;
    for (s32 i = 0; i < mChoiceCount; i++) {
        const Chip& rChip = mChoices[i].mChip;
        if (isOnButton(x, y, rChip.mX, rChip.mRoot->mTranslate.y, rChip.mWidth, cButtonHeight, cHomeGap)) {
            hovered = i;
            // On a notice only the chosen answer shines: not a second one under a pointer that rests.
            if (mTouch || mPointerMode || !isLauncherNotice(mHomeView)) {
                mHoverButton = &mChoices[i];
            }
        }
    }
    if (hovered < 0) {
        return;
    }
    if (!mTouch && mPointerMode && hovered != (mHomeView & 0xFF)) {
        NebulaHomeMenu::point(hovered);
        mHomePointed = hovered;
    }
    if (mTapped) {
        NebulaHomeMenu::choose(hovered);
    }
}

// The pointer on an update notice's notes: their scroll bar, or the notes held down and moved, which follow it (a finger:
// past its slop, and its flick leaves them gliding). True while it has the pointer: let go over an answer, it chooses none.
bool NebulaSettingsScreen::readNotesPointer(f32 x, f32 y) {
    if (!mPressing) {
        mNotesBar.mHover = false;
        if (readBar(mNotesBar, x, y, mNotesBar.mHigh - cNotesPitch, &mScrollTarget)) {
            mGlide = 0.0f;
            return true;
        }
        if (mPressed && mNotice.mOver > 0.0f && __builtin_fabsf(x) <= mQuestionPanel->mSize.width * 0.5f && y <= mNotice.mTop && y >= mNotice.mBottom) {
            mPressing = true;
            mPressY = y;
            mPressScroll = mScroll;
            mScrollTarget = mScroll;  // notes still settling hold under the pointer
        }
        return mPressing;
    }
    if (mHeld) {
        if (!mScrollDrag && (mTouch ? mTouchMoved : __builtin_fabsf(y - mPressY) > cDragStart)) {
            mScrollDrag = true;
            if (mTouch) {
                mPressY = y;  // from here, not from where it landed: no jump by the slop
                mPressScroll = mScroll;
            }
        }
        if (mScrollDrag) {
            mScrollTarget = mPressScroll + (y - mPressY);
        }
        return true;
    }
    if (mTouch && mScrollDrag) {
        mGlide = glideOf(mTouchSpeedY);
    }
    mPressing = false;
    mScrollDrag = false;
    return true;
}

// A scroll bar from `top` to `bottom` at `x` for a list scrolled `scroll` of `over`; hidden when the list does not scroll.
void NebulaSettingsScreen::placeBar(Bar& rBar, f32 x, f32 top, f32 bottom, f32 over, f32 scroll) {
    using namespace NebulaSettingsLayout;
    rBar.mShown = over > 0.5f && top - bottom > 8.0f;
    rBar.mTrack->SetVisible(rBar.mShown);
    rBar.mThumb->SetVisible(rBar.mShown);
    if (!rBar.mShown) {
        rBar.mDrag = false;
        rBar.mHover = false;
        return;
    }
    rBar.mX = x;
    rBar.mTop = top;
    rBar.mHigh = top - bottom;
    rBar.mOver = over;
    rBar.mThumbHigh = thumbHeight(rBar.mHigh, rBar.mHigh, over);
    rBar.mThumbY = thumbMiddle(top, rBar.mHigh, rBar.mThumbHigh, over, scroll);
    const bool lit = rBar.mHover || rBar.mDrag;
    const f32 width = lit ? cBarWidth + 2.0f : cBarWidth;
    paint(rBar.mThumb, lit ? ink().mThumbLit : ink().mThumb, lit ? ink().mThumbLit : ink().mThumb);
    shape(rBar.mTrack, x, (top + bottom) * 0.5f, width, rBar.mHigh, width * 0.5f);
    shape(rBar.mThumb, x, rBar.mThumbY, width, rBar.mThumbHigh, width * 0.5f);
}

// The pointer at (x, y) and a scroll bar: its thumb taken and dragged, the track above or below it pressed for `page`
// that way. True: the bar has the pointer's press, and *pScroll is where the list goes.
bool NebulaSettingsScreen::readBar(Bar& rBar, f32 x, f32 y, f32 page, f32* pScroll) {
    using namespace NebulaSettingsLayout;
    if (!rBar.mShown) {
        return false;
    }
    if (rBar.mDrag) {
        if (mHeld) {
            *pScroll = scrollAt(rBar.mTop, rBar.mHigh, rBar.mThumbHigh, rBar.mOver, y - rBar.mGrab);
        } else {
            rBar.mDrag = false;
        }
        return true;
    }
    rBar.mHover = __builtin_fabsf(x - rBar.mX) <= cBarReach && y <= rBar.mTop && y >= rBar.mTop - rBar.mHigh && !(mTouch && !mHeld);
    if (!rBar.mHover || !mPressed) {
        return false;
    }
    mPointerMode = true;
    const f32 from = y - rBar.mThumbY;
    if (__builtin_fabsf(from) <= rBar.mThumbHigh * 0.5f) {
        rBar.mDrag = true;
        rBar.mGrab = from;
    } else {
        *pScroll = clamp(*pScroll + (from < 0.0f ? page : -page), 0.0f, rBar.mOver);
    }
    return true;
}

// A button's art `width` x `height` centred on (x, y); it grows and shines while focused (under the pointer, or the
// selected one).
void NebulaSettingsScreen::placeChip(Chip& rChip, f32 x, f32 y, f32 width, f32 height, bool focused) {
    rChip.mFocusLevel += ((focused ? 1.0f : 0.0f) - rChip.mFocusLevel) * 0.35f;
    rChip.mX = x;
    rChip.mWidth = width;
    rChip.mHeight = height;
    shapeChip(rChip, width, height);
    const f32 grow = 1.0f + 0.05f * rChip.mFocusLevel;
    rChip.mRoot->mTranslate = Vec3f(x, y, 0.0f);
    rChip.mRoot->mScale = Vec2f(grow, grow);
    rChip.mLayers[LayerShine]->SetVisible(rChip.mFocusLevel > 0.02f);
    rChip.mLayers[LayerShine]->SetAlpha(rChip.mFocusLevel * 0.7f);
}

bool NebulaSettingsScreen::getWindow(NebulaScreenshotToast::Box* pBox) const {
    if (!mBuilt || mOpen <= 0.0f || mClosing) {
        return false;
    }
    const Ui::Size& rSize = (mHome ? mQuestionPanel : mPanel)->mSize;
    const f32 middle = mHeight * 0.5f;
    *pBox = NebulaScreenshotToast::Box{-rSize.width * 0.5f * mZoom, (middle - rSize.height * 0.5f) * mZoom, rSize.width * 0.5f * mZoom,
                                       (middle + rSize.height * 0.5f) * mZoom};
    return true;
}

s32 NebulaSettingsScreen::getButtons(NebulaScreenshotToast::Box* pBoxes, s32 most) const {
    s32 num = 0;
    const auto add = [&](const Button& rButton) {
        const Chip& rChip = rButton.mChip;
        if (num < most && rChip.mRoot->IsVisible()) {
            pBoxes[num++] = NebulaScreenshotToast::buttonBox(rChip.mX, rChip.mRoot->mTranslate.y, rChip.mWidth, rChip.mHeight, mHeight, mZoom);
        }
    };
    if (!mHome && mPage->IsVisible()) {
        for (s32 i = 0; i < FooterNum; i++) {
            add(mFooter[i]);
        }
    }
    for (s32 i = 0; i < mChoiceCount && mQuestion->IsVisible(); i++) {
        add(mChoices[i]);
    }
    return num;
}

// A row's own button `width` x `height` centred on (x, y): a box with the rows' corners over its darker edge (a knob:
// round). Focused, it grows a little, its face whitens and its ring darkens; unavailable, it is grey.
void NebulaSettingsScreen::placeRowBox(RowChip& rPooled, f32 x, f32 y, f32 width, f32 height, f32 radius, bool focused, bool off) {
    Chip& rChip = rPooled.mChip;
    rChip.mFocusLevel += ((focused ? 1.0f : 0.0f) - rChip.mFocusLevel) * 0.35f;
    rChip.mX = x;
    rChip.mWidth = width;
    rChip.mHeight = height;
    const f32 grow = 1.0f + (NebulaSettingsLayout::cFocusGrow - 1.0f) * rChip.mFocusLevel;
    rChip.mRoot->mTranslate = Vec3f(x, y + cEdgeDrop * 0.5f, 0.0f);
    rChip.mRoot->mScale = Vec2f(grow, grow);
    shape(rPooled.mEdge, 0.0f, -cEdgeDrop, width, height, radius);
    shape(rPooled.mFace, 0.0f, 0.0f, width, height, radius);
    rPooled.mEdge->SetVisible(!off);
    paint(rPooled.mFace, off ? cRowButtonOff : mix(cRowButtonFill, cRowButtonLit, rChip.mFocusLevel),
          off ? cFrameRing : mix(cRowButtonRing, ink().mHighlightRing, rChip.mFocusLevel));
}

// A button's art for `width`, its key and word centred together on it; it grows and shines under the pointer.
void NebulaSettingsScreen::placeButton(Button& rButton, f32 x, f32 y, f32 width) {
    Chip& rChip = rButton.mChip;
    placeChip(rChip, x, y, width, cButtonHeight, mHoverButton == &rButton || mFocusButton == &rButton);
    // Its word a little smaller when a language runs longer than the button's middle (its rounded ends stay clear).
    const f32 key = rButton.mKey.mWidth;
    const f32 gap = key > 0.0f ? cKeyGap : 0.0f;
    const f32 wordRoom = width - cButtonHeight - key - gap;
    const f32 word = rButton.mWordWidth;
    const f32 squeeze = scaleOf(word, wordRoom);
    const f32 total = key + gap + word * squeeze;
    placeKeyCap(rButton.mKey, -total * 0.5f, 0.0f);
    rChip.mText->mScale = uniform(squeeze);
    rChip.mText->mTranslate = Vec3f(total * 0.5f - word * squeeze * 0.5f, textCentre(0.0f, cButtonSize), 0.0f);
}

void NebulaSettingsScreen::showMods(bool shown) {
    for (s32 i = 0; i < 2; i++) {
        mModPanels[i]->SetVisible(shown);
        mModTitles[i]->SetVisible(shown);
        mModEmpty[i]->SetVisible(shown);
    }
    mModNotice->SetVisible(false);  // placeMods shows it when the page has one
    for (s32 i = 0; i < mModButtonsMade; i++) {
        mModButtons[i].mRoot->SetVisible(shown && i < mModButtonCount);
    }
    mDropLine->SetVisible(false);
}

f32 NebulaSettingsScreen::modButtonWidth(s32 perRow) const {
    return perRow > 0 ? (mRight - mLeft - cModButtonsGap * (perRow - 1)) / perRow : 0.0f;
}

f32 NebulaSettingsScreen::modButtonY(s32 i) const {
    return mModButtonsY - (mModButtonsPerRow > 0 ? i / mModButtonsPerRow : 0) * (cButtonHeight + cModButtonsGap);
}

// The MODS page as the launcher's Mods tab: the mods off on the left and on on the right in their frames under their
// titles, each list scrolled to the selection, the mod picked up or dragged lifted from its place (a line where it
// would land), and the buttons under the lists sharing the window's width.
void NebulaSettingsScreen::placeMods(const NebulaSettingsView& rView) {
    mModWidth = (mRight - mLeft - cModsGap) * 0.5f;
    mModLeft[0] = mLeft;
    mModLeft[1] = mRight - mModWidth;
    // A line over both lists that is in neither (a safe start's notice): across the window in lines that fit, the lists
    // under it.
    bool notice = false;
    for (s32 i = 0; i < static_cast< s32 >(rView.total_rows) && !notice; i++) {
        notice = (rView.rows[i].flags & NEBULA_SETTINGS_ROW_HEADING) != 0 && modList(rView.rows[i]) < 0;
    }
    f32 noticeRoom = 0.0f;
    mModNotice->SetVisible(notice && mModNoticeText.c_str()[0] != 0);
    if (mModNotice->IsVisible()) {
        const f32 limit = mRight - mLeft - 8.0f;
        if (limit != mModNoticeLimit) {
            f32 width = 0.0f;
            f32 height = 0.0f;
            breakLines(mModNotice, mModNoticeText.c_str(), limit, &width, &height);
            mModNoticeLimit = limit;
            mModNoticeInk = height - (cCapTop + 1.0f - cBaseline) * cHeadingSize;
        }
        mModNotice->mTranslate = Vec3f(mLeft + 4.0f, textCentre(mListTop - mModNoticeInk * 0.5f, cHeadingSize), 0.0f);
        noticeRoom = mModNoticeInk + cHeadingSize;
    }
    const f32 titleY = mListTop - noticeRoom - cHeadingSize * 0.5f;
    const f32 frameTop = mListTop - noticeRoom - cHeadingSize - 8.0f;

    // Each row's list and place (in the whole list); the selection's.
    mModCounts[0] = static_cast< s32 >(rView.mod_list_count[0]);
    mModCounts[1] = static_cast< s32 >(rView.mod_list_count[1]);
    s32 seen[2] = {0, 0};
    mModButtonsRow = -1;
    s32 selectedList = -1;
    s32 selectedPlace = 0;
    bool held = false;
    for (s32 i = 0; i < static_cast< s32 >(rView.total_rows); i++) {
        const NebulaSettingsRow& rData = rView.rows[i];
        const s32 row = i;
        mItemList[i] = (rData.flags & NEBULA_SETTINGS_ROW_HEADING) != 0 ? -1 : modList(rData);
        if (hasButtons(&rData)) {
            mModButtonsRow = row;
        }
        if (mItemList[i] < 0) {
            mRows[i].mRoot->SetVisible(false);
            continue;
        }
        mItemPlace[i] = seen[mItemList[i]]++;
        if (row == static_cast< s32 >(rView.selected)) {
            selectedList = mItemList[i];
            selectedPlace = mItemPlace[i];
            held = (rData.flags & NEBULA_SETTINGS_ROW_HELD) != 0;
        }
    }

    // The buttons under the lists: their words, and their rows. One row shares the window's width; when a word would
    // be narrowed past the narrowest a text is drawn, two rows (the first holds the odd one).
    const Row* pButtons = mModButtonsRow >= 0 ? &mRows[mModButtonsRow] : nullptr;
    mModButtonCount = pButtons != nullptr ? pButtons->mButtonCount : 0;
    if (!addModButtons(mModButtonCount) && mModButtonCount > mModButtonsMade) {
        mModButtonCount = mModButtonsMade;
    }
    if (pButtons != nullptr && pButtons->mButtonsVersion != mModButtonsVersion) {
        mModButtonsVersion = pButtons->mButtonsVersion;
        for (s32 i = 0; i < mModButtonCount; i++) {
            f32 height = 0.0f;
            setText(mModButtons[i].mText, pButtons->mButtons[i].mWord.mItems);
            measure(mModButtons[i].mText, 4000.0f, &mModButtons[i].mText->mSize.width, &height);
        }
    }
    // As few lines as let every word be drawn no narrower than the narrowest a text is drawn (the mods' own buttons and
    // the profile's share the row); the last line the shorter. As many as that takes: a page whose buttons do not fit
    // under the lists scrolls (NebulaModsPage). At the narrowest window three lines narrowed "Exportar como paquete de
    // mods" past it (the fit test, P-162).
    mModButtonsPerRow = mModButtonCount;
    for (s32 lines = 1; lines <= mModButtonCount && mModButtonCount > 0; lines++) {
        const s32 perRow = (mModButtonCount + lines - 1) / lines;
        bool fits = true;
        for (s32 i = 0; i < mModButtonCount && fits; i++) {
            fits = mModButtons[i].mText->mSize.width * cOneLine <= modButtonWidth(perRow) - 20.0f;
        }
        mModButtonsPerRow = perRow;
        if (fits) {
            break;
        }
    }
    const s32 buttonRows = mModButtonsPerRow > 0 ? (mModButtonCount + mModButtonsPerRow - 1) / mModButtonsPerRow : 1;
    // The lists' frame over the buttons. When they do not fit with two mods in sight (a large text size), the page
    // scrolls (MODQA-071): the lists fill the room, the buttons under them; the keys bring the focused button's row
    // into the room and a mod's selection the lists; the wheel or a swipe off the lists moves it.
    const f32 buttonsHeight = buttonRows * cButtonHeight + (buttonRows - 1) * cModButtonsGap;
    const NebulaModsPage::Layout page =
        NebulaModsPage::layout(mListTop - mListBottom, mListTop - frameTop, buttonsHeight, mRowHeight * 2.0f + 10.0f, 10.0f);
    mModPageMax = page.over;
    if (page.over > 0.0f && !mPointerMode && !mModPageSwipe) {
        if (pButtons != nullptr && mModButtonsRow == static_cast< s32 >(rView.selected)) {
            const s32 line = mModButtonsPerRow > 0 ? static_cast< s32 >(rView.selected_button) / mModButtonsPerRow : 0;
            const f32 lineTop = frameTop - page.frame - 10.0f - line * (cButtonHeight + cModButtonsGap);
            mModPageTarget = NebulaModsPage::showRow(mModPageTarget, lineTop, cButtonHeight, mListTop, mListBottom, page.over);
        } else if (selectedList >= 0) {
            mModPageTarget = 0.0f;
        }
    }
    mModPageTarget = clamp(mModPageTarget, 0.0f, page.over);
    mModPageShift = mFrame <= 1 || mModPageSwipeLive ? mModPageTarget : mModPageShift + (mModPageTarget - mModPageShift) * 0.35f;
    const f32 shift = mModPageShift;
    const f32 boxTop = frameTop + shift;
    const f32 frameBottom = boxTop - page.frame;
    mModButtonsY = frameBottom - 10.0f - cButtonHeight * 0.5f;
    mModItemsTop = boxTop - 5.0f;
    mModItemsBottom = frameBottom + 5.0f;
    // The mods are cut to their frame where it is in the room, never drawn over the tabs or the footer.
    mClipTop = mModItemsTop < mListTop ? mModItemsTop : mListTop;
    mClipBottom = mModItemsBottom > mListBottom ? mModItemsBottom : mListBottom;
    if (shift > 0.5f) {
        mModNotice->SetVisible(false);  // a safe start's notice is at the page's top, scrolled away
    }
    const f32 inner = mModItemsTop - mModItemsBottom;

    // Each list scrolled to keep the selection in sight: when the keys move it, a row of room past it, or as much of
    // one as the list's height has beside the selection (a list lower than three rows).
    const f32 spare = (inner - mRowHeight) * 0.5f;
    for (s32 l = 0; l < 2; l++) {
        const f32 content = mModCounts[l] * mRowHeight;
        const f32 maxScroll = content > inner ? content - inner : 0.0f;
        f32 target = mModScroll[l];
        if (mModFree[l] && !mPointerMode) {
            mModFree[l] = false;  // the keys moved the selection: it is kept in sight again
        }
        if (mModFree[l]) {
            mModFreeScroll[l] = clamp(mModFreeScroll[l], 0.0f, maxScroll);
            target = mModFreeScroll[l];
        } else if (l == selectedList && !mDragging) {
            const f32 top = selectedPlace * mRowHeight;
            const f32 room = mPointerMode || spare <= 0.0f ? 0.0f : spare < mRowHeight ? spare : mRowHeight;
            target = top - room < target ? top - room : target;
            target = top + mRowHeight + room > target + inner ? top + mRowHeight + room - inner : target;
        }
        target = clamp(target, 0.0f, maxScroll);
        mModMaxScroll[l] = maxScroll;
        // Under a finger or gliding, the list is where it is taken to; otherwise it eases there.
        const bool taken = mModFree[l] && ((mModSwipeList == l && mModSwipeLive) || mModGlide[l] != 0.0f || mModBars[l].mDrag);
        mModScroll[l] = mFrame <= 1 || taken ? target : mModScroll[l] + (target - mModScroll[l]) * 0.35f;
    }

    // The mods in their lists; the dragged one under the pointer.
    f32 highlightX = 0.0f;
    f32 highlightY = 0.0f;
    for (s32 i = 0; i < static_cast< s32 >(rView.total_rows); i++) {
        if (mItemList[i] < 0) {
            continue;
        }
        Row& rRow = mRows[i];
        const s32 row = i;
        const s32 list = mItemList[i];
        f32 x = mModLeft[list];
        f32 y = mModItemsTop - mItemPlace[i] * mRowHeight - mRowHeight * 0.5f + mModScroll[list];
        const bool dragged = mDragging && row == mDragRow;
        bool settling = false;
        if (mSettleFrames > 0) {
            const char* pLabel = rView.rows[i].label;
            s32 c = 0;
            while (pLabel[c] != '\0' && pLabel[c] == mSettleLabel[c]) {
                c++;
            }
            if (pLabel[c] == mSettleLabel[c]) {
                settling = list != mSettleList || mItemPlace[i] != mSettlePlace;
                if (!settling) {
                    mSettleFrames = 0;  // the view has it where it landed
                }
            }
        }
        if (settling) {
            x = mModLeft[mSettleList];
            y = mModItemsTop - mSettlePlace * mRowHeight - mRowHeight * 0.5f + mModScroll[mSettleList];
        } else if (dragged) {
            x += mPointerX - mDragFromX;
            y = mPointerY;
        } else if (held && row == static_cast< s32 >(rView.selected)) {
            y += 2.0f;  // picked up
        }
        rRow.mRoot->mTranslate = Vec3f(x, y, 0.0f);
        const bool inView = dragged || (y < mModItemsTop + mRowHeight && y > mModItemsBottom - mRowHeight);
        rRow.mRoot->SetVisible(inView);
        if (row == static_cast< s32 >(rView.selected)) {
            highlightX = x + mModWidth * 0.5f;
            highlightY = y;
        }
        if (!inView) {
            continue;  // out of sight: nothing of it is laid out until it scrolls in
        }
        placeLine(rRow.mLabel, rRow.mLabelLine, 16.0f, 0.0f, mModWidth - 36.0f, mRowHeight - cRowGap);
        shape(rRow.mMark, 9.0f, 0.0f, cMarkWidth, mRowHeight - 14.0f, cMarkWidth * 0.5f);
        rRow.mValue->SetVisible(false);
        rRow.mFrame->SetVisible(false);
        rRow.mRule->SetVisible(false);
        rRow.mSliderTrack->SetVisible(false);
        rRow.mSliderFill->SetVisible(false);
    }

    // A few frames on from the drop, the dropped mod is drawn as the view has it whatever it holds.
    if (mSettleFrames > 0) {
        mSettleFrames--;
    }

    // The selection's highlight; a mod picked up or dragged rides a little higher, ringed in the game's blue.
    const bool lifted = held || mDragging;
    mHighlightY = mFrame <= 1 || mDragging ? highlightY : mHighlightY + (highlightY - mHighlightY) * 0.45f;
    paint(mHighlight, cHighlightFill, lifted ? ink().mAccent : ink().mHighlightRing);
    shape(mHighlight, highlightX, mHighlightY, mModWidth - 8.0f, mRowHeight - 2.0f, 9.0f);
    mHighlight->SetVisible(selectedList >= 0 && mQuestionShown < 0);
    for (s32 i = 0; i < static_cast< s32 >(rView.total_rows); i++) {
        if (mItemList[i] >= 0 && mRows[i].mRoot->IsVisible()) {
            // A mod with errors in red (MODQA-051), the one picked up in the accent.
            const u32 color = lifted && i == static_cast< s32 >(rView.selected)              ? ink().mAccent
                              : (rView.rows[i].flags & NEBULA_SETTINGS_ROW_SHARED) != 0 ? ink().mWarning
                                                                                          : ink().mText;
            setTextColor(mRows[i].mLabel, color, color);
        }
    }

    // The lists' frames and titles, and what an empty one says.
    // Of a page that scrolls, what is in the room: the frames cut to it, the titles while they are in it.
    const f32 seenTop = boxTop < mListTop ? boxTop : mListTop;
    const f32 seenBottom = frameBottom > mListBottom ? frameBottom : mListBottom;
    const bool frameSeen = seenTop - seenBottom > 24.0f;
    const bool titleSeen = titleY + shift + cHeadingSize * 0.5f <= mListTop + 1.0f;
    for (s32 l = 0; l < 2; l++) {
        mModPanels[l]->SetVisible(frameSeen);
        shape(mModPanels[l], mModLeft[l] + mModWidth * 0.5f, (seenTop + seenBottom) * 0.5f, mModWidth, seenTop - seenBottom, 12.0f);
        const f32 titleRoom = mModWidth - 8.0f;
        const f32 titleWidth = mModTitleWidths[l];
        mModTitles[l]->SetVisible(titleSeen);
        mModTitles[l]->mScale = uniform(scaleOf(titleWidth, titleRoom));
        mModTitles[l]->mTranslate = Vec3f(mModLeft[l] + 4.0f, textCentre(titleY + shift, cHeadingSize), 0.0f);
        const bool none = l == 1 && mModCounts[0] == 0 && mModCounts[1] == 0 && frameSeen;
        mModEmpty[l]->SetVisible(none);
        if (none) {
            MR::Text16 text;
            f32 width = 0.0f;
            f32 height = 0.0f;
            getText(text, "SettingsModsNone");
            setText(mModEmpty[l], text.c_str());
            measure(mModEmpty[l], mModWidth - 24.0f, &width, &height);
            mModEmpty[l]->mTranslate =
                Vec3f(mModLeft[l] + mModWidth * 0.5f, textCentre((seenTop + seenBottom) * 0.5f, cFooterSize), 0.0f);
        }
    }

    // Where a dragged mod would land.
    mDropLine->SetVisible(mDragging && mDropList >= 0);
    if (mDragging && mDropList >= 0) {
        const f32 lineY = mModItemsTop - mDropPlace * mRowHeight + mModScroll[mDropList];
        shape(mDropLine, mModLeft[mDropList] + mModWidth * 0.5f, lineY, mModWidth - 16.0f, 3.0f, 1.5f);
    }

    // The buttons in their rows, each row's width shared, words narrowed to fit; a shorter last row centred.
    const f32 width = modButtonWidth(mModButtonsPerRow);
    for (s32 i = 0; i < mModButtonsMade; i++) {
        Chip& rChip = mModButtons[i];
        const f32 buttonY = modButtonY(i);
        const bool inRoom = buttonY + cButtonHeight * 0.5f <= mListTop + 1.0f && buttonY - cButtonHeight * 0.5f >= mListBottom - 1.0f;
        rChip.mRoot->SetVisible(i < mModButtonCount && inRoom);
        if (i >= mModButtonCount || !inRoom) {
            continue;
        }
        const bool focused = (mModButtonsRow == static_cast< s32 >(rView.selected) && i == static_cast< s32 >(rView.selected_button) &&
                              !mPointerMode) ||
                             i == mHoverModButton;
        const bool off = pButtons->mButtons[i].mOff;
        const s32 row = i / mModButtonsPerRow;
        const s32 inRow = row == buttonRows - 1 ? mModButtonCount - row * mModButtonsPerRow : mModButtonsPerRow;
        const f32 x = mLeft + (mModButtonsPerRow - inRow) * (width + cModButtonsGap) * 0.5f + width * 0.5f +
                      (i - row * mModButtonsPerRow) * (width + cModButtonsGap);
        placeChip(rChip, x, modButtonY(i), width, cButtonHeight, focused);
        setTextColor(rChip.mText, off ? ink().mButtonOffText : ink().mButtonText, off ? ink().mButtonOffText : ink().mButtonText);
        const f32 word = rChip.mText->mSize.width;
        const f32 room = width - 20.0f;
        rChip.mText->mScale = uniform(scaleOf(word, room));
        rChip.mText->mTranslate = Vec3f(0.0f, textCentre(0.0f, cButtonSize), 0.0f);
    }

    // No row's own buttons here; the scroll bars only where something scrolls.
    for (s32 i = 0; i < mRowChipCount; i++) {
        mRowChips[i].mRow = -1;
        mRowChips[i].mChip.mRoot->SetVisible(false);
    }
    placeBar(mBar, mRight + 11.0f, mListTop, mListBottom, page.over, shift);
    for (s32 l = 0; l < 2; l++) {
        placeBar(mModBars[l], mModLeft[l] + mModWidth - 8.0f, mClipTop - 2.0f, mClipBottom + 2.0f, frameSeen ? mModMaxScroll[l] : 0.0f, mModScroll[l]);
    }
}

// Whether the pool's button still shows what it showed: its row in sight with that button (a setting's arrows, a
// slider's knob, a row's own button).
bool NebulaSettingsScreen::rowChipWanted(const NebulaSettingsView& rView, const RowChip& rPooled) const {
    if (rPooled.mRow < 0 || rPooled.mRow >= static_cast< s32 >(rView.total_rows)) {
        return false;
    }
    const Row& rRow = mRows[rPooled.mRow];
    if (!rRow.mRoot->IsVisible()) {
        return false;
    }
    if (rPooled.mButton == ChipLess || rPooled.mButton == ChipMore) {
        return rRow.mArrows;
    }
    if (rPooled.mButton == ChipKnob) {
        return rRow.mSliderRight > rRow.mSliderLeft;
    }
    const NebulaSettingsRow& rData = rView.rows[rPooled.mRow];
    const bool card = (rData.flags & NEBULA_SETTINGS_ROW_CARD) != 0;
    if (rPooled.mButton == ChipSwatch) {
        const bool face = rData.mii != nullptr && rData.mii[0] != 0;
        return (card || (rData.flags & NEBULA_SETTINGS_ROW_SWATCH) != 0 || face || rData.thumb != nullptr) && rRow.mButtonCount > 0;
    }
    // A card's only button shown is the chosen one's mark.
    if (card && (rData.flags & NEBULA_SETTINGS_ROW_CHOSEN) == 0) {
        return false;
    }
    return rPooled.mButton >= 0 && rPooled.mButton < rRow.mButtonCount;
}

// The pool's button for row `row`'s `button` (ChipLess... for a setting's own): the one that showed it the frame before,
// so it moves with its row; else a free one, new to the frame interpolation (it is never drawn moving from the row or
// the button it showed before). Its word set when it was another's or its words changed.
RowChip* NebulaSettingsScreen::useRowChip(s32 row, s32 button, u32 version, const char16_t* pWord) {
    s32 index = -1;
    s32 free = -1;
    for (s32 i = 0; i < mRowChipCount; i++) {
        const RowChip& rKept = mRowChips[i];
        if (rKept.mRow == row && rKept.mButton == button) {
            index = i;
            break;
        }
        if (free < 0 && rKept.mRow < 0) {
            free = i;
        }
    }
    if (index < 0) {
        if (free < 0 && addRowChip()) {
            free = mRowChipCount - 1;
        }
        // None free and none more to make (P-217): no button, never one another button shows.
        if (free < 0) {
            return nullptr;
        }
        index = free;
        mRowChips[index].mChip.mRoot->RenewDrawIdentity();
        mRowChips[index].mRow = -1;
    }
    RowChip& rPooled = mRowChips[index];
    Chip& rChip = rPooled.mChip;
    if (rPooled.mRow != row || rPooled.mButton != button || rPooled.mVersion != version) {
        rPooled.mRow = row;
        rPooled.mButton = button;
        rPooled.mVersion = version;
        rChip.mFocusLevel = 0.0f;
        const bool arrow = button == ChipLess || button == ChipMore;
        setTextStyle(rChip.mText, arrow ? cArrowSize : cRowButtonSize, arrow ? ink().mAccent : ink().mButtonText, arrow ? ink().mAccent : ink().mButtonText, 4);
        setText(rChip.mText, pWord);
        rChip.mText->mScale = uniform(1.0f);
        rChip.mText->mRotate.z = button == ChipLess ? 90.0f : button == ChipMore ? -90.0f : 0.0f;
        f32 height = 0.0f;
        measure(rChip.mText, 4000.0f, &rChip.mText->mSize.width, &height);
        if (!arrow || !inkOffset(rChip.mText, &rPooled.mInkX, &rPooled.mInkY)) {
            rPooled.mInkX = 0.0f;
            rPooled.mInkY = 0.0f;
        }
    }
    rChip.mRoot->SetVisible(true);
    if (mRowChips[index].mThumb != nullptr) {
        mRowChips[index].mThumb->SetVisible(false);
    }
    if (mRowChips[index].mOver != nullptr) {
        mRowChips[index].mOver->SetVisible(false);
    }
    return &rPooled;
}

// The rows' own buttons on the rows in sight, each kept by the pool's button that showed it before: a row of buttons
// right to left from the row's end, a setting's arrows, a slider's knob. Focused: the selected row's selected button,
// what is under the pointer, what it holds.
void NebulaSettingsScreen::placeRowButtons(const NebulaSettingsView& rView) {
    const bool asking = mQuestionShown >= 0;
    // What no row in sight shows any more is free for the rows that came into sight.
    for (s32 k = 0; k < mRowChipCount; k++) {
        mRowChips[k].mChip.mRoot->mpMove = nullptr;
        if (!rowChipWanted(rView, mRowChips[k])) {
            mRowChips[k].mRow = -1;
            mRowChips[k].mChip.mRoot->SetVisible(false);
        }
    }
    for (s32 i = 0; i < static_cast< s32 >(rView.total_rows); i++) {
        Row& rRow = mRows[i];
        const f32 y = rRow.mRoot->mTranslate.y;
        if (!rRow.mRoot->IsVisible()) {
            continue;
        }
        const s32 row = i;
        const NebulaSettingsRow& rData = rView.rows[i];
        if ((rData.flags & NEBULA_SETTINGS_ROW_CARD) != 0) {
            placeCard(rView, i);
            continue;
        }
        for (s32 a = 0; a < 2 && rRow.mArrows; a++) {
            // The ▲ turned to point back or on, its ink centred on the button whatever the glyph's own margins: turned
            // a quarter (90 back, -90 on), its ink's offset turns with it.
            const s32 button = a == 0 ? ChipLess : ChipMore;
            RowChip* pPooled = useRowChip(i, button, 0, u"\u25B2");
            if (pPooled == nullptr) {
                continue;
            }
            RowChip& rPooled = *pPooled;
            const s32 direction = a == 0 ? -1 : 1;
            const bool focused = !asking && ((row == mHoverRow && mHoverArrow == direction) ||
                                             (row == static_cast< s32 >(rView.selected) && mHeldArrow == direction));
            placeRowBox(rPooled, rRow.mArrowX[a], y, cArrowWidth, mRowButton, cRowButtonRadius, focused, false);
            const f32 dx = rPooled.mInkX;
            const f32 dy = cCapLift * cArrowSize + rPooled.mInkY;
            const f32 turn = a == 0 ? 1.0f : -1.0f;
            rPooled.mChip.mText->mTranslate = Vec3f(turn * dy, -turn * dx, 0.0f);
        }
        RowChip* pKnob = rRow.mSliderRight > rRow.mSliderLeft ? useRowChip(i, ChipKnob, 0, u"") : nullptr;
        if (pKnob != nullptr) {
            RowChip& rPooled = *pKnob;
            const f32 at = static_cast< f32 >(rData.slider_at) / static_cast< f32 >(rData.slider_steps > 0 ? rData.slider_steps : 1);
            const bool focused = !asking && (row == mSliderRow || (row == mHoverRow && mHoverSlider));
            placeRowBox(rPooled, rRow.mSliderLeft + (rRow.mSliderRight - rRow.mSliderLeft) * at, y, mKnob, mKnob, mKnob * 0.5f,
                        focused, false);
            // The knob being dragged follows the pointer or the finger at the picture's moment (P-163), on its track.
            if (row == mSliderRow && mHeld &&
                dragMove(&mKnobMove, NEBULA_MOVE_ACROSS, rRow.mSliderLeft + (rRow.mSliderRight - rRow.mSliderLeft) * at,
                         rRow.mSliderLeft, rRow.mSliderRight)) {
                rPooled.mChip.mRoot->mpMove = &mKnobMove;
            }
        }
        // A key's button stays lit while it waits for the next key, wherever the pointer is.
        const bool key = NebulaRowButtons::isKey((rData.flags & NEBULA_SETTINGS_ROW_BINDING) != 0, rView.page == rView.controls_page);
        const bool waits = key && row == static_cast< s32 >(rView.selected) && rView.status == NEBULA_SETTINGS_STATUS_CAPTURE_KEY;
        f32 x = mRight - cRowCardInset;
        for (s32 b = rRow.mButtonCount - 1; b >= 0; b--) {
            RowChip* pButton = useRowChip(i, b, rRow.mButtonsVersion, rRow.mButtons[b].mWord.mItems);
            if (pButton == nullptr) {
                rRow.mButtons[b].mWidth = 0.0f;  // not shown, not under the pointer
                continue;
            }
            RowChip& rPooled = *pButton;
            Chip& rChip = rPooled.mChip;
            const f32 width = NebulaRowButtons::width(rChip.mText->mSize.width);
            x -= width * 0.5f;
            rRow.mButtons[b].mX = x;
            rRow.mButtons[b].mWidth = width;
            const bool focused = (row == static_cast< s32 >(rView.selected) && b == static_cast< s32 >(rView.selected_button) &&
                                  !mPointerMode) ||
                                 (row == mHoverRow && b == mHoverRowButton) || waits;
            const bool off = rRow.mButtons[b].mOff;
            placeRowBox(rPooled, x, y, width, mRowButton, cRowButtonRadius, focused && !off, off);
            if (key) {
                rChip.mRoot->mTranslate.x -= NebulaRowButtons::stepBack(width, rChip.mRoot->mScale.x);
            }
            setTextColor(rChip.mText, off ? ink().mButtonOffText : ink().mButtonText, off ? ink().mButtonOffText : ink().mButtonText);
            rChip.mText->mTranslate = Vec3f(0.0f, textCentre(0.0f, cRowButtonSize), 0.0f);
            x -= width * 0.5f + cRowButtonGap;
        }
        // A colour's button has the colour beside it (its value, "#RRGGBB" or "#RRGGBBAA").
        RowChip* pSwatch = (rData.flags & NEBULA_SETTINGS_ROW_SWATCH) != 0 && rRow.mButtonCount > 0 && rData.value != nullptr
                               ? useRowChip(i, ChipSwatch, 0, u"")
                               : nullptr;
        if (pSwatch != nullptr) {
            nebula_color::Pick pick;
            (void)nebula_color::read_text(pick, rData.value[0] == '-' ? rData.value + 1 : rData.value);
            f32 rgb[3];
            nebula_color::rgb_of(pick.h, pick.s, pick.v, rgb);
            const u32 color = NEBULA_RGBA(nebula_color::byte_of(rgb[0]), nebula_color::byte_of(rgb[1]), nebula_color::byte_of(rgb[2]),
                                          nebula_color::byte_of(pick.a));
            placeRowBox(*pSwatch, x - mRowButton * 0.5f, y, mRowButton, mRowButton, cRowButtonRadius, false, false);
            paint(pSwatch->mFace, color, cFrameRing);
            pSwatch->mEdge->SetVisible(false);
        }
        // A Mii's face beside its button, on the same kind of box as a colour.
        // A card: its picture there, larger, and over its head the Mii's face.
        const bool face = rData.mii != nullptr && rData.mii[0] != 0;
        RowChip* pFace = face && rRow.mButtonCount > 0 ? useRowChip(i, ChipSwatch, 0, u"") : nullptr;
        if (pFace != nullptr) {
            const f32 side = mRowHeight - 4.0f;
            placeRowBox(*pFace, x - side * 0.5f, y, side, side, cRowButtonRadius, false, false);
            paint(pFace->mFace, cRowButtonOff, cFrameRing);
            pFace->mEdge->SetVisible(false);
            placeThumb(*pFace, NebulaMiiIcons::find(rData.mii), side);
        }
    }
}

// A card: its picture whole inside its place, the chosen one's mark over it, and over the picture's head the Mii's face.
// The row's frame and label are placeRows'.
void NebulaSettingsScreen::placeCard(const NebulaSettingsView& rView, s32 row) {
    Row& rRow = mRows[row];
    const NebulaSettingsRow& rData = rView.rows[row];
    const bool chosen = (rData.flags & NEBULA_SETTINGS_ROW_CHOSEN) != 0;
    const bool shut = (rData.flags & NEBULA_SETTINGS_ROW_OFF) != 0;
    const f32 x = rRow.mRoot->mTranslate.x;
    const f32 top = rRow.mRoot->mTranslate.y + (mGrid.line - NebulaCardGrid::cGap) * 0.5f;
    const f32 wide = mGrid.width - NebulaCardGrid::cPad * 2.0f;
    const f32 high = mGrid.picture;
    const f32 middle = top - NebulaCardGrid::cPad - high * 0.5f;
    for (s32 b = 0; b < rRow.mButtonCount; b++) {
        rRow.mButtons[b].mWidth = 0.0f;  // a click anywhere on the card presses it
    }
    // The mark's button taken from the pool first: taking one may move the pool.
    const bool marked = chosen && rRow.mButtonCount > 0;
    if (marked) {
        (void)useRowChip(row, 0, rRow.mButtonsVersion, rRow.mButtons[0].mWord.mItems);
    }
    // Without a picture (not read yet, or none to read) its place shows a question mark.
    const bool pictured = rData.thumb != nullptr;
    RowChip* pFace = useRowChip(row, ChipSwatch, pictured ? 0 : 1, pictured ? u"" : u"?");
    if (pFace == nullptr) {
        return;
    }
    placeRowBox(*pFace, x, middle, wide, high, cRowButtonRadius, false, false);
    paint(pFace->mFace, cRowButtonOff, chosen ? ink().mHighlightRing : cFrameRing);
    pFace->mEdge->SetVisible(false);
    pFace->mChip.mText->mTranslate = Vec3f(0.0f, textCentre(0.0f, cRowButtonSize), 0.0f);
    setTextColor(pFace->mChip.mText, ink().mDisabled, ink().mDisabled);
    const f32 innerWide = wide - cRowGap;
    const f32 innerHigh = high - cRowGap;
    if (pictured && rData.thumb_width > 0 && rData.thumb_height > 0) {
        const f32 across = innerWide / rData.thumb_width;
        const f32 down = innerHigh / rData.thumb_height;
        const f32 fit = across < down ? across : down;
        placePicture(*pFace, pFace->mThumb, pFace->mThumbMap,
                     cardRecord(rData.thumb, rData.thumb_width, rData.thumb_height, cRowButtonRadius / fit), rData.thumb_width,
                     rData.thumb_height, innerWide, innerHigh, 0.0f);
    }
    const GameTexture* pMii = rData.mii != nullptr && rData.mii[0] != 0 ? NebulaMiiIcons::find(rData.mii) : nullptr;
    const f32 side = innerWide < innerHigh ? innerWide : innerHigh;
    placePicture(*pFace, pFace->mOver, pFace->mOverMap, pMii != nullptr ? pMii->image() : nullptr, NebulaMiiIcons::cSide * 2,
                 NebulaMiiIcons::cSide * 2, side * 0.45f, side * 0.45f, side * 0.27f);
    // A shut card's pictures are dimmed with its text, the focus on it or not.
    const f32 lit = shut ? 0.4f : 1.0f;
    if (pFace->mThumb != nullptr) {
        pFace->mThumb->SetAlpha(lit);
    }
    if (pFace->mOver != nullptr) {
        pFace->mOver->SetAlpha(lit);
    }
    // The chosen card's mark: its word on the accent colour, in the picture's upper right corner.
    RowChip* pMark = marked ? useRowChip(row, 0, rRow.mButtonsVersion, rRow.mButtons[0].mWord.mItems) : nullptr;
    if (pMark == nullptr) {
        return;
    }
    const f32 full = pMark->mChip.mText->mSize.width;
    const f32 most = wide - 24.0f;
    const f32 squeeze = full > most ? most / full : 1.0f;
    const f32 width = full * squeeze + 18.0f;
    const f32 height = cRowButtonSize + 9.0f;
    placeRowBox(*pMark, x + wide * 0.5f - width * 0.5f - 4.0f, middle + high * 0.5f - height * 0.5f - 4.0f, width, height,
                height * 0.5f, false, false);
    paint(pMark->mFace, ink().mAccent, 0xFFFFFFFF);
    pMark->mEdge->SetVisible(false);
    pMark->mChip.mText->mScale = uniform(squeeze);
    setTextColor(pMark->mChip.mText, 0xFFFFFFFF, 0xFFFFFFFF);
    pMark->mChip.mText->mTranslate = Vec3f(0.0f, textCentre(0.0f, cRowButtonSize * squeeze), 0.0f);
    // Over the picture, whatever order the pool made the two.
    mList->RemoveChild(pMark->mChip.mRoot);
    mList->AppendChild(pMark->mChip.mRoot);
}

// A card's picture as a texture record; null without memory.
const u8* NebulaSettingsScreen::cardRecord(const u8* pFrom, u32 width, u32 height, f32 corner) {
    for (u32 i = 0; i < 64; i++) {
        if (mCards[i].mFrom == pFrom && __builtin_fabsf(mCards[i].mCorner - corner) < 2.0f) {
            return mCards[i].mRecord;
        }
    }
    // A picture already held with other corners (the window was resized) is made again in its own place.
    u32 slot = 64;
    for (u32 i = 0; i < 64 && slot == 64; i++) {
        if (mCards[i].mFrom == pFrom) {
            slot = i;
        }
    }
    CardRecord& rCard = mCards[slot < 64 ? slot : mCardNext++ % 64];
    const u32 room = NEBULA_TEXTURE_HEADER + width * height * 4;
    if (rCard.mRecord != nullptr) {
        RenderTexture::forget(reinterpret_cast< uintptr_t >(rCard.mRecord), reinterpret_cast< uintptr_t >(rCard.mRecord) + rCard.mRoom);
        NebulaArena::free(rCard.mRecord, NebulaArena::root());
    }
    rCard.mRecord = static_cast< u8* >(NebulaArena::alloc(room, 16, NebulaArena::root()));
    rCard.mRoom = room;
    rCard.mCorner = corner;
    rCard.mFrom = rCard.mRecord != nullptr ? pFrom : nullptr;
    if (rCard.mRecord != nullptr) {
        nebula_texture_init(rCard.mRecord, width, height, 1, NEBULA_TEXTURE_RGBA8, 0);
        memcpy(rCard.mRecord + NEBULA_TEXTURE_HEADER, pFrom, static_cast< size_t >(width) * height * 4);
        // Round corners, as the box behind it has: a texel's alpha by how much of it is inside the corner's circle.
        u8* const pTexels = rCard.mRecord + NEBULA_TEXTURE_HEADER;
        for (u32 y = 0; y < height; y++) {
            const f32 dy = corner - (static_cast< f32 >(y < height - 1 - y ? y : height - 1 - y) + 0.5f);
            for (u32 x = 0; dy > 0.0f && x < width; x++) {
                const f32 dx = corner - (static_cast< f32 >(x < width - 1 - x ? x : width - 1 - x) + 0.5f);
                if (dx > 0.0f) {
                    const f32 inside = clamp(corner + 0.5f - __builtin_sqrtf(dx * dx + dy * dy), 0.0f, 1.0f);
                    u8& rAlpha = pTexels[(y * width + x) * 4 + 3];
                    rAlpha = static_cast< u8 >(static_cast< f32 >(rAlpha) * inside);
                }
            }
        }
        RenderTexture::rewritten(rCard.mRecord, room);
    }
    return rCard.mRecord;
}

// The Mii's face on a row's box; hidden until it is drawn (NebulaMiiIcons draws a few a frame).
void NebulaSettingsScreen::placeThumb(RowChip& rPooled, const GameTexture* pTexture, f32 side) {
    placePicture(rPooled, rPooled.mThumb, rPooled.mThumbMap, pTexture != nullptr ? pTexture->image() : nullptr,
                 NebulaMiiIcons::cSide * 2, NebulaMiiIcons::cSide * 2, side, side, 0.0f);
}

void NebulaSettingsScreen::placePicture(RowChip& rPooled, Picture*& rpPicture, Ui::TexMap& rMap, const u8* pImage, u32 wide,
                                        u32 tall, f32 width, f32 height, f32 up) {
    if (pImage == nullptr || wide == 0 || tall == 0) {
        if (rpPicture != nullptr) {
            rpPicture->SetVisible(false);
        }
        return;
    }
    rMap.SetImage(const_cast< u8* >(pImage));
    rMap.SetSize(wide, tall);
    rMap.SetTexelFormat(Ui::TexMap::TEXEL_RGBA8);
    rMap.SetWrapMode(NEBULA_WRAP_CLAMP, NEBULA_WRAP_CLAMP);
    rMap.SetMipMap(false);
    rMap.SetFilter(NEBULA_FILTER_LINEAR, NEBULA_FILTER_LINEAR);
    rMap.SetLOD(0.0f, 0.0f);
    if (rpPicture == nullptr) {
        rpPicture = makePicture(rPooled.mChip.mRoot, "NsRowFace", &rMap);
        if (rpPicture == nullptr) {
            return;
        }
        rpPicture->mBasePosition = 4;
    } else {
        rpPicture->GetMaterial()->SetTexture(0, rMap);
    }
    // Its shape kept, within the box given.
    const f32 fit = width / wide < height / tall ? width / wide : height / tall;
    rpPicture->mSize = Ui::Size(wide * fit, tall * fit);
    rpPicture->mTranslate = Vec3f(0.0f, up, 0.0f);
    rpPicture->SetVisible(true);
}

// The page's rows, scrolled so that the selection keeps a row of room above and below it (a row the pointer picked is
// under it already, and the list holds still under the pointer), the highlight on the selection, the scroll bar.
void NebulaSettingsScreen::placeRows(const NebulaSettingsView& rView) {
    const bool asking = mQuestionShown >= 0;
    mClipTop = mListTop + 2.0f;
    mClipBottom = mListBottom - 2.0f;
    const f32 listHeight = mListTop - mListBottom;
    // A page of cards is a grid: several on a line, lines as high as a card.
    if (mCardRows) {
        mGrid = NebulaCardGrid::layout(mRight - mLeft, listHeight, mTouchRows);
        const s32 told = mGrid.columns | mGrid.lines << 8;
        if (told != mGridSent) {
            mGridSent = told;
            NebulaHost::settingsInput(NEBULA_SETTINGS_GRID, told);
        }
    } else {
        mGridSent = -1;
    }
    const s32 columns = mCardRows ? mGrid.columns : 1;
    const f32 lineHeight = mCardRows ? mGrid.line : mRowHeight;
    const f32 content = static_cast< f32 >((rView.total_rows + columns - 1) / columns) * lineHeight;
    const f32 maxScroll = content > listHeight ? content - listHeight : 0.0f;
    const f32 selectedTop = static_cast< f32 >(rView.selected / columns) * lineHeight;
    // A row kept on each side of the selection, when the list has room for all three.
    const f32 room = mPointerMode || listHeight < lineHeight * 3.0f ? 0.0f : lineHeight;
    // The list follows a selection that moved, and only one the keys or a controller moved: a row the pointer chose is
    // where the pointer is. The view a pick is sent from still shows the selection before it: no move, nothing followed.
    const bool selectionMoved =
        static_cast< s32 >(rView.selected) != mPlacedSelected || static_cast< s32 >(rView.selected_button) != mPlacedButton;
    mPlacedSelected = static_cast< s32 >(rView.selected);
    mPlacedButton = static_cast< s32 >(rView.selected_button);
    if (!mScrollDrag && selectionMoved && static_cast< s32 >(rView.selected) != mDraggedAt) {
        mDraggedAt = -1;
        if (selectedTop - room < mScrollTarget) {
            mScrollTarget = selectedTop - room;
        }
        if (selectedTop + lineHeight + room > mScrollTarget + listHeight) {
            mScrollTarget = selectedTop + lineHeight + room - listHeight;
        }
    }
    mMaxScroll = maxScroll;
    mScrollTarget = clamp(mScrollTarget, 0.0f, maxScroll);
    // Under the pointer or gliding, the list is where it is taken to; moved by the keys or the wheel, it eases there
    // (with REDUCE MOTION it is there at once).
    mScroll = mFrame <= 1 || mScrollSnap || mScrollDrag || mBar.mDrag || mGlide != 0.0f || PlayOptionsOf::now().mReduceMotion
                  ? mScrollTarget
                  : mScroll + (mScrollTarget - mScroll) * 0.35f;
    mScrollSnap = false;
    // A list the pointer or the finger drags follows it at the picture's moment (P-163): the pointer at `base` puts the
    // list at its top, and the list is held to its ends.
    mList->mpMove = nullptr;
    if (mScrollDrag && mHeld) {
        const f32 base = mPressY - mPressScroll;
        if (dragMove(&mListMove, NEBULA_MOVE_DOWN, base + mScroll, base, base + maxScroll)) {
            mList->mpMove = &mListMove;
        }
    }
    for (s32 i = 0; i < static_cast< s32 >(rView.total_rows); i++) {
        Row& rRow = mRows[i];
        const NebulaSettingsRow& rData = rView.rows[i];
        const bool heading = (rData.flags & NEBULA_SETTINGS_ROW_HEADING) != 0;
        const s32 row = i;
        const f32 y = mListTop - static_cast< f32 >(row / columns) * lineHeight - lineHeight * 0.5f + mScroll;
        const f32 x = mCardRows ? mLeft + static_cast< f32 >(row % columns) * (mGrid.width + NebulaCardGrid::cGap) + mGrid.width * 0.5f
                                : 0.0f;
        rRow.mRoot->mTranslate = Vec3f(x, y, 0.0f);
        const bool inView = mFitAll || (y < mListTop + lineHeight && y > mListBottom - lineHeight);
        rRow.mRoot->SetVisible(inView);
        if (!inView) {
            continue;  // out of sight: nothing of it is laid out until it scrolls in
        }
        const f32 labelX = mLeft + (rRow.mIndented ? 30.0f : heading ? 2.0f : 16.0f);
        const f32 high = mRowHeight - cRowGap;  // a text's, on two lines
        rRow.mArrows = false;
        rRow.mSliderLeft = 0.0f;
        rRow.mSliderRight = 0.0f;
        rRow.mSliderTrack->SetVisible(false);
        rRow.mSliderFill->SetVisible(false);
        if (mCardRows) {
            // A card: its box, the selected one ringed, and its label centred under the picture's place.
            const bool chosenBox = row == static_cast< s32 >(rView.selected) && !asking;
            const u32 face = chosenBox ? cHighlightFill : cFrameFill;
            paint(rRow.mFrame, face, chosenBox ? ink().mHighlightRing : face);
            const f32 tall = lineHeight - NebulaCardGrid::cGap;
            shape(rRow.mFrame, 0.0f, 0.0f, mGrid.width, tall, cRowCardRadius);
            placeLine(rRow.mLabel, rRow.mLabelLine, 0.0f, -tall * 0.5f + NebulaCardGrid::cPad + NebulaCardGrid::cLabel * 0.5f,
                      mGrid.width - NebulaCardGrid::cPad * 2.0f, NebulaCardGrid::cLabel);
            continue;
        }
        if (heading) {
            // A line wider than the page (a screen's sentence, a long name) on two lines, never past its right edge
            // (MODQA-069); its rule after it where room is left.
            const f32 room = mRight - labelX - 4.0f;
            placeLine(rRow.mLabel, rRow.mLabelLine, labelX, -2.0f, room, high);
            const f32 start = labelX + rRow.mLabelLine.mWidth + 10.0f;
            shape(rRow.mRule, (start + mRight) * 0.5f, -2.0f, mRight > start ? mRight - start : 0.0f, 2.0f, 1.0f);
            continue;
        }
        // The row as a button: the selected one (the keys' or under the pointer) white and ringed in the game's blue; a
        // row that only shows something fainter.
        const bool selected = row == static_cast< s32 >(rView.selected) && !asking;
        // A disabled row is one of those, whatever control it shows.
        const bool fixed = (rData.flags & (NEBULA_SETTINGS_ROW_CHANGES | NEBULA_SETTINGS_ROW_BUTTONS)) == 0 ||
                           (rData.flags & NEBULA_SETTINGS_ROW_OFF) != 0;
        // The others' ring in their fill: their whole box shows (the ring's colour is near the window's).
        const u32 fill = selected ? cHighlightFill : fixed ? cFrameFixed : cFrameFill;
        paint(rRow.mFrame, fill, selected ? ink().mHighlightRing : fill);
        shape(rRow.mFrame, (mLeft + mRight) * 0.5f, 0.0f, mRight - mLeft, mRowHeight - cRowGap, cRowCardRadius);
        // A setting's arrows around its value, or its slider with its value after it, at the row's end in the same
        // place on every row; the label in the room left.
        const f32 end = mRight - cRowCardInset;
        const f32 box = clamp((mRight - mLeft) * 0.3f, cValueMin, cValueMax);
        const f32 start = end - cArrowWidth * 2.0f - cRowButtonGap * 2.0f - box;
        f32 labelRoom = 4000.0f;  // a row's own value or buttons leave it whole
        if (hasArrows(rData)) {
            rRow.mArrows = true;
            rRow.mArrowX[0] = start + cArrowWidth * 0.5f;
            rRow.mArrowX[1] = end - cArrowWidth * 0.5f;
            placeLine(rRow.mValue, rRow.mValueLine, end - cArrowWidth - cRowButtonGap - box * 0.5f, cTextAxis, box - 6.0f, high);
            labelRoom = start - labelX - 12.0f;
        } else if (hasSlider(rData)) {
            rRow.mSliderLeft = start + mKnob * 0.5f;
            rRow.mSliderRight = mValueRight - cSliderValue - 12.0f;
            const f32 at = static_cast< f32 >(rData.slider_at) / static_cast< f32 >(rData.slider_steps);
            const f32 knob = rRow.mSliderLeft + (rRow.mSliderRight - rRow.mSliderLeft) * at;
            const f32 trackLeft = rRow.mSliderLeft - cRowSliderHeight * 0.5f;
            // On the knob's face, as the arrows' values are.
            shape(rRow.mSliderTrack, (trackLeft + rRow.mSliderRight + cRowSliderHeight * 0.5f) * 0.5f, cTextAxis,
                  rRow.mSliderRight - rRow.mSliderLeft + cRowSliderHeight, cRowSliderHeight, cRowSliderHeight * 0.5f);
            shape(rRow.mSliderFill, (trackLeft + knob) * 0.5f, cTextAxis, knob - trackLeft, cRowSliderHeight, cRowSliderHeight * 0.5f);
            rRow.mSliderTrack->SetVisible(true);
            rRow.mSliderFill->SetVisible(true);
            placeLine(rRow.mValue, rRow.mValueLine, mValueRight, cTextAxis, cSliderValue, high);
            labelRoom = start - labelX - 12.0f;
        } else {
            // A label and a value too long to stand side by side share the row: the value takes what it needs up to a
            // little over half, the label the rest, each on two lines where it must.
            const f32 rowRoom = mValueRight - labelX - 24.0f;
            const f32 valueFull = rRow.mValueLine.mFullWidth;
            if (rRow.mLabelWidth + valueFull > rowRoom) {
                const f32 most = rowRoom * 0.55f;
                labelRoom = rowRoom - (valueFull < most ? valueFull : most);
            }
            const f32 room = rowRoom - (rRow.mLabelWidth < labelRoom ? rRow.mLabelWidth : labelRoom);
            placeLine(rRow.mValue, rRow.mValueLine, mValueRight, cTextAxis, room, high);
            // The row's own buttons (placeRowButtons, cRowCardInset from the card's end): the label ends before them.
            f32 span = 0.0f;
            for (s32 b = 0; b < rRow.mButtonCount; b++) {
                span = NebulaRowButtons::more(span, rRow.mButtons[b].mWordWidth);
            }
            labelRoom = NebulaRowButtons::labelRoom(labelX, mRight - cRowCardInset, span, labelRoom);
        }
        placeLine(rRow.mLabel, rRow.mLabelLine, labelX, cTextAxis, labelRoom, high);
        shape(rRow.mMark, mLeft + 8.0f, 0.0f, cMarkWidth, mRowHeight - 14.0f, cMarkWidth * 0.5f);
    }

    placeRowButtons(rView);
    mHighlight->SetVisible(false);

    // The scroll bar, when the page is longer than the list.
    placeBar(mBar, mRight + 11.0f, mListTop, mListBottom, maxScroll, mScroll);
}

// Where each piece is this frame: the drop, the pages' buttons, the rows or the MODS page's lists, the footer, the
// question.
void NebulaSettingsScreen::place(const NebulaSettingsView& rView) {
    mDim->SetAlpha(clamp(mOpen * 1.5f, 0.0f, 1.0f));
    const f32 dropHeight = mHome ? mQuestionPanel->mSize.height : mPanelHeight;
    const bool inPlace = mFading || PlayOptionsOf::now().mReduceMotion;  // faded where it stands, not risen or dropped
    const f32 rise = inPlace ? 0.0f : (1.0f - easeOut(mOpen)) * (mHeight * 0.5f + dropHeight * 0.5f + 16.0f);
    mMenu->mTranslate = Vec3f(0.0f, rise, 0.0f);
    mMenu->SetAlpha(inPlace ? mOpen : 1.0f);
    if (mHome) {
        placeHome();
        return;
    }
    // The on-screen controls are arranged over the picture, the HDR calibration's levels set on it: their window alone,
    // the page hidden.
    const bool arranging = rView.status == NEBULA_SETTINGS_STATUS_ARRANGE;
    mPage->SetVisible(!arranging && rView.status != NEBULA_SETTINGS_STATUS_HDR_CALIBRATION);
    mTitle->mTranslate = Vec3f(mLeft + 2.0f, textCentre(mTitleY, cTitleSize), 0.0f);

    // The pages' buttons, each as wide as its word needs and an even share of the room left; where they do not all fit,
    // the ones around the open page and an arrow at an end that has more. A screen of its own shows where it is in their
    // place instead.
    const bool crumbed = rView.crumb_count > 0;
    mCrumb->SetVisible(crumbed);
    if (crumbed) {
        placeLine(mCrumb, mCrumbLine, mLeft + 2.0f, mTabY, mRight - mLeft - 4.0f, cTabHeight);
    }
    const s32 pages = static_cast< s32 >(rView.page_count);
    f32* const pNeeds = mTabNeeds.room(static_cast< u32 >(pages) + 1);
    for (s32 i = 0; i < pages; i++) {
        pNeeds[i] = mTabLines[i].mFullWidth + cTabEnds;
    }
    const NebulaSettingsLayout::Tabs shownTabs =
        NebulaSettingsLayout::tabs(pNeeds, pages, static_cast< s32 >(rView.page), mRight - mLeft, cTabGap, cTabArrow);
    const bool more[2] = {!crumbed && shownTabs.mFirst > 0, !crumbed && shownTabs.mLast < pages};
    for (s32 i = 0; i < 2; i++) {
        mTabMore[i]->SetVisible(more[i]);
        mTabMoreX[i] = i == 0 ? mLeft + cTabArrow * 0.5f - 3.0f : mRight - cTabArrow * 0.5f + 3.0f;
        mTabMore[i]->mTranslate = Vec3f(mTabMoreX[i], mTabY, 0.0f);
    }
    f32 tabLeft = mLeft + (more[0] ? cTabArrow : 0.0f);
    for (s32 i = 0; i < pages; i++) {
        Chip& rTab = mTabs[i];
        const bool shown = !crumbed && i >= shownTabs.mFirst && i < shownTabs.mLast;
        rTab.mRoot->SetVisible(shown);
        if (!shown) {
            rTab.mWidth = 0.0f;
            rTab.mX = -100000.0f;  // under no pointer
            continue;
        }
        const f32 tabWidth = pNeeds[i] + shownTabs.mExtra;
        const bool active = i == static_cast< s32 >(rView.page);
        rTab.mFocusLevel += ((active ? 1.0f : i == mHoverTab ? 0.6f : 0.0f) - rTab.mFocusLevel) * 0.35f;
        rTab.mX = tabLeft + tabWidth * 0.5f;
        tabLeft += tabWidth + cTabGap;
        rTab.mWidth = tabWidth;
        rTab.mHeight = cTabHeight;
        shapeChip(rTab, tabWidth, cTabHeight);
        const f32 grow = 1.0f + 0.03f * rTab.mFocusLevel;
        rTab.mRoot->mTranslate = Vec3f(rTab.mX, mTabY, 0.0f);
        rTab.mRoot->mScale = Vec2f(grow, grow);
        rTab.mLayers[LayerShine]->SetVisible(rTab.mFocusLevel > 0.02f);
        rTab.mLayers[LayerShine]->SetAlpha(rTab.mFocusLevel * 0.7f);
        placeLine(rTab.mText, mTabLines[i], 0.0f, 0.0f, tabWidth - cTabEnds + 1.0f, cTabHeight);
        setTextColor(rTab.mText, active ? ink().mAccent : ink().mButtonText, active ? ink().mAccent : ink().mButtonText);
    }

    const bool asking = mQuestionShown >= 0;
    const bool mods = hasModLists(rView);
    showMods(mods);
    if (mods) {
        placeMods(rView);
    } else {
        placeRows(rView);
    }

    // Under the list its line, the window's width and two lines at most; under that the hints on the left, and Apply and
    // Back for the pointer on the right.
    f32 buttonWidths[FooterNum];
    f32 buttonsWidth = 0.0f;
    s32 footerCount = 0;
    for (s32 i = 0; i < FooterNum; i++) {
        const Button& rButton = mFooter[i];
        const bool shown = footerShown(rView, i);
        mFooter[i].mChip.mRoot->SetVisible(shown);
        buttonWidths[i] = 0.0f;
        if (!shown) {
            continue;
        }
        buttonWidths[i] = rButton.mKey.mWidth + cKeyGap + rButton.mWordWidth + 44.0f;
        buttonWidths[i] = buttonWidths[i] < 110.0f ? 110.0f : buttonWidths[i];
        buttonsWidth += buttonWidths[i] + (footerCount > 0 ? cButtonGap : 0.0f);
        footerCount++;
    }
    f32 x = mRight;
    for (s32 i = FooterNum - 1; i >= 0; i--) {
        if (!footerShown(rView, i)) {
            continue;
        }
        placeButton(mFooter[i], x - buttonWidths[i] * 0.5f, mFooterY, buttonWidths[i]);
        x -= buttonWidths[i] + cButtonGap;
    }
    placeLine(mStatus, mStatusLine, mLeft + 2.0f, mStatusY, mRight - mLeft - 4.0f, NebulaSettingsLayout::cStatusHeight);
    // The hints in the order they matter; one the room does not hold whole is left out, and those after it. A hint with
    // neither key nor word (none for the row, or touch) takes no room.
    const f32 hintsEnd = mRight - buttonsWidth - 14.0f;
    x = mLeft + 2.0f;
    bool room = true;
    for (s32 i = 0; i < cHintsMax; i++) {
        Hint& rHint = mHints[i];
        const f32 width = rHint.mKey.mWidth + cKeyGap + rHint.mWordWidth;
        const bool any = rHint.mKey.mWidth > 0.0f || rHint.mWordWidth > 0.0f;
        room = room && (!any || x + width <= hintsEnd);
        rHint.mGroup->SetVisible(any && room);
        if (!any || !room) {
            continue;
        }
        placeKeyCap(rHint.mKey, x, mFooterY);
        rHint.mWord->mTranslate = Vec3f(x + rHint.mKey.mWidth + cKeyGap, textCentre(mFooterY, cFooterSize), 0.0f);
        x += width + cHintGap;
    }

    // The question, centred on the window, its answers along its foot; Pair Joy-Con's picture over its text.
    if (asking) {
        const bool hdr = rView.status == NEBULA_SETTINGS_STATUS_HDR_CALIBRATION;
        mQuestionDim->SetAlphaByte(arranging || hdr ? 0 : 96);
        // Pair Joy-Con: from the top, the letters, the halves, the text and the answer, each as far from the next as
        // the answer is from the window's ring (the text by its capitals' tops and its baseline).
        const bool joycon = rView.status == NEBULA_SETTINGS_STATUS_JOYCON;
        const f32 picture = cCapHeight * cTextSize + cJoyConLetterGap +
                            (NebulaIcons::cJoyConShoulder + NebulaIcons::cJoyConBody[1]) * cJoyConUnit;
        const f32 gap = cQuestionMargin - cQuestionRing;
        const bool about = rView.status == NEBULA_SETTINGS_STATUS_MOD_ABOUT || rView.status == NEBULA_SETTINGS_STATUS_RETRO_PHONE;
        const bool results = rView.status == NEBULA_SETTINGS_STATUS_BENCHMARK_RESULTS;
        const bool color = rView.status == NEBULA_SETTINGS_STATUS_MOD_COLOR;
        const bool license = rView.status == NEBULA_SETTINGS_STATUS_LICENSE || about || results;
        // A mod's banner over its first ABOUT page's text: the rows the host kept for it, the last the room under it.
        const bool header = about && rView.picture != nullptr && rView.picture_header != 0;
        const f32 headerRoom = header ? static_cast< f32 >(NEBULA_ABOUT_HEADER_ROWS) * cLicenseTextSize * NebulaRichPage::cLineGap : 0.0f;
        // The send asked from the results window: its question and screens in the window's place, at its size.
        const bool inResults = isSendScreen(rView.status) && (rView.status_number & NEBULA_BENCHMARK_FROM_RESULTS) != 0;
        const bool bar = isDownloading(rView.status);
        // The benchmark's questions: as wide and as tall as fillLongQuestion measured them, inside the menu's window.
        const f32 widest = mPanelWidth - cLicenseInset * 2.0f;
        const f32 tallest = mPanelHeight - cLicenseInset * 2.0f;
        const f32 askWidth = mAskWidth > widest ? widest : mAskWidth;
        const f32 askHeight = mAskHeight > tallest ? tallest : mAskHeight;
        // As wide as its answers need, each word whole.
        f32 needs[ChoiceNum];
        const f32 answersRoom = cQuestionMargin * 2.0f + cButtonGap * static_cast< f32 >(mChoiceCount > 0 ? mChoiceCount - 1 : 0);
        f32 answersWidth = answersRoom;
        for (s32 i = 0; i < mChoiceCount; i++) {
            const f32 key = mChoices[i].mKey.mWidth;
            needs[i] = cButtonHeight + key + (key > 0.0f ? cKeyGap : 0.0f) + mChoices[i].mWordWidth + 2.0f;
            answersWidth += needs[i];
        }
        f32 panelWidth = hdr ? mHdrWidth : license || inResults || color ? widest : askWidth > 0.0f ? askWidth : cQuestionWidth;
        if (!hdr && panelWidth < answersWidth) {
            panelWidth = answersWidth < widest ? answersWidth : widest;
        }
        const f32 height = hdr                   ? mHdrHeight
                           : joycon              ? cQuestionMargin * 2.0f + gap * 2.0f + picture + mQuestionInk + cButtonHeight
                           : results || inResults ? resultsHeight(panelWidth, tallest)
                           : license || color     ? tallest
                                                  : askHeight > cQuestionHeight ? askHeight : cQuestionHeight;
        // The window comes in; another screen of it turns in, the window going from its size then to this one.
        const f32 turn = easeOut(mTurnIn);
        const bool turning = mTurnIn < 1.0f && mTurnFromWidth > 0.0f && mTurnFromHeight > 0.0f;
        const f32 shownWidth = turning ? mTurnFromWidth + (panelWidth - mTurnFromWidth) * turn : panelWidth;
        const f32 shownHeight = turning ? mTurnFromHeight + (height - mTurnFromHeight) * turn : height;
        mQuestionPanel->mSize = Ui::Size(shownWidth, shownHeight);
        mQuestionShadow->mSize = Ui::Size(shownWidth, shownHeight);
        mQuestion->SetAlpha(easeOut(mQuestionIn));
        mQuestionBody->SetAlpha(turn);
        mQuestionBody->mTranslate = Vec3f(0.0f, mTurnDrops ? (1.0f - turn) * cTurnDrop : 0.0f, 0.0f);
        const f32 answersY = -height * 0.5f + cQuestionMargin + cButtonHeight * 0.5f;
        const f32 top = height * 0.5f - cQuestionMargin;
        // A download's text and its bar are one block, in the middle between the window's ring and the answers.
        const f32 roomMiddle = (height * 0.5f - cQuestionRing + answersY + cButtonHeight * 0.5f) * 0.5f;
        // A screen without answers (the send under way) has its text on the window's middle.
        const f32 textY = joycon               ? top - picture - gap - mQuestionInk * 0.5f
                          : mChoiceCount == 0 ? 0.0f
                          : bar               ? roomMiddle + (cBarGap + cSliderHeight) * 0.5f
                                               : (height * 0.5f + answersY + cButtonHeight * 0.5f) * 0.5f;
        if (color) {
            mQuestionText->mTranslate = Vec3f(0.0f, top - mQuestionInk * 0.5f, 0.0f);
        } else if (hdr) {
            placeHdr(rView, panelWidth, height);
        } else if (results) {
            placeResults(panelWidth, height, answersY);
        } else if (license) {
            const f32 textTop = top - headerRoom;
            mQuestionText->mTranslate = Vec3f(-panelWidth * 0.5f + cQuestionMargin, textTop - mQuestionInk * 0.5f, 0.0f);
            if (mRichStyled) {
                const f32 room = textTop - (answersY + cButtonHeight * 0.5f + gap);
                const f32 high = mRichLayout->mHeight;
                const f32 scale = high > room && room > 0.0f ? room / high : 1.0f;
                mRichRoot->mTranslate = Vec3f(-panelWidth * 0.5f + cQuestionMargin, textTop, 0.0f);
                mRichRoot->mScale = Vec2f(scale, scale);
            }
        } else {
            const f32 textX = askWidth > 0.0f && mAskLeft ? -mAskTextWidth * 0.5f : 0.0f;
            mQuestionText->mTranslate = Vec3f(textX, textCentre(textY, askWidth > 0.0f ? mAskTextSize : cTextSize + 1.0f), 0.0f);
        }
        if (joycon) {
            placeJoyCon(top);
        }
        // The colour picker's hint over its answers: keys or buttons and a word, none on a touch screen.
        const f32 hint = color && rView.input != NEBULA_SETTINGS_INPUT_TOUCH ? cFooterSize + gap : 0.0f;
        placeColorHint(rView, hint > 0.0f, panelWidth - cQuestionMargin * 2.0f, answersY + cButtonHeight * 0.5f + gap + cFooterSize * 0.5f);
        // Between the page's text and the answers; a header over the text.
        if (header) {
            placeModPicture(true, panelWidth - cQuestionMargin * 2.0f, top, top - headerRoom + cLicenseTextSize * NebulaRichPage::cLineGap);
        } else if (!results && !hdr) {
            placeModPicture(about || color, panelWidth - cQuestionMargin * 2.0f, top - mQuestionInk - gap,
                            answersY + cButtonHeight * 0.5f + gap + hint);
        }
        if (bar) {
            const f32 barWidth = panelWidth - cQuestionMargin * 2.0f;
            const f32 barY = roomMiddle - (cCapHeight * (cTextSize + 1.0f) + cBarGap) * 0.5f;
            const f32 percent = clamp(static_cast< f32 >(rView.status_number), 0.0f, 100.0f) / 100.0f;
            const f32 fill = barWidth * percent > cSliderHeight ? barWidth * percent : cSliderHeight;
            shape(mProgressTrack, 0.0f, barY, barWidth, cSliderHeight, cSliderHeight * 0.5f);
            shape(mProgressFill, -barWidth * 0.5f + fill * 0.5f, barY, fill, cSliderHeight, cSliderHeight * 0.5f);
        }
        f32 widths[ChoiceNum];
        (void)NebulaSettingsLayout::share(needs, mChoiceCount, panelWidth - answersRoom, widths);
        f32 left = -panelWidth * 0.5f + cQuestionMargin;
        for (s32 i = 0; i < mChoiceCount; i++) {
            placeButton(mChoices[i], left + widths[i] * 0.5f, answersY, widths[i]);
            left += widths[i] + cButtonGap;
        }
    }
}

// The ABOUT window's picture from the host's view, copied into the game's own texture when it
// is another one; none on another screen. Read while the host's pointer is good (the view of this step).
void NebulaSettingsScreen::takeModPicture(const NebulaSettingsView& rView) {
    const bool about = rView.open && (rView.status == NEBULA_SETTINGS_STATUS_MOD_ABOUT ||
                                      rView.status == NEBULA_SETTINGS_STATUS_RETRO_PHONE);
    const u8* pFrom = about ? rView.picture : nullptr;
    u32 width = pFrom != nullptr ? rView.picture_width : 0;
    u32 height = pFrom != nullptr ? rView.picture_height : 0;
    if (rView.open && rView.status == NEBULA_SETTINGS_STATUS_MOD_COLOR) {
        pFrom = colorPicture(rView);
        width = pFrom != nullptr ? nebula_color::kWidth : 0;
        height = pFrom != nullptr ? nebula_color::kHeight : 0;
    } else {
        mColorArea = -1;
    }
    if (pFrom == mModPictureFrom && width == mModPictureWidth && height == mModPictureHeight) {
        return;
    }
    mModPictureFrom = pFrom;
    mModPictureWidth = width;
    mModPictureHeight = height;
    mModPictureReady = false;
    if (pFrom == nullptr || width == 0 || height == 0) {
        return;
    }
    // Past the largest side every renderer takes: shrunk by a whole factor to fit, each texel its block's mean.
    const u32 factor = ScreenCounts::shrinkFactor(width, height, cModPictureSideMost);
    const u32 w = ScreenCounts::shrunkSide(width, factor);
    const u32 h = ScreenCounts::shrunkSide(height, factor);
    if (factor > 1) {
        nebula_log("NebulaSettingsMenu: a picture of %u by %u is shown at %u by %u (the largest side every renderer takes is %u)\n",
                   width, height, w, h, cModPictureSideMost);
    }
    const u32 room = NEBULA_TEXTURE_HEADER + w * h * 4;
    if (mModPictureRecord == nullptr || room > mModPictureRoom) {
        if (mModPictureRecord != nullptr) {
            RenderTexture::forget(reinterpret_cast< uintptr_t >(mModPictureRecord),
                                  reinterpret_cast< uintptr_t >(mModPictureRecord) + mModPictureRoom);
            NebulaArena::free(mModPictureRecord, NebulaArena::root());
        }
        mModPictureRecord = static_cast< u8* >(NebulaArena::alloc(room, 16, NebulaArena::root()));
        mModPictureRoom = mModPictureRecord != nullptr ? room : 0;
        if (mModPictureRecord == nullptr) {
            nebula_log("NebulaSettingsMenu: no memory for a picture of %u by %u\n", w, h);
            return;
        }
    }
    nebula_texture_init(mModPictureRecord, w, h, 1, NEBULA_TEXTURE_RGBA8, 0);
    u8* const pTo = mModPictureRecord + NEBULA_TEXTURE_HEADER;
    if (factor == 1) {
        memcpy(pTo, pFrom, static_cast< size_t >(width) * height * 4);
    } else {
        ScreenCounts::shrinkPicture(pFrom, width, height, factor, pTo);
    }
    RenderTexture::rewritten(mModPictureRecord, room);
    mModPictureMap.SetImage(mModPictureRecord);
    mModPictureMap.SetSize(static_cast< u16 >(w), static_cast< u16 >(h));
    mModPictureMap.SetTexelFormat(Ui::TexMap::TEXEL_RGBA8);
    mModPictureMap.SetWrapMode(NEBULA_WRAP_CLAMP, NEBULA_WRAP_CLAMP);
    mModPictureMap.SetMipMap(false);
    mModPictureMap.SetFilter(NEBULA_FILTER_LINEAR, NEBULA_FILTER_LINEAR);
    mModPictureMap.SetLOD(0.0f, 0.0f);
    mModPictureReady = true;
    mModPictureNew = true;
}

// The hint of the colour picker, centred at height `y`: hidden when not shown.
void NebulaSettingsScreen::placeColorHint(const NebulaSettingsView& rView, bool shown, f32 room, f32 y) {
    if (shown) {
        fillKeyCap(mColorKey, KeyPage, rView.input);
        MR::Text16 word;
        getText(word, "SettingsColorNext");
        setTextStyle(mColorHint, cFooterSize, ink().mButtonText, ink().mButtonText, 3);
        setText(mColorHint, word.c_str());
        f32 width = 0.0f;
        f32 height = 0.0f;
        measure(mColorHint, 4000.0f, &width, &height);
        const f32 squeeze = scaleOf(width, room - mColorKey.mWidth - cKeyGap);
        const f32 line = mColorKey.mWidth + cKeyGap + width * squeeze;
        placeKeyCap(mColorKey, -line * 0.5f, y);
        mColorHint->mScale = uniform(squeeze);
        mColorHint->mTranslate = Vec3f(-line * 0.5f + mColorKey.mWidth + cKeyGap, textCentre(y, cFooterSize), 0.0f);
    }
    mColorHint->SetVisible(shown);
    if (!shown) {
        mColorKey.mWord->SetVisible(false);
        for (s32 i = 0; i < 2; i++) {
            mColorKey.mBadges[i]->SetVisible(false);
            mColorKey.mLabels[i]->SetVisible(false);
        }
    }
}

// The colour picker's picture for the view's pick, drawn when the pick changes; one of two places in turn, so that
// the picture's address says it is another one.
const u8* NebulaSettingsScreen::colorPicture(const NebulaSettingsView& rView) {
    nebula_color::Pick pick;
    if (!nebula_color::read_state(pick, rView.long_text)) {
        return nullptr;
    }
    mColorPick = pick;
    char state[64];
    nebula_color::write_state(pick, state);
    if (mColorPictureShown >= 0 && strcmp(state, mColorState) == 0) {
        return mColorPictures[mColorPictureShown];
    }
    const s32 next = mColorPictureShown == 0 ? 1 : 0;
    if (mColorPictures[next] == nullptr) {
        mColorPictures[next] = static_cast< u8* >(
            NebulaArena::alloc(nebula_color::kWidth * nebula_color::kHeight * 4, 16, NebulaArena::root()));
        if (mColorPictures[next] == nullptr) {
            return nullptr;
        }
    }
    nebula_color::draw(pick, ink().mHighlightRing, ink().mText, mColorPictures[next]);
    memcpy(mColorState, state, sizeof(state));
    mColorPictureShown = next;
    return mColorPictures[next];
}

// A press on the picker's picture, and the pointer or finger dragged from it: the part it began on, at the place under
// it now, told to the host when it changes.
void NebulaSettingsScreen::pressColorPicture(const NebulaSettingsView& rView, f32 x, f32 y) {
    if (rView.status != NEBULA_SETTINGS_STATUS_MOD_COLOR || mModPicture == nullptr || !mModPicture->IsVisible() || (!mHeld && !mTapped)) {
        mColorArea = -1;
        return;
    }
    const f32 w = mModPicture->mSize.width;
    const f32 h = mModPicture->mSize.height;
    if (w <= 0.0f || h <= 0.0f) {
        return;
    }
    const f32 px = (x - (mModPicture->mTranslate.x - w * 0.5f)) / w * nebula_color::kWidth;
    const f32 py = (mModPicture->mTranslate.y + h * 0.5f - y) / h * nebula_color::kHeight;
    if (mPressed || (mTapped && mColorArea < 0)) {
        mColorArea = nebula_color::area_at(mColorPick, px, py);
        mColorSent = -1;
    }
    if (mColorArea < 0) {
        return;
    }
    const s32 at = nebula_color::pack_press(mColorArea, static_cast< s32 >(px < 0.0f ? 0.0f : px),
                                            static_cast< s32 >(py < 0.0f ? 0.0f : py));
    if (at != mColorSent) {
        mColorSent = at;
        NebulaHost::settingsInput(NEBULA_SETTINGS_PICK, at);
    }
}

// The ABOUT window's picture centred in the room from `top` down to `bottom`, `width` wide, its shape kept; a small one
// grows to three of the screen's pixels a texel at most.
void NebulaSettingsScreen::placeModPicture(bool shown, f32 width, f32 top, f32 bottom) {
    if (readyModPicture(shown && top - bottom > 1.0f && width > 1.0f) == nullptr) {
        return;
    }
    const u32 lines = NebulaHost::layer2DLines();
    const f32 pixels = (lines != 0u ? static_cast< f32 >(lines) : 1368.0f) / mHeight;  // the screen's pixels a unit
    const f32 w = static_cast< f32 >(mModPictureWidth);
    const f32 h = static_cast< f32 >(mModPictureHeight);
    f32 scale = width / w < (top - bottom) / h ? width / w : (top - bottom) / h;
    if (scale > 3.0f / pixels) {
        scale = 3.0f / pixels;
    }
    mModPicture->mSize = Ui::Size(w * scale, h * scale);
    mModPicture->mTranslate = Vec3f(0.0f, (top + bottom) * 0.5f, 0.0f);
}

// The picture's pane, made when it is first shown, showing the picture last copied; null when it is not shown.
Picture* NebulaSettingsScreen::readyModPicture(bool shown) {
    shown = shown && mModPictureReady;
    if (shown && mModPicture == nullptr) {
        mModPicture = makePicture(mQuestionBody, "NsModPic", &mModPictureMap);
        if (mModPicture == nullptr) {
            return nullptr;
        }
        setInfluencedAlphaRecursive(mModPicture, 0);
        mModPicture->mBasePosition = 4;
        mModPictureNew = false;
    }
    if (mModPicture == nullptr) {
        return nullptr;
    }
    mModPicture->SetVisible(shown);
    if (!shown) {
        return nullptr;
    }
    if (mModPictureNew) {
        mModPicture->GetMaterial()->SetTexture(0, mModPictureMap);
        mModPictureNew = false;
    }
    return mModPicture;
}

// The Pair Joy-Con picture under `top` (the letters' cap tops): the halves side by side, their rails cJoyConGap apart,
// the letters L and R over their shoulders. Each half's picture is painted at the 2D layer's pixels per unit
// (NebulaIcons) and placed on its pixels. While the shoulders are to be held the letters bob; held, a shoulder clicks
// down and its letter takes the half's colour. A button pressed on a half pops it a little; paired, a chime.
void NebulaSettingsScreen::placeJoyCon(f32 top) {
    const s32 bits = mJoyConBits;
    const f32 k = cJoyConUnit;
    const bool paired = (bits & NEBULA_JOYCON_PAIRED) != 0;
    const bool both = (bits & (NEBULA_JOYCON_LEFT | NEBULA_JOYCON_RIGHT)) == (NEBULA_JOYCON_LEFT | NEBULA_JOYCON_RIGHT);
    if (paired && !mJoyConPaired) {
        MR::startSystemSE("SE_SY_TALK_OK");
    }
    mJoyConPaired = paired;
    const f32 phase = static_cast< f32 >(mFrame % 72) / 72.0f;
    const f32 wave = 1.0f - __builtin_fabsf(phase * 2.0f - 1.0f);  // 0..1..0 over 1.2 s
    f32 pixelsX;
    f32 pixelsY;
    paintJoyCon(cJoyConPaintShown, &pixelsX, &pixelsY);
    f32 box[2];
    NebulaIcons::joyConPictureSize(&box[0], &box[1]);
    // On the layer's pixels: the pictures' sides are whole texels from their centres.
    const auto snap = [](f32 value, f32 pixels) { return __builtin_floorf(value * pixels + 0.5f) / pixels; };
    const f32 letterY = top - cCapHeight * cTextSize * 0.5f;
    const f32 bodyY = top - cCapHeight * cTextSize - cJoyConLetterGap -
                      (NebulaIcons::cJoyConShoulder + NebulaIcons::cJoyConBody[1] * 0.5f) * k;
    for (s32 half = 0; half < 2; half++) {
        JoyConHalf& rHalf = mHalves[half];
        const bool left = half == 0;
        const bool connected = (bits & (left ? NEBULA_JOYCON_LEFT : NEBULA_JOYCON_RIGHT)) != 0;
        const bool held = (bits & (left ? NEBULA_JOYCON_LEFT_HELD : NEBULA_JOYCON_RIGHT_HELD)) != 0;
        const s32 look = !connected ? NebulaIcons::JoyConAway : held ? NebulaIcons::JoyConHeld : NebulaIcons::JoyConShown;
        // A press on the half: a pop (none for the presses counted before the screen saw them).
        const s32 presses = bits >> (left ? NEBULA_JOYCON_LEFT_PRESSES_SHIFT : NEBULA_JOYCON_RIGHT_PRESSES_SHIFT) & 15;
        if (rHalf.mPresses >= 0 && presses != rHalf.mPresses && connected && !PlayOptionsOf::now().mReduceMotion) {
            rHalf.mPop = 1.0f;
        }
        rHalf.mPresses = presses;
        rHalf.mPop = clamp(rHalf.mPop - 1.0f / 7.0f, 0.0f, 1.0f);
        // Nothing of the half until its pictures are painted (the Controls page paints them ahead).
        Ui::TexMap* pMap = NebulaIcons::joyConPicture(half, look);
        rHalf.mLetter->SetVisible(pMap != nullptr);
        if (pMap == nullptr) {
            if (rHalf.mPicture != nullptr) {
                rHalf.mPicture->SetVisible(false);
            }
            continue;
        }
        if (rHalf.mPicture == nullptr) {
            char name[16];
            nebula_snprintf(name, sizeof(name), "NsJc%dP", static_cast< int >(half));
            rHalf.mPicture = makePicture(mJoyCon, name, pMap);
            if (rHalf.mPicture == nullptr) {
                continue;
            }
            rHalf.mPicture->mBasePosition = 4;
        } else {
            // Every frame: a set painted anew for another size sits where the old one did, its pictures elsewhere.
            rHalf.mPicture->GetMaterial()->SetTexture(0, *pMap);
        }
        rHalf.mPicture->SetVisible(true);
        // A pop swells it a touch and lifts it.
        const f32 pop = rHalf.mPop * rHalf.mPop;
        const f32 lift = pop * 0.3f * k;
        const f32 x = (left ? -cJoyConCentre : cJoyConCentre) * k;
        rHalf.mPicture->mSize = Ui::Size(box[0] * k, box[1] * k);
        rHalf.mPicture->mScale = Vec2f(1.0f + pop * 0.02f, 1.0f + pop * 0.02f);
        rHalf.mPicture->mTranslate = Vec3f(snap(x, pixelsX), snap(bodyY, pixelsY) + lift, 0.0f);
        // The letters bob down toward their shoulders (never into the window's margin).
        const f32 bob = both && !paired && !held ? wave * 0.7f * k : 0.0f;
        rHalf.mLetter->mTranslate = Vec3f(x + (left ? -cJoyConLetter : cJoyConLetter) * k,
                                                     textCentre(letterY - bob + lift, cTextSize), 0.0f);
        const u32 letter = !connected ? ink().mDisabled : held || paired ? NebulaIcons::cJoyConColours[half] : ink().mText;
        setTextColor(rHalf.mLetter, letter, letter);
    }
}

// The Pair Joy-Con pictures at the 2D layer's density, painted for about `budgetMicros` this frame; that density in
// pixels per menu unit.
void NebulaSettingsScreen::paintJoyCon(u32 budgetMicros, f32* pPixelsX, f32* pPixelsY) const {
    const u32 lines = NebulaHost::layer2DLines();
    const f32 height = lines != 0u ? static_cast< f32 >(lines) : 1368.0f;
    *pPixelsX = height * NebulaFrameClock::display().content_aspect / mWidth;
    *pPixelsY = height / mHeight;
    NebulaIcons::setJoyConDensity(*pPixelsX * cJoyConUnit, *pPixelsY * cJoyConUnit);
    (void)NebulaIcons::paintJoyConAhead(budgetMicros);
}

// The HOME Menu's window centred on the screen: the title over the rows, or the question over its answers.
void NebulaSettingsScreen::placeHome() {
    mQuestionDim->SetAlphaByte(0);
    mQuestion->SetAlphaByte(255);
    mQuestionBody->SetAlphaByte(255);
    mQuestionBody->mTranslate = Vec3f(0.0f, 0.0f, 0.0f);
    const f32 top = mQuestionPanel->mSize.height * 0.5f;
    if ((mHomeView >> 8 & 0xFF) == 0) {
        const f32 titleY = top - cPad - cTitleSize * 0.5f;
        mQuestionText->mTranslate = Vec3f(0.0f, textCentre(titleY, cTitleSize), 0.0f);
        const f32 firstY = titleY - cTitleSize * 0.5f - 18.0f - cButtonHeight * 0.5f;
        for (s32 i = 0; i < mChoiceCount; i++) {
            placeButton(mChoices[i], 0.0f, firstY - i * (cButtonHeight + cHomeGap), cHomeButtonWidth);
        }
        return;
    }
    const f32 answersY = -top + cQuestionMargin + cButtonHeight * 0.5f;
    if ((mHomeView & cLauncherView) != 0) {
        mQuestionText->mTranslate = Vec3f(0.0f, textCentre(mNotice.mHeadY, cNoticeHeadSize), 0.0f);
        placeNotes();
    } else {
        const f32 textY = (top + answersY + cButtonHeight * 0.5f) * 0.5f;
        mQuestionText->mTranslate = Vec3f(0.0f, textCentre(textY, cTextSize + 1.0f), 0.0f);
    }
    const f32 panelWidth = mQuestionPanel->mSize.width;
    f32 needs[ChoiceNum];
    f32 widths[ChoiceNum];
    for (s32 i = 0; i < mChoiceCount; i++) {
        needs[i] = cButtonHeight + mChoices[i].mWordWidth + 2.0f;
    }
    (void)NebulaSettingsLayout::share(needs, mChoiceCount, panelWidth - cQuestionMargin * 2.0f - cButtonGap * (mChoiceCount - 1), widths);
    f32 left = -panelWidth * 0.5f + cQuestionMargin;
    for (s32 i = 0; i < mChoiceCount; i++) {
        placeButton(mChoices[i], left + widths[i] * 0.5f, answersY, widths[i]);
        left += widths[i] + cButtonGap;
    }
}

// An update notice's notes in their well, scrolled as the settings' list is (placeRows), and their scroll bar.
void NebulaSettingsScreen::placeNotes() {
    if (!mNotesShown) {
        return;
    }
    const f32 well = mQuestionPanel->mSize.width - cQuestionMargin * 2.0f;
    const f32 wellY = (mNotice.mTop + mNotice.mBottom) * 0.5f;
    const f32 wellHigh = mNotice.mTop - mNotice.mBottom;
    shape(mNotesWellLine, 0.0f, wellY, well, wellHigh, cWellRadius);
    shape(mNotesWell, 0.0f, wellY, well - cWellEdge * 2.0f, wellHigh - cWellEdge * 2.0f, cWellRadius - cWellEdge);
    mMaxScroll = mNotice.mOver;
    mScrollTarget = NebulaSettingsLayout::noticeScroll(mScrollTarget, mMaxScroll);
    const bool taken = mScrollDrag || mNotesBar.mDrag || mGlide != 0.0f;
    mScroll = mFrame <= 1 || taken || PlayOptionsOf::now().mReduceMotion ? mScrollTarget : mScroll + (mScrollTarget - mScroll) * 0.35f;
    Pane* const pNotes = mNotesRich ? mRichRoot : mNotes;
    pNotes->mpMove = nullptr;
    if (mScrollDrag && mHeld) {
        const f32 base = mPressY - mPressScroll;
        if (dragMove(&mListMove, NEBULA_MOVE_DOWN, base + mScroll, base, base + mMaxScroll)) {
            pNotes->mpMove = &mListMove;
        }
    }
    // Plain text's line: its cell in the middle of its pitch.
    pNotes->mTranslate = Vec3f(-well * 0.5f + cWellPadX, mNotice.mTextTop + mScroll - (mNotesRich ? 0.0f : (cNotesPitch - cTextSize) * 0.5f), 0.0f);
    pNotes->mScale = Vec2f(1.0f, 1.0f);
    placeBar(mNotesBar, NebulaSettingsLayout::noticeBarX(well), mNotice.mTop - cWellBarInset, mNotice.mBottom + cWellBarInset, mMaxScroll,
             mScroll);
}

// A frame: open or close as the host's menus do (dropping in, rising away), the pointer, the sounds of what changed.
// The settings menu shows when both would (the host never opens both).
void NebulaSettingsScreen::step(const NebulaSettingsView& rView, s32 homeView) {
    if (!mBuilt) {
        return;
    }
    const bool wanted = rView.open || homeView >= 0;
    const bool home = !rView.open;
    if (wanted && (!isShown() || mClosing || home != mHome)) {
        if (!isShown() || home != mHome) {
            appear();
            mHome = home;
            mHomeView = -1;
            mFocusButton = nullptr;
            mPage->SetVisible(!home);
            mFrame = 0;
            mScroll = 0.0f;
            mScrollTarget = 0.0f;
            mNotesSteps = -1;
            mPointerMode = false;
            mPointerHidden = false;
            mHomePointed = -1;
            mPointerRow = -1;
            mPressing = false;
            mPointerDown = false;
            mScrollDrag = false;
            mDraggedAt = -1;
            // The menu opening on a screen of its own shows its top (MODQA-072); on a page, the selection.
            mPlacedSelected = rView.crumb_count > 0 ? static_cast< s32 >(rView.selected) : -1;
            mPlacedButton = rView.crumb_count > 0 ? static_cast< s32 >(rView.selected_button) : -1;
            // The touch that opened the menu (a button tapped, still held) is none of the menu's: it waits for the next.
            {
                NebulaMenuFinger finger;
                mTouchSeen = NebulaHost::menuFinger(&finger) ? finger.touch : mTouchSeen;
                mTouchDown = false;
                mTouchLiftDue = false;
            }
            mGlide = 0.0f;
            mModGlide[0] = 0.0f;
            mModGlide[1] = 0.0f;
            mModSwipeList = -1;
            mHeldArrow = 0;
            mSliderRow = -1;
            mHoverButton = nullptr;
            mHoverTab = -1;
            mQuestionShown = -1;
            mQuestionIn = 1.0f;
            mTurnIn = 1.0f;
            mQuestion->SetVisible(false);
            for (s32 i = 0; i < mTabsMade; i++) {
                mTabs[i].mFocusLevel = 0.0f;
            }
            mFooter[FooterApply].mChip.mFocusLevel = 0.0f;
            mFooter[FooterBack].mChip.mFocusLevel = 0.0f;
            arrange();
            mShown.copyFrom(rView);
            if (home) {
                fillHome(homeView);
            } else {
                fillTexts(mShown, nullptr);
                if (!mBuilt) {
                    return;
                }
            }
        }
        mClosing = false;
        mFading = false;
        if (!home) {
            MR::startSystemSE("SE_SY_PAUSE_ON");
        }
    } else if (!wanted && isShown() && !mClosing) {
        mClosing = true;
        // A diagnostics run started from the menu: the game resets behind a fade to black, which the menu fades with.
        const NebulaHostServices* const pHost = nebula_host();
        NebulaBenchmarkState run;
        mFading = pHost->benchmark_state != nullptr && pHost->benchmark_state(pHost->user, &run) != 0;
        if (!mHome) {
            MR::startSystemSE("SE_SY_PAUSE_OFF");
        }
    }
    // REDUCE MOTION (ACCESSIBILITY): nothing slides, drops or pops; the window fades where it stands, a question and a
    // page are there at once and the list stands at its place.
    const bool still = PlayOptionsOf::now().mReduceMotion;
    const f32 openStep = 1.0f / (still ? cFadeFrames : cDropFrames);
    if (mClosing) {
        mOpen = clamp(mOpen - openStep, 0.0f, 1.0f);
        if (mOpen <= 0.0f) {
            mClosing = false;
            kill();
            return;
        }
    } else if (wanted) {
        mOpen = clamp(mOpen + openStep, 0.0f, 1.0f);
    }
    if (mOpen <= 0.0f) {
        return;
    }
    mFrame++;
    bool refill = false;
    f32 width;
    f32 height;
    readScreen(&width, &height);
    bool cards = false;
    for (u32 i = 0; rView.open && i < rView.total_rows; i++) {
        cards = cards || (rView.rows[i].flags & NEBULA_SETTINGS_ROW_CARD) != 0;
    }
    mCardRows = rView.open ? cards : mCardRows;
    if (__builtin_fabsf(width - mScreenWidth) > 0.5f || __builtin_fabsf(height - mScreenHeight) > 0.5f ||
        static_cast< s32 >(NebulaHost::option(NEBULA_OPTION_MENU_TEXT_SIZE)) != mTextSizeChosen ||
        static_cast< s32 >(NebulaHost::option(NEBULA_OPTION_WINDOW_WIDTH_DP)) != mWindowDp ||
        (!mHome && rView.open && (rView.input == NEBULA_SETTINGS_INPUT_TOUCH) != mTouchRows)) {
        mShown.input = rView.input;
        arrange();
        if (mHome) {
            mHomeView = -1;  // its text measured again for the new screen (fillLauncher fits a notice to it)
        } else {
            refill = true;  // a question's text broken again for its window (below, from this step's view)
        }
    }
    // HIGH CONTRAST switched (the Accessibility page, at once): every text and mark in the other inks, those made once
    // first, then the whole page filled from nothing (a fill against the page shown skips the rows that did not change).
    // Asked of the host now, not of the frame's PlayOptions: an Apply publishes during the frame, after those were read,
    // and the frame that first says "Applied." drew the old inks.
    bool inked = false;
    if (((NebulaHost::option(NEBULA_OPTION_PLAY_AIDS) & NEBULA_AID_HIGH_CONTRAST) != 0u) != sHighInks) {
        sHighInks = !sHighInks;
        inkTexts();
        if (mHome) {
            mHomeView = -1;
        } else {
            inked = true;
            refill = true;
        }
    }
    if (!mHome && rView.page == rView.controls_page && rView.status != NEBULA_SETTINGS_STATUS_JOYCON) {
        f32 pixelsX;
        f32 pixelsY;
        paintJoyCon(cJoyConPaintAhead, &pixelsX, &pixelsY);  // the Pair Joy-Con screen's pictures, ready before it opens
    }
    // The Pair Joy-Con screen's halves change with every press: its picture follows them each frame, its text only what
    // it says (which halves are here, paired).
    NebulaSettingsView& view = mRead;
    memcpy(&view, &rView, sizeof(view));
    takeModPicture(rView);
    mJoyConBits = view.status == NEBULA_SETTINGS_STATUS_JOYCON ? view.status_number : 0;
    if (view.status == NEBULA_SETTINGS_STATUS_JOYCON) {
        view.status_number &= NEBULA_JOYCON_LEFT | NEBULA_JOYCON_RIGHT | NEBULA_JOYCON_PAIRED;
    }
    if (mHome) {
        if (homeView >= 0 && homeView != mHomeView) {
            // Another answer chosen that the pointer did not ask for: the keys or a controller moved it.
            if (mHomeView >= 0 && (homeView & 0xFF) != (mHomeView & 0xFF) && (homeView & 0xFF) != mHomePointed) {
                mPointerHidden = true;
                mPointerMode = false;
            }
            fillHome(homeView);
        }
    } else if (view.open && (view.open != mShown.open || view.revision != mShown.revision)) {
        // What changed, as the game's menus sound it.
        // A screen of its own that opens (a question, a mod's page, the log) shows its top: its head and first lines,
        // though the focus is on its buttons further down (MODQA-072: at a large text size it opened at the buttons,
        // its title and the sentences that say why out of sight). The list follows the focus once the keys move it.
        const bool screenOpens = rView.crumb_count > 0 && !isSameCrumbs(rView, mShown);
        if (rView.page != mShown.page) {
            MR::startSystemSE("SE_SY_GALAMAP_PAGE_CHANGE");
            mScrollTarget = 0.0f;
            mFrame = 1;  // the new page's rows and highlight start in place
            // The list's rows and buttons show the new page: none is drawn moving from the old page's place.
            mList->RenewDrawIdentity();
            // What the pointer held belongs to the old page.
            mHeldArrow = 0;
            mSliderRow = -1;
            mPressing = false;
            mScrollDrag = false;
            mDraggedAt = -1;
            mPlacedSelected = -1;  // the new page's selection is followed into view
            mDragRow = -1;
            mDragging = false;
            mModSwipeList = -1;
            mModPageSwipe = false;
            mModPageSwipeLive = false;
            mModPageShift = 0.0f;
            mModPageTarget = 0.0f;
            mGlide = 0.0f;
            mModGlide[0] = 0.0f;
            mModGlide[1] = 0.0f;
        } else if (rView.selected != mShown.selected) {
            // Moving through the rows is silent; a change or a press sounds.
            if (static_cast< s32 >(rView.selected) != mPointerRow) {
                mPointerMode = false;  // the keys or a controller moved it: the pointer waits until it moves
                mPointerHidden = true;
                mGlide = 0.0f;         // and the list follows the selection, not a flick
                mModGlide[0] = 0.0f;
                mModGlide[1] = 0.0f;
            }
        } else if (rView.selected_button != mShown.selected_button &&
                   !(static_cast< s32 >(rView.selected) == mModButtonsRow
                         ? static_cast< s32 >(rView.selected_button) == mHoverModButton
                         : static_cast< s32 >(rView.selected) == mHoverRow && static_cast< s32 >(rView.selected_button) == mHoverRowButton)) {
            // The keys or a controller moved along the row's buttons (not the pointer, on the button chosen): their focus
            // shows. The row stayed, so after any use of the pointer no button showed it (MODQA-006).
            mPointerMode = false;
            mPointerHidden = true;
        } else {
            const NebulaSettingsRow* pNow = rowAt(rView, rView.selected);
            const NebulaSettingsRow* pBefore = rowAt(mShown, rView.selected);
            if (pNow != nullptr && pBefore != nullptr && !MR::isEqualString(pNow->value, pBefore->value)) {
                MR::startSystemSE("SE_SY_SELECT_PAUSE_ITEM");
            }
        }
        if (rView.status == NEBULA_SETTINGS_STATUS_APPLIED && mShown.status != NEBULA_SETTINGS_STATUS_APPLIED) {
            MR::startSystemSE("SE_SY_TALK_OK");
        }
        if (rView.status == NEBULA_SETTINGS_STATUS_HDR_CALIBRATION && mShown.status == NEBULA_SETTINGS_STATUS_HDR_CALIBRATION &&
            (rView.status_number & NEBULA_HDR_STEP_MASK) == (mShown.status_number & NEBULA_HDR_STEP_MASK) &&
            rView.status_number != mShown.status_number) {
            MR::startSystemSE("SE_SY_SELECT_PAUSE_ITEM");
        }
        if (screenOpens) {
            mScrollTarget = 0.0f;
            mPlacedSelected = static_cast< s32 >(rView.selected);
            mPlacedButton = static_cast< s32 >(rView.selected_button);
            if (mCardRows) {
                // A grid of cards opens with its chosen card in sight.
                mPlacedSelected = -1;
                mDraggedAt = -1;
                mScrollSnap = true;
            }
        }
        fillTexts(view, inked ? nullptr : &mShown);
        if (!mBuilt) {
            return;
        }
        mShown.copyFrom(view);
    } else if (refill && view.open) {
        fillTexts(view, inked ? nullptr : &mShown);
        if (!mBuilt) {
            return;
        }
        mShown.copyFrom(view);
    }
    if (wanted && !mClosing) {
        readPointer(mShown);
    } else {
        mHoverButton = nullptr;
        mHoverTab = -1;
    }
    mQuestionIn = still ? 1.0f : clamp(mQuestionIn + 1.0f / cQuestionInFrames, 0.0f, 1.0f);
    mTurnIn = still ? 1.0f : clamp(mTurnIn + 1.0f / cTurnFrames, 0.0f, 1.0f);
    place(mShown);
}

// The menu, then its list cut to the list's box (what scrolls out never covers the pages' buttons or the footer), then
// the question over both, an update notice's notes cut to theirs.
void NebulaSettingsScreen::drawMenu() const {
    if (!mBuilt || mOpen <= 0.0f || getLayoutManager()->mIsScreenHidden) {
        return;
    }
    const bool asking = mQuestion->IsVisible();
    mList->SetVisible(false);
    mQuestion->SetVisible(false);
    draw();
    mList->SetVisible(true);
    if (!mHome && mPage->IsVisible()) {
        drawClipped(mList, getLayoutManager()->mDrawInfo, mLeft - 4.0f, mRight + 18.0f, mClipTop, mClipBottom);
    }
    if (asking) {
        mQuestion->SetVisible(true);
        Pane* const pNotes = mNotesShown ? (mNotesRich ? mRichRoot : mNotes) : nullptr;
        if (pNotes != nullptr) {
            pNotes->SetVisible(false);
        }
        mQuestion->Draw(getLayoutManager()->mDrawInfo);
        if (pNotes != nullptr) {
            pNotes->SetVisible(true);
            const f32 side = mQuestionPanel->mSize.width * 0.5f - cQuestionMargin;
            drawClipped(pNotes, getLayoutManager()->mDrawInfo, -side, side, mNotice.mTop - cWellEdge, mNotice.mBottom + cWellEdge);
        }
    }
}

namespace NebulaSettingsMenu {
    void init() {
        // The screen lasts as long as the process: made in the permanent arena, whatever is current.
        NebulaArena::CurrentScope home(Arenas::permanent());
        sScreen = new NebulaSettingsScreen();
        sScreen->initWithoutIter();
    }

    // The scene's sound is held while the scene waits under the menu, not while it plays there (a mod's live pause):
    // on each change only.
    void setSoundHeld(bool held) {
        if (held == sSoundHeld) {
            return;
        }
        sSoundHeld = held;
        AudSystem* pAudio = AudWrap::getSystem();
        if (pAudio != nullptr) {
            pAudio->holdForSettingsMenu(held, NebulaCutsceneSkip::isFreezingScene() || NebulaCutsceneSkip::isSkipping());
            if (!held && sMusicPaused) {
                pAudio->unpause();
            }
        }
        sMusicPaused = false;
    }

    // The menu is up (dropping in, open or rising away), and the scene waits with its sound unless a live pause holds.
    void setFreezing(bool freezing) {
        sFreezing = freezing;
        setSoundHeld(isFreezingScene());
    }

    void update() {
        // Unbuilt: the game's own layouts lack a pane (a damaged store; init logged it), or a row or page button could
        // not be made while the menu was open (ensureRows, ensureTabs; logged). The game runs on: a menu that was up
        // lets go as a close does, so the scene, its sound and the file select never wait on a menu that is not drawn.
        if (sScreen == nullptr || !sScreen->isBuilt()) {
            if (sFreezing) {
                NebulaHost::settingsInput(NEBULA_SETTINGS_CLOSE, 0);
                setFreezing(false);
                setSharp(SharpSettings, false);
            }
            return;
        }
        NebulaHost::settingsView(&sView);
        // Not during the boot (the logos): asked for there, it closes at once. The title and the file select open it
        // (F1, the file select's Settings button), over everything they draw.
        // Launcher mode's home screen opens it there. A question the host asks (an imported mod's code) is never answered
        // by this close: it shows, and the boot waits for the player's answer.
        if (sView.open && !sScreen->isShown() && !GameSystemFunction::isOccurredSystemWarning() &&
            MR::isCurrentScene(SceneKind_Boot) && !NebulaLauncher::isHolding() && !isAsking(sView.status) && sView.locked == 0) {
            NebulaHost::settingsInput(NEBULA_SETTINGS_CLOSE, 0);
            sView.open = 0;
        }
        sScreen->step(sView, NebulaHomeMenu::view());
        // The whole game waits from the first frame of the drop to the last of the rise. Its sound fades and the music
        // stops as under the pause menu, and both come back as they were. Under a mod's live pause (scene_live) the
        // scene and its sound play on, and the host gives the game none of the player's controls. The HOME Menu holds
        // the game itself (HomeButtonLayout).
        const bool freezing = sView.open || (sScreen->isShown() && !sScreen->isHome());
        setFreezing(freezing);
        AudSystem* pAudio = AudWrap::getSystem();
        // Again whenever a scene starts under the open menu: it lets its music go at each start
        // (AudSystem::initSceneVolume).
        if (sSoundHeld && sScreen->isOpenFully() && pAudio != nullptr && !pAudio->mIsPaused && !pAudio->isPauseMenuActive() &&
            !pAudio->isHomeButtonMenuActive()) {
            pAudio->pause();
            sMusicPaused = true;
        }
        setSharp(SharpSettings, sScreen->isShown());
        if (sScreen->isShown()) {
            MR::requestStarPointerModeOverlay(sScreen);
            // A scene playing under the menu updates the pointer's mode itself; one the menu holds, or the HOME Menu
            // holds (HomeButtonLayout, at the title too), does not, so the menu does.
            if (isFreezingScene() || (pAudio != nullptr && pAudio->isHomeButtonMenuActive())) {
                MR::updateStarPointerModeWhileSceneHeld();
            }
            sScreen->calcAnim();
        }
    }

    void draw() {
        if (sScreen != nullptr) {
            sScreen->drawMenu();
        }
    }

    bool isUp() {
        return sFreezing;
    }

    bool isFreezingScene() {
        return sFreezing && sView.scene_live == 0;
    }

    bool isSceneLive() {
        return sView.scene_live != 0;
    }

    bool getWindow(NebulaScreenshotToast::Box* pBox) {
        return sScreen != nullptr && sScreen->getWindow(pBox);
    }

    s32 getButtons(NebulaScreenshotToast::Box* pBoxes, s32 most) {
        return sScreen != nullptr ? sScreen->getButtons(pBoxes, most) : 0;
    }

    bool isShown() {
        return sScreen != nullptr && sScreen->isShown();
    }

    bool isPointerShown() {
        return isShown() && !sScreen->isPointerHidden();
    }

    void requestOpen() {
        NebulaHost::settingsInput(NEBULA_SETTINGS_OPEN, 0);
    }

    s32 translateHost(char16_t* pDst, s32 capacity, const char* pText) {
        if (capacity <= 0) {
            return 0;
        }
        MR::Text16 text;
        translate(text, pText, false);
        const char16_t* const pFrom = text.c_str();
        s32 n = 0;
        while (pFrom[n] != 0 && n + 1 < capacity) {
            pDst[n] = pFrom[n];
            n++;
        }
        // Cut short: never half a pair.
        if (pFrom[n] != 0 && n > 0 && pDst[n - 1] >= 0xD800u && pDst[n - 1] < 0xDC00u) {
            n--;
        }
        pDst[n] = 0;
        return n;
    }
};  // namespace NebulaSettingsMenu

// ---- The benchmark's run panel -------------------------------------------------------------------------------------
// While a run measures (NebulaHostServices::benchmark_state), a small window at the screen's top left: the stage and the
// frame rate, the step and what it measures, the whole run's progress, the last moments' frame times and where a frame's
// time goes on the processor and on the graphics card, and how to stop it. The host takes the stop (Escape, a
// controller's B, Android's back); the panel says which.

namespace {
    // Its measures and where its pieces go: NebulaRunPanel.hpp.
    using NebulaRunPanel::cRunKeyGap;
    using NebulaRunPanel::cRunPad;
    using NebulaRunPanel::cRunSmallSize;
    const f32 cRunTitleSize = NebulaRunPanel::cTitleSize;
    const f32 cRunLineSize = NebulaRunPanel::cLineSize;
    const f32 cRunBarHeight = NebulaRunPanel::cProgressHeight;
    const f32 cRunSideGap = 12.0f;  // a line's left text to its right one
    const s32 cRunAppearFrames = 12;
    const f32 cRunFollow = 0.2f;    // the bar moves this share of the way to the run's progress each frame
    const u32 cRunTrack = NEBULA_RGBA(0xCB, 0xD6, 0xEB, 0xFF);
    const u32 cRunFill = 0x6FA6EAFF;
    const s32 cRunTimesEvery = 15;    // the times' words a quarter of a second apart, so that they can be read

};  // namespace

class NebulaBenchmarkScreen : public LayoutActor {
public:
    NebulaBenchmarkScreen()
        : LayoutActor("NebulaBenchmark", true), mBuilt(false), mRoot(nullptr), mWindow(nullptr), mShadow(nullptr),
          mPanel(nullptr), mName(nullptr), mRate(nullptr), mStep(nullptr), mPart(nullptr), mTrack(nullptr), mFill(nullptr),
          mStop(nullptr), mShown(0.0f), mFrame(0),
          mScreenWidth(0.0f), mScreenHeight(0.0f), mStopRow(0.0f), mHave(false), mGraph(nullptr), mTimeName(nullptr),
          mTimeValue(nullptr), mBudgetName(nullptr), mTimesAge(0) {
        memset(mListNames, 0, sizeof(mListNames));
        memset(mPartNames, 0, sizeof(mPartNames));
        memset(mPartValues, 0, sizeof(mPartValues));
        memset(mBars, 0, sizeof(mBars));
        memset(&mPlaces, 0, sizeof(mPlaces));
        mKits.mText = &mTextKit;
        mKits.mWindow = &mWindowKit;
        mKits.mButton = nullptr;
        memset(&mKey, 0, sizeof(mKey));
        memset(&mLast, 0, sizeof(mLast));
    }

    virtual void init(const TableIter& /*rIter*/) {
        initLayoutManager("SysInfoWindow", 0);
        LayoutManager* pManager = getLayoutManager();
        static const char cLayoutName[] = "NebulaBenchmark";
        delete[] pManager->mLayoutName;
        pManager->mLayoutName = new char[sizeof(cLayoutName)];
        memcpy(pManager->mLayoutName, cLayoutName, sizeof(cLayoutName));
        mBuilt = build();
        if (!mBuilt) {
            nebula_log("NebulaBenchmark: a layout or pane is missing\n");
        }
        kill();
    }

    bool isBuilt() const { return mBuilt; }

    // One frame: `pState` the run's, or null when none runs.
    void step(const NebulaBenchmarkState* pState) {
        if (!mBuilt) {
            return;
        }
        if (pState == nullptr) {
            if (mFrame > 0) {
                mFrame = 0;
                mHave = false;
                kill();
            }
            return;
        }
        if (mFrame == 0) {
            // A run's start: the panel fades in on the black, after the settings have faded with the screen and the
            // reset's fade has reached black (a run with no reset shows it at once).
            const bool settingsShown = sScreen != nullptr && sScreen->isShown();
            if (settingsShown || (GameSystemFunction::isResetProcessing() && !GameSystemFunction::isResetScreenBlack())) {
                return;
            }
            appear();
            mShown = 0.0f;
        }
        mFrame++;
        f32 screenWidth;
        f32 screenHeight;
        readScreen(&screenWidth, &screenHeight);
        const bool screen = screenWidth != mScreenWidth || screenHeight != mScreenHeight;
        if (!mHave || screen || changed(*pState)) {
            mScreenWidth = screenWidth;
            mScreenHeight = screenHeight;
            mLast = *pState;
            mHave = true;
            fill();
            mTimesAge = 0;
        }
        if (mTimesAge-- <= 0) {
            mTimesAge = cRunTimesEvery;
            fillTimes(*pState);
        }
        drawTimes(*pState);
        const f32 target = clamp(static_cast< f32 >(pState->progress) / 10000.0f, 0.0f, 1.0f);
        if (target > mShown) {
            mShown += (target - mShown) * cRunFollow;
            mShown = target - mShown < 0.001f ? target : mShown;
        }
        const NebulaRunGraph::Box& rBar = mPlaces.mProgress;
        const f32 fill = rBar.mWidth * mShown;
        const f32 drawn = fill > cRunBarHeight ? fill : cRunBarHeight;
        shape(mFill, rBar.mLeft + drawn * 0.5f, rBar.mTop - rBar.mHeight * 0.5f, drawn, rBar.mHeight, rBar.mHeight * 0.5f);
        mFill->SetVisible(fill > 0.5f);
        mRoot->SetAlpha(clamp(static_cast< f32 >(mFrame) / cRunAppearFrames, 0.0f, 1.0f));
        calcAnim();
    }

    void drawScreen() const {
        if (mBuilt && mFrame > 0 && !getLayoutManager()->mIsScreenHidden) {
            draw();
        }
    }

private:
    bool build() {
        LayoutManager* pManager = getLayoutManager();
        Pane* pRoot = pManager->mLayout->mpRootPane;
        if (pRoot == nullptr || !mModalKit.init(pManager->mLayoutHolder, "SysInfoWindow", pManager->mLayout) ||
            !mTextKit.init("InformationWindow", pManager->mLayout) || !mWindowKit.init("SysInfoWindowMini", pManager->mLayout)) {
            return false;
        }
        for (Ui::Pane* pChild : pRoot->GetChildList()) {
            pChild->SetVisible(false);
        }
        mRoot = makeScreenRoot(pRoot, "BrRoot");
        mWindow = mRoot != nullptr ? makeGroup(mRoot, "BrWindow") : nullptr;
        mShadow = mModalKit.makeWindow("ShaInfo", "BrShadow");
        mPanel = mModalKit.makeWindow("WinInfo", "BrPanel");
        if (mWindow == nullptr || mShadow == nullptr || mPanel == nullptr) {
            return false;
        }
        mShadow->mBasePosition = 4;
        mPanel->mBasePosition = 4;
        mWindow->AppendChild(mShadow);
        mWindow->AppendChild(mPanel);
        mName = makeText(mKits, mWindow, "BrName", 64);
        mRate = makeText(mKits, mWindow, "BrRate", 24);
        mStep = makeText(mKits, mWindow, "BrStep", 48);
        mPart = makeText(mKits, mWindow, "BrPart", 48);
        mTrack = makeWindow(mKits, mWindow, "BrTrack");
        mFill = makeWindow(mKits, mWindow, "BrFill");
        mStop = makeText(mKits, mWindow, "BrStop", 48);
        mGraph = mWindow->GetLayout()->NewPane< RunGraphPane >();
        mGraph->SetName("BrGraph");
        mGraph->mBasePosition = 4;
        mWindow->AppendChild(mGraph);
        mTimeName = makeText(mKits, mWindow, "BrTime", 48);
        mTimeValue = makeText(mKits, mWindow, "BrTimeMs", 24);
        mBudgetName = makeText(mKits, mWindow, "BrBudget", 24);
        bool parts = mTimeName != nullptr && mTimeValue != nullptr && mBudgetName != nullptr;
        for (u32 i = 0; i < 2; i++) {
            const MR::FormattedName name("BrList%u", i);
            mListNames[i] = makeText(mKits, mWindow, name.c_str(), 48);
            parts = parts && mListNames[i] != nullptr;
        }
        for (u32 i = 0; i < NEBULA_BENCHMARK_BUCKETS; i++) {
            const MR::FormattedName name("BrPartN%u", i);
            const MR::FormattedName value("BrPartV%u", i);
            mPartNames[i] = makeText(mKits, mWindow, name.c_str(), 48);
            mPartValues[i] = makeText(mKits, mWindow, value.c_str(), 24);
            parts = parts && mPartNames[i] != nullptr && mPartValues[i] != nullptr;
        }
        if (!parts) {
            return false;
        }
        setTextStyle(mTimeName, cRunSmallSize, ink().mSubText, ink().mSubText, 3);
        setTextStyle(mTimeValue, cRunSmallSize, ink().mText, ink().mText, 5);
        setTextStyle(mBudgetName, cRunSmallSize, ink().mSubText, ink().mSubText, 5);
        for (u32 i = 0; i < 2; i++) {
            setTextStyle(mListNames[i], cRunSmallSize, ink().mText, ink().mText, 3);
        }
        for (u32 i = 0; i < NEBULA_BENCHMARK_BUCKETS; i++) {
            setTextStyle(mPartNames[i], cRunSmallSize, ink().mSubText, ink().mSubText, 3);
            setTextStyle(mPartValues[i], cRunSmallSize, ink().mText, ink().mText, 5);
        }
        if (mName == nullptr || mRate == nullptr || mStep == nullptr || mPart == nullptr || mTrack == nullptr ||
            mFill == nullptr || mStop == nullptr || !makeKeyCap(mKits, mWindow, &mKey, "BrKey", cRunLineSize)) {
            return false;
        }
        setTextStyle(mName, cRunTitleSize, ink().mText, ink().mText, 3);
        setTextStyle(mRate, cRunTitleSize, ink().mAccent, ink().mAccent, 5);
        setTextStyle(mStep, cRunLineSize, ink().mSubText, ink().mSubText, 3);
        setTextStyle(mPart, cRunLineSize, ink().mSubText, ink().mSubText, 5);
        setTextStyle(mStop, cRunLineSize, ink().mSubText, ink().mSubText, 3);
        paint(mTrack, cRunTrack, cRunTrack);
        paint(mFill, cRunFill, cRunFill);
        setInfluencedAlphaRecursive(mRoot, 0);
        return true;
    }

    // What the texts show moved on (the frame rate by whole frames; the progress is the bar's alone).
    bool changed(const NebulaBenchmarkState& rState) const {
        return rState.step != mLast.step || rState.steps != mLast.steps || rState.part != mLast.part ||
               rState.showing != mLast.showing || (rState.fps_tenths + 5) / 10 != (mLast.fps_tenths + 5) / 10 ||
               rState.stopping != mLast.stopping || rState.input != mLast.input ||
               strncmp(rState.stage, mLast.stage, sizeof(rState.stage)) != 0;
    }

    // The texts in the played language and the window around them, at the screen's top left.
    void fill() {
        const NebulaBenchmarkState& rState = mLast;
        MR::Text16 text;
        f32 height = 0.0f;
        const f32 wide = NebulaRunPanel::widthOn(mScreenWidth);
        const f32 inner = wide - cRunPad * 2.0f;
        const f32 left = -wide * 0.5f + cRunPad;
        const f32 right = wide * 0.5f - cRunPad;

        // The frame rate once the stage shows, else Loading; nothing once stopped.
        f32 rateWidth = 0.0f;
        const u32 fps = (rState.fps_tenths + 5) / 10;
        if (rState.stopping != 0) {
            text.room(1)[0] = 0;
        } else if (rState.showing == 0) {
            translateLine(text, "LOADING", false);
        } else if (fps > 0) {
            const MR::FormattedName rate("%u FPS", static_cast< unsigned >(fps));
            translateLine(text, rate.c_str(), false);
        } else {
            text.room(1)[0] = 0;
        }
        setText(mRate, text.c_str());
        measure(mRate, 4000.0f, &rateWidth, &height);
        // The stage, in the room the frame rate leaves: narrower, then cut short.
        if (rState.stage[0] != 0) {
            getStageName(text, rState.stage);
        } else {
            translateLine(text, "BENCHMARK", false);
        }
        const f32 nameRoom = inner - (rateWidth > 0.0f ? rateWidth + cRunSideGap : 0.0f);
        const f32 nameWidth = cutLine(mName, text.c_str(), nameRoom);
        mName->mScale = uniform(scaleOf(nameWidth, nameRoom));

        // The step and what it measures.
        const MR::FormattedName stepLine("STEP %u OF %u", static_cast< unsigned >(rState.step), static_cast< unsigned >(rState.steps));
        translateLine(text, stepLine.c_str(), false);
        f32 stepWidth = 0.0f;
        setText(mStep, text.c_str());
        measure(mStep, 4000.0f, &stepWidth, &height);
        translateLine(text, NebulaRunParts::name(rState.part), false);
        const f32 partRoom = inner - stepWidth - cRunSideGap;
        const f32 partWidth = cutLine(mPart, text.c_str(), partRoom);
        mPart->mScale = uniform(scaleOf(partWidth, partRoom));

        // How to stop it: the key and Stop; on a touch screen, Back in words; once stopped, Stopping.
        const bool touch = rState.input == NEBULA_SETTINGS_INPUT_TOUCH;
        const bool key = rState.stopping == 0 && !touch;
        fillKeyCap(mKey, key ? KeyBack : -1, rState.input);
        translateLine(text, rState.stopping != 0 ? "STOPPING" : touch ? "PRESS BACK TO STOP" : "STOP", false);
        const f32 stopRoom = inner - (key ? mKey.mWidth + cRunKeyGap : 0.0f);
        const f32 stopWidth = cutLine(mStop, text.c_str(), stopRoom);
        mStop->mScale = uniform(scaleOf(stopWidth, stopRoom));

        // The stop's row is as tall as its controller badge, its keyboard key, or its capitals when it is words alone.
        // Stopping keeps the row's height, so the window does not move when the key leaves it.
        const f32 lineCaps = cRunLineSize * cCapHeight;
        if (key) {
            mStopRow = mKey.mBadgeCount > 0 ? cRunLineSize * cBadgeScale
                       : mKey.mKeyIcon      ? cRunLineSize * 1.3f * cKeyGlyphInk
                                            : lineCaps;
        } else if (touch || mStopRow <= 0.0f) {
            mStopRow = lineCaps;
        }
        fillGraphWords(wide);
        const NebulaRunPanel::Layout& rAt = mPlaces;
        mShadow->mSize = Ui::Size(rAt.mCard.mWidth, rAt.mCard.mHeight);
        mPanel->mSize = Ui::Size(rAt.mCard.mWidth, rAt.mCard.mHeight);
        mShadow->mTranslate = Vec3f(4.0f, -4.0f, 0.0f);
        mName->mTranslate = Vec3f(left, textCentre(rAt.mTitle.mMiddle, cRunTitleSize), 0.0f);
        mRate->mTranslate = Vec3f(right, textCentre(rAt.mTitle.mMiddle, cRunTitleSize), 0.0f);
        mStep->mTranslate = Vec3f(left, textCentre(rAt.mStep.mMiddle, cRunLineSize), 0.0f);
        mPart->mTranslate = Vec3f(right, textCentre(rAt.mStep.mMiddle, cRunLineSize), 0.0f);
        const NebulaRunGraph::Box& rBar = rAt.mProgress;
        shape(mTrack, 0.0f, rBar.mTop - rBar.mHeight * 0.5f, rBar.mWidth, rBar.mHeight, rBar.mHeight * 0.5f);
        const f32 stopY = rAt.mStop.mTop - rAt.mStop.mHeight * 0.5f;
        if (key) {
            placeKeyCap(mKey, left, stopY);
        }
        mStop->mTranslate = Vec3f(left + (key ? mKey.mWidth + cRunKeyGap : 0.0f), textCentre(stopY, cRunLineSize), 0.0f);
        // The window's top left at the screen's margins.
        mWindow->mTranslate = Vec3f(-mScreenWidth * 0.5f + cMargin + rAt.mCard.mWidth * 0.5f,
                                    mScreenHeight * 0.5f - cMargin - rAt.mCard.mHeight * 0.5f, 0.0f);
    }

    // The line's and the two lists' words that stay, and the panel's places, which follow how wide they are.
    void fillGraphWords(f32 wide) {
        static const char* const cLists[2] = {"PROCESSOR", "GRAPHICS CARD"};
        static const char* const cParts[NEBULA_BENCHMARK_BUCKETS] = {"GAME THREAD", "RENDER THREAD", "AUDIO", "SCENE",
                                                                     "RAY TRACING", "PICTURE EFFECTS", "SCREEN OUTPUT"};
        MR::Text16 text;
        f32 height = 0.0f;
        NebulaRunPanel::Words words = {cCapHeight, mStopRow, 0.0f, 0.0f};
        translateLine(text, "60 FPS", false);
        setText(mBudgetName, text.c_str());
        measure(mBudgetName, 4000.0f, &words.mBudget, &height);
        // A time's widest words, so that a part's name never moves with its time; fillTimes writes the time over them.
        translateLine(text, "888.8 MS", false);
        setText(mPartValues[0], text.c_str());
        measure(mPartValues[0], 4000.0f, &words.mTime, &height);
        NebulaRunPanel::place(mPlaces, wide, words);

        translateLine(text, "FRAME RATE", false);
        setText(mTimeName, text.c_str());
        const NebulaRunGraph::Box& rTime = mPlaces.mTime.mInk;
        mTimeName->mTranslate = Vec3f(rTime.mLeft, textCentre(mPlaces.mTime.mMiddle, cRunSmallSize), 0.0f);
        mTimeValue->mTranslate = Vec3f(rTime.right(), textCentre(mPlaces.mTime.mMiddle, cRunSmallSize), 0.0f);
        for (u32 i = 0; i < 2; i++) {
            const NebulaRunPanel::Line& rList = mPlaces.mLists[i];
            translateLine(text, cLists[i], false);
            const f32 width = cutLine(mListNames[i], text.c_str(), rList.mInk.mWidth);
            mListNames[i]->mScale = uniform(scaleOf(width, rList.mInk.mWidth));
            mListNames[i]->mTranslate = Vec3f(rList.mInk.mLeft, textCentre(rList.mMiddle, cRunSmallSize), 0.0f);
        }
        for (u32 i = 0; i < NEBULA_BENCHMARK_BUCKETS; i++) {
            const NebulaRunPanel::Line& rPart = mPlaces.mParts[i];
            translateLine(text, cParts[i], false);
            const f32 width = cutLine(mPartNames[i], text.c_str(), mPlaces.mPartRoom);
            mPartNames[i]->mScale = uniform(scaleOf(width, mPlaces.mPartRoom));
            mPartNames[i]->mTranslate = Vec3f(rPart.mInk.mLeft, textCentre(rPart.mMiddle, cRunSmallSize), 0.0f);
            mPartValues[i]->mTranslate = Vec3f(rPart.mInk.right(), textCentre(rPart.mMiddle, cRunSmallSize), 0.0f);
        }
    }

    // A time in words; nothing for one that is not known.
    void setTime(TextBox* pBox, f32 ms) {
        MR::Text16 text;
        if (ms < 0.0f) {
            text.room(1)[0] = 0;
        } else if (ms < 9.995f) {
            const MR::FormattedName value("%.2f MS", static_cast< double >(ms));
            translateLine(text, value.c_str(), false);
        } else {
            const MR::FormattedName value("%.1f MS", static_cast< double >(ms));
            translateLine(text, value.c_str(), false);
        }
        setText(pBox, text.c_str());
    }

    void fillTimes(const NebulaBenchmarkState& rState) {
        // The last second's rate, as the title's, to a tenth: the line beside it is the moments it is made of.
        MR::Text16 text;
        text.room(1)[0] = 0;
        if (rState.stopping == 0 && rState.fps_tenths > 0) {
            const MR::FormattedName value("%u.%u FPS", static_cast< unsigned >(rState.fps_tenths / 10),
                                          static_cast< unsigned >(rState.fps_tenths % 10));
            translateLine(text, value.c_str(), false);
        }
        setText(mTimeValue, text.c_str());
        for (u32 i = 0; i < NEBULA_BENCHMARK_BUCKETS; i++) {
            setTime(mPartValues[i], rState.bucket_ms[i]);
        }
    }

    // The line and the bars of this step; a bar goes a share of the way to its time each step.
    void drawTimes(const NebulaBenchmarkState& rState) {
        for (u32 i = 0; i < NEBULA_BENCHMARK_BUCKETS; i++) {
            const f32 to = rState.bucket_ms[i] > 0.0f ? rState.bucket_ms[i] : 0.0f;
            mBars[i] += (to - mBars[i]) * cRunFollow;
        }
        mGraph->mQuads.clear();
        NebulaRunGraph::line(mGraph->mQuads, mPlaces.mPlot, rState.frame_ms, NEBULA_BENCHMARK_COLUMNS);
        const f32 most = NebulaRunGraph::barsMs(mBars);
        for (u32 i = 0; i < NEBULA_BENCHMARK_BUCKETS; i++) {
            NebulaRunGraph::bar(mGraph->mQuads, mPlaces.mBars[i], mBars[i], most, NebulaRunGraph::isCpu(i));
        }
        const f32 budget = NebulaRunGraph::lineY(mPlaces.mPlot, NebulaRunGraph::cTargetFps,
                                                 NebulaRunGraph::plotFps(rState.frame_ms, NEBULA_BENCHMARK_COLUMNS));
        mBudgetName->mTranslate =
            Vec3f(mPlaces.mBudget.right(), textCentre(NebulaRunPanel::budgetMiddle(mPlaces, budget, cCapHeight), cRunSmallSize), 0.0f);
    }

    bool mBuilt;
    NebulaPaneKit mModalKit;  // SysInfoWindow: the quit question's window and its shadow
    NebulaPaneKit mTextKit;
    NebulaPaneKit mWindowKit;
    Kits mKits;
    Pane* mRoot;
    Pane* mWindow;
    Window* mShadow;
    Window* mPanel;
    TextBox* mName;
    TextBox* mRate;
    TextBox* mStep;
    TextBox* mPart;
    Window* mTrack;
    Window* mFill;
    TextBox* mStop;
    KeyCap mKey;
    f32 mShown;  // the progress the bar shows, 0 to 1, never going back
    s32 mFrame;  // frames since it appeared (0: not shown)
    f32 mScreenWidth;  // the screen it was laid out for
    f32 mScreenHeight;
    f32 mStopRow;  // the stop row's height: its key's while one was shown
    bool mHave;  // mLast holds what the texts show
    RunGraphPane* mGraph;
    TextBox* mTimeName;
    TextBox* mTimeValue;
    TextBox* mBudgetName;
    TextBox* mListNames[2];
    TextBox* mPartNames[NEBULA_BENCHMARK_BUCKETS];
    TextBox* mPartValues[NEBULA_BENCHMARK_BUCKETS];
    f32 mBars[NEBULA_BENCHMARK_BUCKETS];  // the times the bars show
    NebulaRunPanel::Layout mPlaces;
    s32 mTimesAge;  // steps until the times' words are written again
    NebulaBenchmarkState mLast;
};

namespace {
    NebulaBenchmarkScreen* sBenchmarkScreen = nullptr;
    u8 sBenchmarkCover = 0;  // the run's cover (NebulaBenchmarkState::cover) this frame
};  // namespace

namespace NebulaBenchmarkPanel {
    void init() {
        NebulaArena::CurrentScope home(Arenas::permanent());
        sBenchmarkScreen = new NebulaBenchmarkScreen();
        sBenchmarkScreen->initWithoutIter();
    }

    void update() {
        if (sBenchmarkScreen == nullptr || !sBenchmarkScreen->isBuilt()) {
            return;
        }
        const NebulaHostServices* const pHost = nebula_host();
        NebulaBenchmarkState state;
        const bool running = pHost->benchmark_state != nullptr && pHost->benchmark_state(pHost->user, &state) != 0;
        if (running) {
            state.stage[sizeof(state.stage) - 1] = 0;
        }
        sBenchmarkCover = running ? static_cast< u8 >(state.cover < 255 ? state.cover : 255) : 0;
        sBenchmarkScreen->step(running ? &state : nullptr);
    }

    void draw() {
        // The run's cover over the game and under the panel: a step's settings change under full black.
        if (sBenchmarkCover != 0) {
            MR::setupScreen2D();
            MR::drawScreenColor(Color8(0, 0, 0, sBenchmarkCover));
        }
        if (sBenchmarkScreen != nullptr) {
            sBenchmarkScreen->drawScreen();
        }
    }
};  // namespace NebulaBenchmarkPanel

namespace MR {
    u32 checkSettingsFit() {
        if (sScreen == nullptr || !sScreen->isShown()) {
            nebula_log("settings fit: the menu is not open\n");
            return 0xffffffffu;
        }
        NebulaSettingsView view;
        NebulaHost::settingsView(&view);
        const u32 pages = view.page_count;
        const u32 page = view.page;
        u32 cut = 0;
        u32 over = 0;
        u32 languages = 0;
        for (u32 p = 0; p < pages; p++) {
            NebulaHost::settingsInput(NEBULA_SETTINGS_SELECT_PAGE, static_cast< s32 >(p));
            NebulaHost::settingsView(&view);
            languages = 0;
            for (const char* pLanguage = NebulaText::checkLanguage(0); pLanguage != nullptr;
                 pLanguage = NebulaText::checkLanguage(static_cast< s32 >(++languages))) {
                u32 pageCut = 0;
                u32 pageOver = 0;
                sScreen->checkFit(view, &pageCut, &pageOver);
                nebula_log("settings fit: %s, %s: %u cut, %u over\n", view.pages[p], pLanguage, pageCut, pageOver);
                cut += pageCut;
                over += pageOver;
            }
        }
        NebulaText::checkLanguage(-1);
        NebulaHost::settingsInput(NEBULA_SETTINGS_SELECT_PAGE, static_cast< s32 >(page));
        NebulaHost::settingsView(&view);
        sScreen->endFitCheck(view);
        nebula_log("settings fit: %u pages in %u languages, %u cut, %u over\n", pages, languages, cut, over);
        return over;
    }
}  // namespace MR
