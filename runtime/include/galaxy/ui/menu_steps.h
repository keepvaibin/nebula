// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "galaxy/ui/settings_lock.h"

#include <string>
#include <string_view>
#include <vector>

// A test's steps in the settings menu (tools/lumacore/luma_test.py, M-178): they name what the player would look for, a
// mod, a row or a button by its text id, never how many presses reach it or what a language calls it. The harness asks
// for a step each frame until it is done, so a screen that holds the game does not hold the test.
namespace galaxy::ui {

enum class MenuStepResult : unsigned {
    NotYet = 0u,  // nothing changed: the menu does not show what the step needs (yet)
    Done = 1u,
    Wrong = 2u,   // no such step: the test is at fault
};

struct MenuStepAnswer {
    MenuStepResult result = MenuStepResult::NotYet;
    std::string shown;  // what the menu shows, for the reason of a step that never is done; why, for Wrong
};

// One step, its words split by tabs:
//   menu <page>            the menu opened on page number <page>
//   select mod <id>        the mod's line in the lists (or on a screen that lists mods) selected
//   select row <text>      the row selected whose label has the text id, or reads <text>
//   press <text>           the button with that text id pressed: the selected row's, another row's, or the footer's
//   choose <row> <value>   the row with that label turned, a step at a time, until it shows the value
//   answer yes|no|other    the question over the page answered: its Enter, its Escape, its Backspace
//   wait screen <name>     that screen, window or page shows (menu_place)
//   wait row <text>        a row with that label shows
//   wait button <text>     a row has that button, and it can be pressed
//   wait closed            the menu is closed
//   shown                  nothing, for what the menu shows
[[nodiscard]] MenuStepAnswer menu_step(std::string_view step);

// The text id of one of the host's own words ("NOT NOW": "S.NOT_NOW", "LOG (2)": "S.LOG_(#)"), as the game's menu looks
// it up (NebulaSettingsMenu.cpp lookUp, tools/nebula_text.py host_id).
[[nodiscard]] std::string host_word_id(std::string_view word);

// Where the menu is: a window's name, else a screen's, else the page's ("mods"); "closed" when it does not show.
[[nodiscard]] std::string_view menu_place(const SettingsFlow& flow, bool open, unsigned tab) noexcept;

// What the menu's steps ask of the menu itself (native_settings.cpp).
struct MenuState {
    bool drawn = false;  // the game draws the menu: the player can answer it
    unsigned tab = 0u;
    SettingsFlow flow;
    std::vector<std::string> row_keys;  // the page's rows by what they are ("mod:<id>"), none on CONTROLS and AUDIO
};
[[nodiscard]] MenuState menu_state();

}  // namespace galaxy::ui
