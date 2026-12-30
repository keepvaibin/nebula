// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/ui/menu_steps.h"

#include "galaxy/mod_log.h"
#include "galaxy/render/host_window.h"
#include "galaxy/render_api.h"
#include "galaxy/ui/settings_tabs.h"

#include <algorithm>
#include <array>
#include <charconv>

namespace galaxy::ui {
namespace {

using render::NativeSettingsFooter;
using render::NativeSettingsInput;
using render::NativeSettingsView;

// A button shown unavailable has '-' before its word: no player can press it.
constexpr char kUnavailable = '-';
// Asked only of a menu the game draws: the first view hands the drawing to the game, which is the game's to ask for.
constexpr std::string_view kNotDrawn = "the menu is open and the game does not draw it yet";
// The text ids of the footer's own words.
constexpr std::string_view kApply = "SettingsApply";
constexpr std::string_view kBack = "SettingsBack";
constexpr std::string_view kUndo = "SettingsHintUndo";

constexpr std::array<std::string_view, static_cast<std::size_t>(SettingsWindow::Count)> kWindows = {
    "none", "leave", "joy_con", "arrange", "keep_display", "restart", "download", "mod_question", "benchmark", "calibration",
    "capture", "text"};
constexpr std::array<std::string_view, static_cast<std::size_t>(SettingsScreen::Count)> kScreens = {
    "none", "mod_offer", "mod_install", "import_result", "mod_crash", "mod_common", "consent", "mod_log", "mod_page",
    "importing", "save_ask", "save_writing", "mod_stack", "mod_link", "mod_download", "mod_page"};
constexpr std::array<std::string_view, kSettingsTabCount> kPages = {"display", "graphics", "controls", "audio", "general", "mods", "system", "advanced",
                                                                    "accessibility"};
static_assert(kPages[kSettingsTabMods] == "mods" && kPages[kSettingsTabAdvanced] == "advanced" && kPages[kSettingsTabAccessibility] == "accessibility");

bool digit(char c) { return c >= '0' && c <= '9'; }

std::vector<std::string_view> split(std::string_view text, char at) {
    std::vector<std::string_view> out;
    for (std::size_t from = 0u;;) {
        const std::size_t to = text.find(at, from);
        out.push_back(text.substr(from, to == std::string_view::npos ? to : to - from));
        if (to == std::string_view::npos) return out;
        from = to + 1u;
    }
}

// Whether what the menu shows is the test's `wanted`: a word of the host's by its id (with or without what is in
// brackets after it, "LOG (2)", as the menu looks them up), a text the game's words give (a Mods. row, already in the
// played language) by its id, or a name as it reads.
bool same(std::string_view wanted, std::string_view shown) {
    if (shown.empty()) return false;
    if (wanted == shown || wanted == host_word_id(shown)) return true;
    if (const std::size_t aside = shown.rfind(" ("); shown.back() == ')' && aside != std::string_view::npos && aside != 0u &&
                                                     wanted == host_word_id(shown.substr(0u, aside))) {
        return true;
    }
    if (wanted.find('.') == std::string_view::npos) return false;
    const std::string words = modlog::row_words(std::string(wanted).c_str(), {}, {});
    return !words.empty() && words == shown;
}

std::string shown_now(const NativeSettingsView& view, const MenuState& state) {
    std::string out = "the menu is at \"" + std::string(menu_place(state.flow, view.open, state.tab)) + "\"";
    if (!view.open) return out;
    out += view.rows.empty() ? "; it has no rows" : "; its rows:";
    for (std::size_t i = 0u; i < view.rows.size(); ++i) {
        const auto& row = view.rows[i];
        out += i == 0u ? " " : ", ";
        if (i == view.selected) out += '>';
        out += '[';
        if (row.heading) out += "title ";
        if (i < state.row_keys.size() && !state.row_keys[i].empty()) out += state.row_keys[i] + " ";
        out += '"' + row.label + '"';
        if (!row.value.empty()) out += (row.buttons ? " buttons \"" : " = \"") + row.value + '"';
        out += ']';
    }
    if (view.locked && view.footer != NativeSettingsFooter::None) {
        if (view.footer == NativeSettingsFooter::Page) {
            out += "; its footer: \"";
            out += kApply;
            out += "\", \"";
            out += kBack;
            out += '"';
            return out;
        }
        out += "; its footer: \"";
        out += !view.footer_word.empty() ? std::string_view(view.footer_word) : view.footer == NativeSettingsFooter::Done ? kApply : kBack;
        out += '"';
    }
    return out;
}

// The footer's key that has the word `wanted`; false for none of its words. Its own words are the game's
// (NebulaSettingsMenu.cpp), a screen's word is a host word.
bool footer_input(const NativeSettingsView& view, std::string_view wanted, NativeSettingsInput& input) {
    const auto has = [&view, wanted](std::string_view own) {
        return view.footer_word.empty() ? wanted == own : same(wanted, view.footer_word);
    };
    switch (view.footer) {
    case NativeSettingsFooter::Done: input = NativeSettingsInput::Apply; return has(kApply);
    case NativeSettingsFooter::Back: input = NativeSettingsInput::Close; return has(kBack);
    case NativeSettingsFooter::None: return false;
    case NativeSettingsFooter::Page: break;
    }
    if (wanted == kApply) input = NativeSettingsInput::Apply;
    else if (wanted == kUndo) input = NativeSettingsInput::Revert;
    else if (wanted == kBack) input = NativeSettingsInput::Close;
    else return false;
    return true;
}

// The place of `wanted` among a row's buttons; -1 for none, or for one shown unavailable.
int button_at(const render::NativeSettingsViewRow& row, std::string_view wanted) {
    if (!row.buttons) return -1;
    const std::vector<std::string_view> words = split(row.value, '|');
    for (std::size_t i = 0u; i < words.size(); ++i) {
        if (!words[i].empty() && words[i].front() != kUnavailable && same(wanted, words[i])) return static_cast<int>(i);
    }
    return -1;
}

bool press(const NativeSettingsView& view, std::string_view wanted) {
    int row = -1;
    if (view.selected < view.rows.size() && button_at(view.rows[view.selected], wanted) >= 0) row = static_cast<int>(view.selected);
    for (std::size_t i = 0u; row < 0 && i < view.rows.size(); ++i) {
        if (button_at(view.rows[i], wanted) >= 0) row = static_cast<int>(i);
    }
    if (row < 0) {
        NativeSettingsInput input{};
        if (!footer_input(view, wanted, input)) return false;
        render::native_settings_input(input, 0);
        return true;
    }
    render::native_settings_input(NativeSettingsInput::SelectRow, row);
    // Looked at again on the selected row: an import or a download can have made the page anew in between.
    const NativeSettingsView now = render::native_settings_view();
    const int at = now.selected < now.rows.size() ? button_at(now.rows[now.selected], wanted) : -1;
    if (at < 0) return false;
    render::native_settings_input(NativeSettingsInput::Press, at);
    return true;
}

MenuStepAnswer wrong(std::string_view step, const char* why) {
    return {MenuStepResult::Wrong, "\"" + std::string(step) + "\": " + why};
}

}  // namespace

std::string host_word_id(std::string_view word) {
    std::string id = "S.";
    for (std::size_t i = 0u; i < word.size();) {
        if (!digit(word[i])) {
            id += word[i] == ' ' ? '_' : word[i];
            ++i;
            continue;
        }
        while (i < word.size() && (digit(word[i]) || (word[i] == '.' && i + 1u < word.size() && digit(word[i + 1u])))) ++i;
        id += '#';
    }
    return id;
}

std::string_view menu_place(const SettingsFlow& flow, bool open, unsigned tab) noexcept {
    if (!open) return "closed";
    if (flow.window != SettingsWindow::None) return kWindows[static_cast<std::size_t>(flow.window)];
    if (flow.screen != SettingsScreen::None) return kScreens[static_cast<std::size_t>(flow.screen)];
    return tab < kPages.size() ? kPages[tab] : std::string_view("page");
}

MenuStepAnswer menu_step(std::string_view step) {
    const std::vector<std::string_view> words = split(step, '\t');
    const std::string_view verb = words[0];
    if (verb == "menu") {
        unsigned page = 0u;
        if (words.size() != 2u || std::from_chars(words[1].data(), words[1].data() + words[1].size(), page).ec != std::errc{} ||
            page >= kPages.size()) {
            return wrong(step, "menu takes a page's number");
        }
        const bool open = render::native_settings_overlay_visible();
        const MenuState state = menu_state();
        // A question that comes with the page (a crashed mod's, a mod's code) is what the test's next step is for.
        if (open && state.drawn && state.tab == page) return {MenuStepResult::Done, {}};
        // A question on another page is never opened past: it waits for its own step.
        if (!settings_locked(state.flow) && !(open && state.tab == page)) render::host_window::open_native_settings(page);
        return {MenuStepResult::NotYet, state.drawn ? shown_now(render::native_settings_view(), menu_state()) : std::string(kNotDrawn)};
    }
    const bool waits = verb == "wait";
    const bool two = words.size() == 2u && !words[1].empty();
    const bool three = words.size() == 3u && !words[2].empty();
    const bool known = (verb == "choose" && three && !words[1].empty()) ||
                       (verb == "select" && three && (words[1] == "mod" || words[1] == "row")) || (verb == "press" && two) ||
                       (verb == "answer" && two && (words[1] == "yes" || words[1] == "no" || words[1] == "other")) ||
                       (waits && ((three && (words[1] == "screen" || words[1] == "row" || words[1] == "button")) || (two && words[1] == "closed"))) ||
                       (verb == "shown" && words.size() == 1u);
    if (!known) return wrong(step, "no such menu step");
    if (waits && words[1] == "screen" && std::find(kWindows.begin() + 1, kWindows.end(), words[2]) == kWindows.end() &&
        std::find(kScreens.begin() + 1, kScreens.end(), words[2]) == kScreens.end() &&
        std::find(kPages.begin(), kPages.end(), words[2]) == kPages.end()) {
        return wrong(step, "no such screen");
    }

    MenuState state = menu_state();
    if (!render::native_settings_overlay_visible()) {
        return {waits && words[1] == "closed" ? MenuStepResult::Done : MenuStepResult::NotYet, "the menu is closed"};
    }
    if (!state.drawn) return {MenuStepResult::NotYet, std::string(kNotDrawn)};
    const NativeSettingsView view = render::native_settings_view();
    state = menu_state();
    bool done = false;
    if (waits) {
        if (words[1] == "screen") done = menu_place(state.flow, view.open, state.tab) == words[2];
        if (words[1] == "row") {
            done = std::any_of(view.rows.begin(), view.rows.end(), [&](const auto& row) { return same(words[2], row.label); });
        }
        if (words[1] == "button") {
            done = std::any_of(view.rows.begin(), view.rows.end(), [&](const auto& row) { return button_at(row, words[2]) >= 0; });
        }
    } else if (verb == "answer") {
        if (state.flow.window != SettingsWindow::None) {
            render::native_settings_input(words[1] == "yes"  ? NativeSettingsInput::Apply
                                          : words[1] == "no" ? NativeSettingsInput::Close
                                                             : NativeSettingsInput::Revert, 0);
            done = true;
        }
    } else if (verb == "select" && state.flow.window == SettingsWindow::None) {
        const std::string key = "mod:" + std::string(words[2]);
        for (std::size_t i = 0u; i < view.rows.size() && !done; ++i) {
            if (view.rows[i].heading) continue;
            done = words[1] == "mod" ? i < state.row_keys.size() && state.row_keys[i] == key : same(words[2], view.rows[i].label);
            if (done) render::native_settings_input(NativeSettingsInput::SelectRow, static_cast<int>(i));
        }
    } else if (verb == "choose" && state.flow.window == SettingsWindow::None) {
        for (std::size_t i = 0u; i < view.rows.size(); ++i) {
            const auto& row = view.rows[i];
            if (row.heading || row.buttons || !same(words[1], row.label)) continue;
            done = same(words[2], row.value);
            if (done) break;
            // One value a frame, looked at again before the next: a row that has no such value never is done, and says what it shows.
            render::native_settings_input(NativeSettingsInput::SelectRow, static_cast<int>(i));
            render::native_settings_input(NativeSettingsInput::Change, 1);
            break;
        }
    } else if (verb == "press" && state.flow.window == SettingsWindow::None) {
        done = press(view, words[1]);
    }
    return {done ? MenuStepResult::Done : MenuStepResult::NotYet, done ? std::string() : shown_now(view, state)};
}

}  // namespace galaxy::ui
