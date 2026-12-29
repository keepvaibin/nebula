#pragma once

#include "Game/Screen/NebulaAchievementToast.hpp"

// Nebula's settings menu in the game's own look: the quit question's white window over a dimmed screen, the game's
// buttons and message font. Its pages and rows are the host's (NebulaHostServices::settings_view: the settings, the
// draft and its apply), named in the played language. It drops in over anything (F1, View+Menu, Minus+Plus, or the
// pause menu's Settings) and holds the whole game still as the HOME Menu does, its sound and movies with it, until it
// has risen away again. Under a mod's live pause (NebulaSettingsView::scene_live) the scene plays under it instead,
// given no controls.
namespace NebulaSettingsMenu {
    void init();             // GameSystem::initAfterSystemArchiveLoaded
    void update();           // GameSystem::update, once a frame
    void draw();             // GameSystem::draw, over the scene and its wipes
    bool isUp();             // open or opening or closing
    bool isFreezingScene();  // up, and the scene waits (it plays under the menu while isSceneLive)
    bool isSceneLive();      // the scene plays under the menu (a mod's live pause)
    bool isShown();          // drawn this frame (the pointer is drawn over it)
    bool isPointerShown();   // shown, and the pointer drawn over it: not while the keys or a controller move the selection
    void requestOpen();      // the pause menu's Settings
    // For the screenshot's card: the window of the menu or the HOME Menu while one is up (false: none), and the buttons in it
    // (Apply and Back, a question's answers, the HOME Menu's and the launcher's rows), where they stand once it is open; how
    // many of `most`.
    bool getWindow(NebulaScreenshotToast::Box* pBox);
    s32 getButtons(NebulaScreenshotToast::Box* pBoxes, s32 most);
    // A host text (English capitals, as the host's rows give it) in the played language as the menu shows it, into pDst
    // (at most `capacity` units with the terminator); its length. The mod log's host sentences (LumaModLog).
    s32 translateHost(char16_t* pDst, s32 capacity, const char* pText);
};  // namespace NebulaSettingsMenu

namespace MR {
    // The settings fit test (tests/engine/settings-fit, P-162): with the menu open, each of its pages in each language of
    // Nebula's text table laid out in the menu's narrowest window (cMinWindowWidth in its units: a smaller screen or a
    // larger text size scales the whole menu). One log line a page and language with the lines cut short with an
    // ellipsis and those still wider than their room, then the whole; the menu is left as it was. Returns the lines over
    // their room (0 when every one fits), or 0xffffffff when the menu is not open.
    u32 checkSettingsFit();
}  // namespace MR

// The benchmark's run panel at the screen's top left while a run measures (NebulaHostServices::benchmark_state): the
// stage, the frame rate, the step, the run's progress and how to stop it.
namespace NebulaBenchmarkPanel {
    void init();    // GameSystem::initAfterSystemArchiveLoaded
    void update();  // GameSystem::update, once a frame
    void draw();    // GameSystem::draw, over the game's screens
};  // namespace NebulaBenchmarkPanel
