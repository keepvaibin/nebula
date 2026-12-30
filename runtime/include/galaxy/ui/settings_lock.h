// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <array>
#include <cstddef>

// The settings menu's lock: what is up over its page, what the keys that no window or screen takes itself do then, and
// what a screen of its own shows in the pages' buttons' place and in the footer. One place for the rules
// (native_settings.cpp asks it for every key and every view; settings_lock_tests.cpp walks every state and input).
namespace galaxy::ui {

// A window over the page: it takes its own keys first (a question's answers, a binding's input, a text's characters).
enum class SettingsWindow : unsigned {
    None,
    Leave,        // changes not applied: apply, discard or stay?
    JoyCon,       // Pair Joy-Con
    Arrange,      // the on-screen controls being placed
    KeepDisplay,  // keep the new display? (it counts down)
    Restart,      // restart now? (the mods', a diagnostics run's)
    Vendor,       // DLSS or XeSS: download, license, progress, restart
    ModQuestion,  // a mod's ABOUT, REMOVE or FORGET
    Benchmark,    // the benchmark's questions and results
    Calibration,  // the HDR calibration
    Capture,      // a binding waits for its input
    Text,         // a mod's text or number option being typed
    Count,
};

// A screen of its own in the page's place: its rows are its own, and it is left by its own answer.
enum class SettingsScreen : unsigned {
    None,
    ModOffer,         // a mod offers a save file: pick one, replace or keep
    ModInstall,       // a mod asks to install another
    ModImportResult,  // what an import did
    ModCrash,         // a mod's code crashed the last run: keep it off?
    ModCommon,        // a library under two mods' faults
    ModConsent,       // a mod's code and permissions: allow?
    ModLog,           // the mod log
    ModPage,          // a mod's page (its options, needs, buttons)
    ModImporting,     // a mod being imported, or the file dialog open for one
    SaveAsk,          // a save import read or asked about
    SaveWriting,      // a save import being written (the game starts again after it)
    ModStack,         // a mod proposes a mod list: apply it and restart?
    ModLink,          // a one-click link: download this mod?
    ModFetch,         // its download, which can be stopped
    ModSettings,      // a mod's Settings page: its options as a draft, with Apply and Back
    Count,
};

struct SettingsFlow {
    SettingsWindow window = SettingsWindow::None;
    SettingsScreen screen = SettingsScreen::None;
    bool row_buttons = false;  // the selected row has buttons of its own
};

[[nodiscard]] constexpr bool settings_locked(const SettingsFlow& flow) noexcept {
    return flow.window != SettingsWindow::None || flow.screen != SettingsScreen::None;
}

// The menu's keys, a controller's as the keys they stand for (settings_pad: View+Menu F1, LB and RB the pages, Y Enter,
// X Backspace, B and Menu Escape, A Accept).
enum class SettingsKey : unsigned { F1, Tab, PageBack, PageOn, Enter, Backspace, Escape, Space, Accept, Up, Down, Left, Right, Count };

// What a key does once the windows and the screens' own rows took what they answer.
enum class SettingsKeyRoute : unsigned {
    Page,    // the page's own: Enter applies, Backspace undoes, Escape closes (asking first), the pages turn, rows move
    Ignore,  // nothing
    Rows,    // moves or presses on the screen's rows, as on a page (never Apply, Undo, a page turn or a close)
    Press,   // presses the selected row's selected button (no key routes here now: Space and A press, as Rows)
    Done,    // an import's result: back to the lists
    Back,    // a mod's page or the log: back to the lists
    Cancel,  // a question's safe no: Not now, No, a save import's Cancel
    Close,   // F1: the menu closes (asking first when changes wait)
    Open,    // F1: the menu opens
    Apply,   // a mod's Settings page: its draft applied (Enter, Y)
    Undo,    // a mod's Settings page: its draft dropped; with none, back to the lists (Backspace, X)
    Count,
};

// `open`: the menu shows; `notice`: launcher mode's update notice shows (the menu does not open over it).
[[nodiscard]] constexpr SettingsKeyRoute settings_key_route(const SettingsFlow& flow, SettingsKey key, bool open,
                                                            bool notice) noexcept {
    if (!open) {
        return key != SettingsKey::F1 ? SettingsKeyRoute::Page : notice ? SettingsKeyRoute::Ignore : SettingsKeyRoute::Open;
    }
    if (flow.window != SettingsWindow::None) {
        return SettingsKeyRoute::Ignore;  // its keys were its own; the rest wait for its answer
    }
    using Screen = SettingsScreen;
    const Screen screen = flow.screen;
    if (screen == Screen::None) {
        return key == SettingsKey::F1 ? SettingsKeyRoute::Close : SettingsKeyRoute::Page;
    }
    const bool looks = screen == Screen::ModPage || screen == Screen::ModSettings || screen == Screen::ModLog;  // left with Back
    const bool asks = screen == Screen::ModOffer || screen == Screen::ModInstall || screen == Screen::ModCrash ||
                      screen == Screen::ModCommon || screen == Screen::ModConsent || screen == Screen::ModStack ||
                      screen == Screen::ModLink || screen == Screen::ModFetch;
    const bool busy = screen == Screen::ModImporting || screen == Screen::SaveWriting;
    switch (key) {
    case SettingsKey::F1:
        // Never past the screen: one that only shows something goes back, a question waits for its answer.
        return screen == Screen::ModImportResult ? SettingsKeyRoute::Done : looks ? SettingsKeyRoute::Back : SettingsKeyRoute::Ignore;
    case SettingsKey::Escape:
        return screen == Screen::ModImportResult         ? SettingsKeyRoute::Done
               : looks                                   ? SettingsKeyRoute::Back
               : asks || screen == Screen::SaveAsk       ? SettingsKeyRoute::Cancel
                                                         : SettingsKeyRoute::Ignore;
    case SettingsKey::Backspace:
        if (screen == Screen::ModSettings) return SettingsKeyRoute::Undo;
        return screen == Screen::ModImportResult ? SettingsKeyRoute::Done
               : looks                           ? SettingsKeyRoute::Back
               : asks                            ? SettingsKeyRoute::Cancel
                                                 : SettingsKeyRoute::Ignore;
    case SettingsKey::Enter:
        if (busy) return SettingsKeyRoute::Ignore;
        if (screen == Screen::ModSettings) return SettingsKeyRoute::Apply;  // its footer's Apply shows the key
        // Enter and Y do only what a keycap shows: an import's result's Done, whatever row has the focus (MODQA-066).
        // Elsewhere no keycap shows them, so they do nothing: a question's answer is pressed with Space or A, as its
        // footer's Press says (MODQA-070: Y answered the likely-fault question's Turn it off).
        return screen == Screen::ModImportResult ? SettingsKeyRoute::Done : SettingsKeyRoute::Ignore;
    case SettingsKey::Space:
    case SettingsKey::Accept:
        if (busy) return SettingsKeyRoute::Ignore;
        return screen == Screen::ModImportResult && !flow.row_buttons ? SettingsKeyRoute::Done : SettingsKeyRoute::Rows;
    case SettingsKey::Up:
    case SettingsKey::Down:
        return SettingsKeyRoute::Rows;
    case SettingsKey::Left:
    case SettingsKey::Right:
        return busy ? SettingsKeyRoute::Ignore : SettingsKeyRoute::Rows;
    case SettingsKey::Tab:
    case SettingsKey::PageBack:
    case SettingsKey::PageOn:
    case SettingsKey::Count:
        break;
    }
    return SettingsKeyRoute::Ignore;
}

// The footer's buttons (render_api.h NativeSettingsFooter, nebula_game_api.h NEBULA_SETTINGS_FOOTER_*).
enum class SettingsFooter : unsigned {
    Page,  // Apply and Back
    Done,  // one button with Apply's key
    Back,  // one button with Back's key: back, or a question's safe no
    None,  // none
};

// A screen's look: its place (host words; a name, given by the menu, after them when `named`), its footer and the
// footer's word (empty: Apply's or Back's own).
struct SettingsScreenLook {
    std::array<const char*, 3> crumbs{};
    std::size_t crumb_count = 0u;
    bool named = false;
    SettingsFooter footer = SettingsFooter::Page;
    const char* footer_word = "";
};

[[nodiscard]] constexpr SettingsScreenLook settings_screen_look(SettingsScreen screen) noexcept {
    SettingsScreenLook look;
    const auto set = [&look](const char* a, const char* b, const char* c, bool named, SettingsFooter footer, const char* word) {
        look.crumbs = {a, b, c};
        look.crumb_count = c != nullptr ? 3u : b != nullptr ? 2u : 1u;
        look.named = named;
        look.footer = footer;
        look.footer_word = word;
    };
    switch (screen) {
    case SettingsScreen::ModOffer: set("MODS", nullptr, nullptr, true, SettingsFooter::Back, "NO"); break;
    case SettingsScreen::ModInstall: set("MODS", nullptr, nullptr, true, SettingsFooter::Back, "NOT NOW"); break;
    case SettingsScreen::ModImportResult: set("MODS", "IMPORT", "RESULT", false, SettingsFooter::Done, "DONE"); break;
    case SettingsScreen::ModCrash: set("MODS", nullptr, nullptr, true, SettingsFooter::Back, "NOT NOW"); break;
    case SettingsScreen::ModCommon: set("MODS", nullptr, nullptr, true, SettingsFooter::Back, "NOT NOW"); break;
    case SettingsScreen::ModConsent: set("MODS", "PERMISSIONS", nullptr, false, SettingsFooter::Back, "NOT NOW"); break;
    case SettingsScreen::ModLog: set("MODS", "LOG", nullptr, false, SettingsFooter::Back, ""); break;
    case SettingsScreen::ModPage: set("MODS", nullptr, nullptr, true, SettingsFooter::Back, ""); break;
    case SettingsScreen::ModImporting: set("MODS", "IMPORT", nullptr, false, SettingsFooter::None, ""); break;
    case SettingsScreen::SaveAsk: set("GENERAL", "IMPORT SAVES", nullptr, false, SettingsFooter::Back, "CANCEL"); break;
    case SettingsScreen::SaveWriting: set("GENERAL", "IMPORT SAVES", nullptr, false, SettingsFooter::None, ""); break;
    case SettingsScreen::ModStack: set("MODS", nullptr, nullptr, true, SettingsFooter::Back, "NOT NOW"); break;
    case SettingsScreen::ModLink: set("MODS", "INSTALL", nullptr, false, SettingsFooter::Back, "NOT NOW"); break;
    case SettingsScreen::ModFetch: set("MODS", "INSTALL", nullptr, false, SettingsFooter::Back, "CANCEL"); break;
    case SettingsScreen::ModSettings: set("MODS", nullptr, nullptr, true, SettingsFooter::Page, ""); break;
    case SettingsScreen::None:
    case SettingsScreen::Count: break;
    }
    return look;
}

}  // namespace galaxy::ui
