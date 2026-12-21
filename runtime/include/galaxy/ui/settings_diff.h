// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// What a page's rows say now against what they said before the player changed them: the rows to mark as changed, and the
// list the leave question shows (every change with its value before and now), a page of it at a time.

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::ui {

// A row's text as a page shows it.
struct SettingLine {
    enum Words : unsigned { kLabelName = 1u, kValueName = 2u, kInputs = 4u };  // shown as they are, not translated
    std::string key;    // names the row across rebuilds; empty: its label does
    std::string label;
    std::string value;
    unsigned at = 0u;   // a slider's step
    unsigned words = 0u;
    bool setting = true;  // false: a heading, a row of buttons, a line to read
};

struct SettingChange {
    std::string label, before, now;
    unsigned words = 0u;
    friend bool operator==(const SettingChange&, const SettingChange&) = default;
};

// The line of `lines` that is `line`'s row: of its key, else the one of its label, the `nth` (from 0) of them.
[[nodiscard]] inline const SettingLine* same_setting(const std::vector<SettingLine>& lines, const SettingLine& line, std::size_t nth) {
    for (const SettingLine& other : lines) {
        if (!other.setting || other.key != line.key || other.label != line.label) continue;
        if (nth-- == 0u) return &other;
    }
    return nullptr;
}

// For each of `now`'s lines whether the player changed it: another value than `before`'s row has. A row that is only there
// because of another's change is no change of its own.
[[nodiscard]] inline std::vector<bool> changed_lines(const std::vector<SettingLine>& before, const std::vector<SettingLine>& now) {
    std::vector<bool> changed(now.size(), false);
    for (std::size_t i = 0; i < now.size(); ++i) {
        if (!now[i].setting) continue;
        std::size_t nth = 0u;
        for (std::size_t k = 0; k < i; ++k) nth += now[k].setting && now[k].key == now[i].key && now[k].label == now[i].label ? 1u : 0u;
        const SettingLine* const was = same_setting(before, now[i], nth);
        changed[i] = was != nullptr && (was->value != now[i].value || was->at != now[i].at);
    }
    return changed;
}

// The changes between two states of a page, added to `list` in the page's order; the same change on two pages once.
inline void add_changes(std::vector<SettingChange>& list, const std::vector<SettingLine>& before, const std::vector<SettingLine>& now) {
    const std::vector<bool> changed = changed_lines(before, now);
    for (std::size_t i = 0; i < now.size(); ++i) {
        if (!changed[i]) continue;
        std::size_t nth = 0u;
        for (std::size_t k = 0; k < i; ++k) nth += now[k].setting && now[k].key == now[i].key && now[k].label == now[i].label ? 1u : 0u;
        SettingChange change{now[i].label, same_setting(before, now[i], nth)->value, now[i].value, now[i].words};
        if (std::find(list.begin(), list.end(), change) == list.end()) list.push_back(std::move(change));
    }
}

// The changes on one page of the list (nebula_game_api.h NEBULA_SETTINGS_LEAVE_LINES).
inline constexpr unsigned kChangesAPage = 8u;
[[nodiscard]] constexpr unsigned change_pages(std::size_t changes, unsigned a_page) noexcept {
    return changes == 0u ? 1u : static_cast<unsigned>((changes + a_page - 1u) / a_page);
}

// Page `page` (from 0) of the list as the view carries it (nebula_game_api.h NEBULA_SETTINGS_STATUS_LEAVE): a line a
// change, its cells by tabs: the words shown as they are, the label, the value before and the value now.
[[nodiscard]] inline std::string changes_text(const std::vector<SettingChange>& list, unsigned page, unsigned a_page) {
    std::string text;
    const auto cell = [&text](std::string_view words) {
        text += '\t';
        for (const char c : words) text += c == '\t' || c == '\n' ? ' ' : c;
    };
    for (std::size_t i = std::size_t{page} * a_page; i < list.size() && i < (std::size_t{page} + 1u) * a_page; ++i) {
        if (!text.empty()) text += '\n';
        text += std::to_string(list[i].words);
        cell(list[i].label);
        cell(list[i].before);
        cell(list[i].now);
    }
    return text;
}

}  // namespace galaxy::ui
