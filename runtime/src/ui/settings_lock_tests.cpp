// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The settings menu's lock (galaxy/ui/settings_lock.h) over every window, every screen of its own and every key: what
// the rules say a key may do there, checked one state and one key at a time. Each planted fault (a rule bent the way the
// menu's old code was) is caught by the same check.
#include "galaxy/ui/settings_lock.h"
#include "galaxy/ui/sentences.h"

#include <cstdio>
#include <cstring>

namespace {
using galaxy::ui::SettingsFlow;
using galaxy::ui::SettingsFooter;
using galaxy::ui::SettingsKey;
using galaxy::ui::SettingsKeyRoute;
using galaxy::ui::SettingsScreen;
using galaxy::ui::SettingsWindow;

using Route = SettingsKeyRoute (*)(const SettingsFlow&, SettingsKey, bool, bool);

const char* const kKeyNames[] = {"F1", "Tab", "Page Up (LB)", "Page Down (RB)", "Enter (Y)", "Backspace (X)", "Escape (B)",
                                 "Space", "Accept (A)", "Up", "Down", "Left", "Right"};
static_assert(sizeof(kKeyNames) / sizeof(kKeyNames[0]) == static_cast<unsigned>(SettingsKey::Count));

bool is(SettingsKey key, std::initializer_list<SettingsKey> keys) {
    for (const SettingsKey k : keys) {
        if (k == key) return true;
    }
    return false;
}

// What may happen: the rules, written out per state and key as the order states them. Returns the failures and, with
// `say`, prints each.
int check(Route route, bool say) {
    int failures = 0;
    const auto fail = [&](const char* what, unsigned window, unsigned screen, bool buttons, unsigned key, SettingsKeyRoute got) {
        ++failures;
        if (say) {
            std::fprintf(stderr, "FAIL: %s (window %u, screen %u, row buttons %d, key %s: route %u)\n", what, window, screen,
                         buttons ? 1 : 0, kKeyNames[key], static_cast<unsigned>(got));
        }
    };
    for (unsigned w = 0; w < static_cast<unsigned>(SettingsWindow::Count); ++w) {
        for (unsigned s = 0; s < static_cast<unsigned>(SettingsScreen::Count); ++s) {
            for (const bool buttons : {false, true}) {
                SettingsFlow flow;
                flow.window = static_cast<SettingsWindow>(w);
                flow.screen = static_cast<SettingsScreen>(s);
                flow.row_buttons = buttons;
                const bool locked = galaxy::ui::settings_locked(flow);
                if (locked != (w != 0u || s != 0u)) fail("locked exactly when a window or a screen is up", w, s, buttons, 0u, {});
                for (unsigned k = 0; k < static_cast<unsigned>(SettingsKey::Count); ++k) {
                    const SettingsKey key = static_cast<SettingsKey>(k);
                    const SettingsKeyRoute got = route(flow, key, true, false);
                    const auto bad = [&](const char* what) { fail(what, w, s, buttons, k, got); };
                    // Nothing locked: the page's own, and F1 closes.
                    if (!locked) {
                        if (got != (key == SettingsKey::F1 ? SettingsKeyRoute::Close : SettingsKeyRoute::Page)) bad("an unlocked page keeps its keys");
                        continue;
                    }
                    // Locked: never the page's (apply, undo, a page turned, a close) and never F1's close or open.
                    if (got == SettingsKeyRoute::Page) bad("a locked menu gives no key to the page behind it");
                    if (got == SettingsKeyRoute::Close || got == SettingsKeyRoute::Open) bad("F1 never closes past a window or a screen");
                    if (is(key, {SettingsKey::Tab, SettingsKey::PageBack, SettingsKey::PageOn}) && got != SettingsKeyRoute::Ignore) {
                        bad("Tab, LB and RB turn no page while locked");
                    }
                    if (w != 0u) {
                        if (got != SettingsKeyRoute::Ignore) bad("a window's keys are its own: what is left does nothing");
                        continue;
                    }
                    const SettingsScreen screen = flow.screen;
                    const bool settings = screen == SettingsScreen::ModSettings;
                    const bool looks = screen == SettingsScreen::ModPage || settings || screen == SettingsScreen::ModLog;
                    const bool asks = screen == SettingsScreen::ModOffer || screen == SettingsScreen::ModInstall ||
                                      screen == SettingsScreen::ModCrash || screen == SettingsScreen::ModCommon ||
                                      screen == SettingsScreen::ModConsent || screen == SettingsScreen::ModStack ||
                                      screen == SettingsScreen::ModLink || screen == SettingsScreen::ModFetch;
                    const bool busy = screen == SettingsScreen::ModImporting || screen == SettingsScreen::SaveWriting;
                    const bool result = screen == SettingsScreen::ModImportResult;
                    if (key == SettingsKey::F1) {
                        const SettingsKeyRoute want = result ? SettingsKeyRoute::Done : looks ? SettingsKeyRoute::Back : SettingsKeyRoute::Ignore;
                        if (got != want) bad("F1 goes back from a screen that shows, and waits on a question");
                    }
                    if (key == SettingsKey::Escape) {
                        const SettingsKeyRoute want = result ? SettingsKeyRoute::Done
                                                      : looks ? SettingsKeyRoute::Back
                                                      : asks || screen == SettingsScreen::SaveAsk ? SettingsKeyRoute::Cancel
                                                                                                  : SettingsKeyRoute::Ignore;
                        if (got != want) bad("Escape and B: Done, Back or the safe no");
                    }
                    if (key == SettingsKey::Backspace) {
                        const SettingsKeyRoute want = settings ? SettingsKeyRoute::Undo
                                                      : result ? SettingsKeyRoute::Done
                                                      : looks ? SettingsKeyRoute::Back
                                                      : asks  ? SettingsKeyRoute::Cancel
                                                              : SettingsKeyRoute::Ignore;
                        if (got != want) bad("Backspace and X undo on a Settings page only, never behind a screen");
                    }
                    if (key == SettingsKey::Enter) {
                        const SettingsKeyRoute want = busy ? SettingsKeyRoute::Ignore : result ? SettingsKeyRoute::Done
                                                      : settings ? SettingsKeyRoute::Apply : SettingsKeyRoute::Ignore;
                        if (got != want) bad("Enter and Y: Done, a Settings page's Apply, else nothing (never a question's answer)");
                    }
                    if (is(key, {SettingsKey::Space, SettingsKey::Accept})) {
                        const SettingsKeyRoute want = busy                ? SettingsKeyRoute::Ignore
                                                      : result && !buttons ? SettingsKeyRoute::Done
                                                                           : SettingsKeyRoute::Rows;
                        if (got != want) bad("Space and A act on the screen's rows");
                    }
                    if (is(key, {SettingsKey::Up, SettingsKey::Down}) && got != SettingsKeyRoute::Rows) bad("up and down move on the screen's rows");
                    if (is(key, {SettingsKey::Left, SettingsKey::Right}) && got != (busy ? SettingsKeyRoute::Ignore : SettingsKeyRoute::Rows)) {
                        bad("left and right on the screen's rows, none while busy");
                    }
                }
            }
        }
    }
    // The menu closed: F1 opens it, unless launcher mode's update notice shows; the rest are the game's.
    for (unsigned k = 0; k < static_cast<unsigned>(SettingsKey::Count); ++k) {
        const SettingsKey key = static_cast<SettingsKey>(k);
        for (const bool notice : {false, true}) {
            const SettingsKeyRoute got = route(SettingsFlow{}, key, false, notice);
            const SettingsKeyRoute want = key != SettingsKey::F1 ? SettingsKeyRoute::Page : notice ? SettingsKeyRoute::Ignore : SettingsKeyRoute::Open;
            if (got != want) fail("closed: F1 opens, never over the update notice", 0u, 0u, false, k, got);
        }
    }
    return failures;
}

int check_looks(bool say) {
    int failures = 0;
    const auto fail = [&](const char* what, unsigned screen) {
        ++failures;
        if (say) std::fprintf(stderr, "FAIL: %s (screen %u)\n", what, screen);
    };
    const auto same = [](const char* a, const char* b) { return a != nullptr && b != nullptr && std::strcmp(a, b) == 0; };
    for (unsigned s = 0; s < static_cast<unsigned>(SettingsScreen::Count); ++s) {
        const SettingsScreen screen = static_cast<SettingsScreen>(s);
        const galaxy::ui::SettingsScreenLook look = galaxy::ui::settings_screen_look(screen);
        if (screen == SettingsScreen::None) {
            if (look.crumb_count != 0u || look.footer != SettingsFooter::Page) fail("a page shows its pages and Apply and Back", s);
            continue;
        }
        if (look.crumb_count == 0u || look.crumb_count + (look.named ? 1u : 0u) > 3u) fail("a screen shows where it is, at most 3 parts", s);
        for (std::size_t i = 0; i < look.crumb_count; ++i) {
            if (look.crumbs[i] == nullptr || *look.crumbs[i] == '\0') fail("each part is a word", s);
        }
        const bool mods = screen != SettingsScreen::SaveAsk && screen != SettingsScreen::SaveWriting;
        if (!same(look.crumbs[0], mods ? "MODS" : "GENERAL")) fail("the first part is the page", s);
        const bool applies = screen == SettingsScreen::ModSettings;
        if ((look.footer == SettingsFooter::Page) != applies) fail("Apply and Back on a mod's Settings page, on no other screen", s);
    }
    const auto look = [](SettingsScreen s) { return galaxy::ui::settings_screen_look(s); };
    if (look(SettingsScreen::ModImportResult).footer != SettingsFooter::Done || !same(look(SettingsScreen::ModImportResult).footer_word, "DONE")) {
        fail("an import's result: [ENTER] DONE", 3u);
    }
    for (const SettingsScreen s : {SettingsScreen::ModLog, SettingsScreen::ModPage}) {
        if (look(s).footer != SettingsFooter::Back || *look(s).footer_word != '\0') fail("the log and a mod's page: [ESC] Back", static_cast<unsigned>(s));
    }
    if (!same(look(SettingsScreen::ModOffer).footer_word, "NO")) fail("an offer: NO", 1u);
    for (const SettingsScreen s : {SettingsScreen::ModInstall, SettingsScreen::ModCrash, SettingsScreen::ModCommon, SettingsScreen::ModConsent,
                                   SettingsScreen::ModStack, SettingsScreen::ModLink}) {
        if (look(s).footer != SettingsFooter::Back || !same(look(s).footer_word, "NOT NOW")) fail("a question: NOT NOW", static_cast<unsigned>(s));
    }
    if (look(SettingsScreen::ModFetch).footer != SettingsFooter::Back || !same(look(SettingsScreen::ModFetch).footer_word, "CANCEL")) {
        fail("a download: CANCEL", static_cast<unsigned>(SettingsScreen::ModFetch));
    }
    if (!look(SettingsScreen::ModPage).named || look(SettingsScreen::ModLog).named) fail("a mod's page is named, the log is not", 8u);
    if (look(SettingsScreen::ModImporting).footer != SettingsFooter::None || look(SettingsScreen::SaveWriting).footer != SettingsFooter::None) {
        fail("nothing to answer while busy", 9u);
    }
    return failures;
}

// The planted faults: each bends one rule the way the menu once did.
SettingsKeyRoute f1_closes(const SettingsFlow& flow, SettingsKey key, bool open, bool notice) {
    if (open && key == SettingsKey::F1) return SettingsKeyRoute::Close;  // F1 past every window (the old menu)
    return galaxy::ui::settings_key_route(flow, key, open, notice);
}
SettingsKeyRoute pages_turn(const SettingsFlow& flow, SettingsKey key, bool open, bool notice) {
    if (open && key == SettingsKey::PageOn) return SettingsKeyRoute::Page;  // RB turns the page under a screen
    return galaxy::ui::settings_key_route(flow, key, open, notice);
}
SettingsKeyRoute enter_applies(const SettingsFlow& flow, SettingsKey key, bool open, bool notice) {
    if (open && flow.screen == SettingsScreen::ModConsent && key == SettingsKey::Enter) return SettingsKeyRoute::Page;  // Y applies
    return galaxy::ui::settings_key_route(flow, key, open, notice);
}
SettingsKeyRoute settings_enter_ignored(const SettingsFlow& flow, SettingsKey key, bool open, bool notice) {
    if (open && flow.screen == SettingsScreen::ModSettings && key == SettingsKey::Enter) return SettingsKeyRoute::Ignore;  // no Apply
    return galaxy::ui::settings_key_route(flow, key, open, notice);
}
SettingsKeyRoute back_undoes(const SettingsFlow& flow, SettingsKey key, bool open, bool notice) {
    if (open && flow.screen == SettingsScreen::ModLog && key == SettingsKey::Backspace) return SettingsKeyRoute::Page;  // X undoes behind the log
    return galaxy::ui::settings_key_route(flow, key, open, notice);
}
SettingsKeyRoute keep_display_leaks(const SettingsFlow& flow, SettingsKey key, bool open, bool notice) {
    if (open && flow.window == SettingsWindow::KeepDisplay && key == SettingsKey::Tab) return SettingsKeyRoute::Page;  // Tab under the countdown
    return galaxy::ui::settings_key_route(flow, key, open, notice);
}
SettingsKeyRoute notice_opens(const SettingsFlow& flow, SettingsKey key, bool open, bool notice) {
    if (!open && key == SettingsKey::F1) return SettingsKeyRoute::Open;  // the menu over the update notice
    return galaxy::ui::settings_key_route(flow, key, open, notice);
}
// MODQA-070: Y pressed the focused answer of a question, though no keycap shows it.
SettingsKeyRoute question_enter_presses(const SettingsFlow& flow, SettingsKey key, bool open, bool notice) {
    if (open && flow.screen == SettingsScreen::ModCommon && flow.row_buttons && key == SettingsKey::Enter) {
        return SettingsKeyRoute::Press;
    }
    return settings_key_route(flow, key, open, notice);
}

// MODQA-066: Enter on a finding's row pressed its button, though Done shows [Enter].
SettingsKeyRoute result_enter_presses(const SettingsFlow& flow, SettingsKey key, bool open, bool notice) {
    if (open && flow.screen == SettingsScreen::ModImportResult && flow.row_buttons && key == SettingsKey::Enter) {
        return SettingsKeyRoute::Press;
    }
    return settings_key_route(flow, key, open, notice);
}

SettingsKeyRoute result_enter_ignored(const SettingsFlow& flow, SettingsKey key, bool open, bool notice) {
    if (open && flow.screen == SettingsScreen::ModImportResult && key == SettingsKey::Enter) return SettingsKeyRoute::Ignore;  // no [ENTER] Done
    return galaxy::ui::settings_key_route(flow, key, open, notice);
}
SettingsKeyRoute question_escape_backs(const SettingsFlow& flow, SettingsKey key, bool open, bool notice) {
    if (open && flow.screen == SettingsScreen::ModCrash && key == SettingsKey::Escape) return SettingsKeyRoute::Ignore;  // no safe no
    return galaxy::ui::settings_key_route(flow, key, open, notice);
}
}  // namespace

