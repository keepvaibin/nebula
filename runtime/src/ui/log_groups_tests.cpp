// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The Mods > Log page's rows (galaxy/ui/log_groups.h): one finding of each platform's code is one row naming them all.
#include "galaxy/ui/log_groups.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {

bool expect(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    return ok;
}

galaxy::modlog::PageEntry finding(const std::string& mod, const std::string& file, const std::string& tail, std::uint32_t code = 505u) {
    galaxy::modlog::PageEntry e;
    e.source = 0u;
    e.level = 0u;
    e.code = code;
    e.count = 1u;
    e.mod = mod;
    e.file = file;
    e.code_name = "L" + std::to_string(code);
    e.text = mod + ": " + file + tail;
    return e;
}

}  // namespace

int main() {
    bool ok = true;
    const std::string sig = ": the game has no function \"NebulaMods::text\" with the signature \"const char16_t *(const char *, const char **)\"";
    std::vector<galaxy::modlog::PageEntry> entries;
    const char* const files[] = {"code/android-arm64/mod.so", "code/android-x64/mod.so", "code/ios-arm64/mod.dylib",
                                 "code/linux-arm64/mod.so",   "code/linux-x64/mod.so",   "code/macos-arm64/mod.dylib",
                                 "code/macos-x64/mod.dylib",  "code/windows-arm64/mod.dll", "code/windows-x64/mod.dll"};
    for (const char* file : files) entries.push_back(finding("lumakit", file, sig));
    entries.push_back(finding("other", "code/windows-x64/mod.dll", sig));               // another mod's
    entries.push_back(finding("lumakit", "luma.json", ": a key is not known", 203u));   // not a platform's code
    entries.push_back(finding("lumakit", "code/linux-x64/mod.so", ": the game has no function \"X\"", 505u));  // other words

    const std::vector<galaxy::ui::LogGroup> rows = galaxy::ui::group_log_entries(entries, "lumakit");
    ok &= expect(rows.size() == 3u, "nine platforms' one finding are one row; the other two stay their own");
    ok &= expect(rows[0].members.size() == 9u && rows[0].members.front() == 0u && rows[0].entry.count == 9u,
                 "the row holds all nine, first the first");
    const std::string file = "code/{android-arm64, android-x64, ios-arm64, linux-arm64, linux-x64, macos-arm64, macos-x64, "
                             "windows-arm64, windows-x64}/mod.*";
    ok &= expect(rows[0].entry.file == file, "its file names every platform");
    ok &= expect(rows[0].entry.text == "lumakit: " + file + sig, "and its words name them, the finding kept whole");
    ok &= expect(rows[1].members.size() == 1u && rows[1].entry.file == "luma.json" && rows[1].entry.text == entries[10].text,
                 "an entry of no platform's code is unchanged");
    ok &= expect(rows[2].members.size() == 1u && rows[2].entry.text == entries[11].text, "other words are a row of their own");
    ok &= expect(galaxy::ui::group_log_entries(entries, "other").size() == 1u, "another mod's entries are its own");
    ok &= expect(galaxy::ui::grouped_log_entry(entries, 0u).file == file && galaxy::ui::grouped_log_entry(entries, 11u).text == entries[11].text,
                 "OPEN on a row opens its group");

    // Two platforms that share the file's name keep it; a line number keeps the entry apart.
    std::vector<galaxy::modlog::PageEntry> two{finding("m", "code/linux-x64/mod.so", ": x"), finding("m", "code/linux-arm64/mod.so", ": x")};
    ok &= expect(galaxy::ui::group_log_entries(two, "m")[0].entry.file == "code/{linux-x64, linux-arm64}/mod.so", "a shared name is kept");
    two[1].line = 4u;
    ok &= expect(galaxy::ui::group_log_entries(two, "m").size() == 2u, "an entry with a line is not grouped");
    return ok ? 0 : 1;
}
