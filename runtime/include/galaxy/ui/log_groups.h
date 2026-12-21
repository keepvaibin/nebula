// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The Mods > Log page's rows: a mod's entries that say one thing of each platform's code (a finding of the same code
// in code/<platform>/<file>, the words alike but for the file) are one row that names every platform (gold6 playtest:
// a LumaKit built before the message API changed had nine rows of one finding, one a platform). Every other entry is a
// row of its own, as before.
#include "galaxy/mod_log.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::ui {

struct LogGroup {
    std::vector<std::size_t> members;  // indexes into the entries, in their order; the first is the row's
    galaxy::modlog::PageEntry entry;   // the first, its file naming every member's platform and its words with it
};

namespace log_groups_detail {

// "code/<platform>/<rest>": the platform and the rest; false for any other file.
inline bool split_code_file(std::string_view file, std::string_view& platform, std::string_view& rest) {
    constexpr std::string_view kCode = "code/";
    if (file.substr(0, kCode.size()) != kCode) return false;
    const std::size_t slash = file.find('/', kCode.size());
    if (slash == std::string_view::npos || slash == kCode.size() || slash + 1u >= file.size()) return false;
    platform = file.substr(kCode.size(), slash - kCode.size());
    rest = file.substr(slash + 1u);
    return true;
}

inline std::string replaced(std::string text, std::string_view from, std::string_view to) {
    if (from.empty()) return text;
    for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
    }
    return text;
}

inline std::string stem(std::string_view name) {
    const std::size_t dot = name.rfind('.');
    return std::string(dot == std::string_view::npos ? name : name.substr(0, dot));
}

}  // namespace log_groups_detail

// The rows of `mod`'s entries, in the order of each row's first entry.
inline std::vector<LogGroup> group_log_entries(const std::vector<galaxy::modlog::PageEntry>& entries, std::string_view mod) {
    namespace d = log_groups_detail;
    std::vector<LogGroup> groups;
    std::vector<std::string> keys;  // a group's key; "" for an entry that groups with none
    for (std::size_t e = 0; e < entries.size(); ++e) {
        const galaxy::modlog::PageEntry& entry = entries[e];
        if (entry.mod != mod) continue;
        std::string_view platform, rest;
        std::string key;
        if (d::split_code_file(entry.file, platform, rest) && entry.line == 0u) {
            key = std::to_string(entry.source) + '|' + std::to_string(entry.level) + '|' + std::to_string(entry.code) + '|' +
                  entry.code_name + '|' + d::replaced(entry.text, entry.file, "\x01");
        }
        std::size_t at = groups.size();
        if (!key.empty()) {
            for (std::size_t g = 0; g < keys.size(); ++g) {
                if (keys[g] == key) at = g;
            }
        }
        if (at == groups.size()) {
            groups.push_back(LogGroup{{e}, entry});
            keys.push_back(std::move(key));
        } else {
            groups[at].members.push_back(e);
            groups[at].entry.count += entry.count;
        }
    }
    for (LogGroup& group : groups) {
        if (group.members.size() < 2u) continue;
        // The file as code/{a, b, ...}/<name>: the members' name where they share it, else its stem and ".*", else "*".
        std::string platforms;
        std::string name, name_stem;
        bool same_name = true, same_stem = true;
        for (const std::size_t e : group.members) {
            std::string_view platform, rest;
            (void)d::split_code_file(entries[e].file, platform, rest);
            platforms += (platforms.empty() ? "" : ", ") + std::string(platform);
            if (name.empty() && name_stem.empty()) {
                name = std::string(rest);
                name_stem = d::stem(rest);
            } else {
                same_name = same_name && rest == name;
                same_stem = same_stem && d::stem(rest) == name_stem;
            }
        }
        const std::string file = "code/{" + platforms + "}/" + (same_name ? name : same_stem ? name_stem + ".*" : std::string("*"));
        group.entry.text = d::replaced(group.entry.text, group.entry.file, file);
        group.entry.file = file;
    }
    return groups;
}

// The row whose first entry is `first` (open_log_entry's index), its group's entry; the entry alone where none groups it.
inline galaxy::modlog::PageEntry grouped_log_entry(const std::vector<galaxy::modlog::PageEntry>& entries, std::size_t first) {
    if (first >= entries.size()) return {};
    for (LogGroup& group : group_log_entries(entries, entries[first].mod)) {
        if (group.members.front() == first) return std::move(group.entry);
    }
    return entries[first];
}

}  // namespace galaxy::ui