// A screen's text a sentence a line (MODQA-069): Latin stops with a space after them, the full-width ones, a name's
// own dots kept.
int check_sentences() {
    using galaxy::ui::sentences_of;
    int failures = 0;
    const auto want = [&failures](const std::string& text, const std::vector<std::string>& lines) {
        if (sentences_of(text) != lines) {
            std::fprintf(stderr, "FAIL: the sentences of \"%s\"\n", text.c_str());
            ++failures;
        }
    };
    want("qabadlib's code failed under the calls of two mods, a and b, so the fault is likely in qabadlib. Both are off; "
         "qabadlib stays on. Here you can turn qabadlib off, or turn a and b on again.",
         {"qabadlib's code failed under the calls of two mods, a and b, so the fault is likely in qabadlib.",
          "Both are off; qabadlib stays on.", "Here you can turn qabadlib off, or turn a and b on again."});
    want("Mod v1.2.3 failed!  Again? Yes", {"Mod v1.2.3 failed!", "Again?", "Yes"});
    want("\xE6\x97\xA5\xE3\x80\x82\xE6\x9C\xAC\xEF\xBC\x9F", {"\xE6\x97\xA5\xE3\x80\x82", "\xE6\x9C\xAC\xEF\xBC\x9F"});
    want("One sentence.", {"One sentence."});
    want("", {});
    return failures;
}

int main() {
    int failures = check(&galaxy::ui::settings_key_route, true) + check_looks(true) + check_sentences();
    struct Plant {
        const char* name;
        Route route;
    };
    const Plant plants[] = {
        {"F1 closes past a window", &f1_closes},
        {"RB turns the page under a screen", &pages_turn},
        {"Y applies under the consent question", &enter_applies},
        {"X undoes the page's changes behind the log", &back_undoes},
        {"Enter does not apply on a mod's Settings page", &settings_enter_ignored},
        {"Tab reaches the page under the display's countdown", &keep_display_leaks},
        {"F1 opens the menu over the update notice", &notice_opens},
        {"Enter does nothing on an import's result", &result_enter_ignored},
        {"Enter presses a finding's button on an import's result", &result_enter_presses},
        {"Y presses the likely-fault question's focused answer", &question_enter_presses},
        {"Escape gives the crash question no answer", &question_escape_backs},
    };
    for (const Plant& plant : plants) {
        const int caught = check(plant.route, false);
        if (caught == 0) {
            std::fprintf(stderr, "FAIL: the planted fault \"%s\" is not caught\n", plant.name);
            ++failures;
        }
    }
    if (failures != 0) {
        std::fprintf(stderr, "settings lock tests FAILED (%d)\n", failures);
        return 1;
    }
    std::puts("settings lock tests passed");
    return 0;
}
