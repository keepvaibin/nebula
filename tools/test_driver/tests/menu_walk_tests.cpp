// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A mod UI test's plan walked with no game (menu_walk_test.py): the runner's own plan, the test extension with the
// harness in it, and the host's own settings menu on the test's mods. What stands in for the game is here: it asks for
// the menu's view once a frame, as the game's menu draws it, lets the start reach the title screen only with the menu
// shut, and gives the mod log one entry and Nebula's own words. Takes the game's arguments: --settings, --crash-dumps,
// --saves, --extension, --import, --safe-start; then --words <NebulaText.tsv>, --column <language> and
// --log-entry <mod> <file> <line> <count>.
#include "galaxy/asset_store.h"
#include "galaxy/host_extension.h"
#include "galaxy/mod_log.h"
#include "galaxy/mods.h"
#include "galaxy/render/host_window.h"
#include "galaxy/render_api.h"
#include "galaxy/ui/menu_steps.h"
#include "galaxy/ui/settings_threads.h"

#include <luma_modlog.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {
std::map<std::string, std::string, std::less<>> s_words;
struct Entry {
    std::string mod, file;
    std::uint32_t line = 0u, count = 0u;
} s_entry;
bool s_quit = false;

// The column of `language` of the word list, each id's word in it.
void read_words(const char* file, const std::string& language) {
    std::ifstream in(file, std::ios::binary);
    std::size_t column = 0u;
    for (std::string line; std::getline(in, line);) {
        std::vector<std::string> cells;
        std::istringstream row(line);
        for (std::string cell; std::getline(row, cell, '\t');) cells.push_back(cell);
        if (column == 0u) {
            column = static_cast<std::size_t>(std::find(cells.begin(), cells.end(), language) - cells.begin());
        } else if (!cells.empty()) {
            // An empty cell takes its region's first column, as the table's readers do.
            s_words[cells[0]] = column < cells.size() && !cells[column].empty() ? cells[column] : cells.size() > 1u ? cells[1] : "";
        }
    }
}

const void* next_entry(const void* after, LumaModLogView* view) {
    if (after != nullptr || s_entry.count == 0u) return nullptr;
    if (view != nullptr) {
        view->source = 1u;
        view->level = 1u;
        view->line = s_entry.line;
        view->count = s_entry.count;
        view->mod = s_entry.mod.c_str();
        view->file = s_entry.file.c_str();
        view->text = "said many times";
        view->english = view->text;
    }
    return &s_entry;
}
const void* next_mod(const void* after, const char** id, std::uint32_t* past) {
    if (after != nullptr || s_entry.count == 0u) return nullptr;
    *id = s_entry.mod.c_str();
    *past = 0u;
    return &s_entry;
}
std::uint32_t row_words(const LumaModLogEntry* entry, const char* row, char* out, std::uint32_t size) {
    const auto found = s_words.find(std::string_view(row));
    std::string text = found != s_words.end() ? found->second : std::string(row);
    if (const std::size_t at = text.find("{mod}"); entry != nullptr && entry->mod != nullptr && at != std::string::npos) text.replace(at, 5u, entry->mod);
    for (std::uint32_t i = 0u; entry != nullptr && i < entry->count && i < LUMA_MODLOG_ARGS; ++i) {
        const std::string name = "{" + std::string(entry->names[i]) + "}";
        for (std::size_t at = text.find(name); at != std::string::npos; at = text.find(name, at + 1u)) {
            text.replace(at, name.size(), entry->values[i]);
        }
    }
    const auto bytes = std::min<std::uint32_t>(static_cast<std::uint32_t>(text.size()), size);
    std::memcpy(out, text.data(), bytes);
    return bytes;
}
void* game_symbol(const char* name) {
    if (std::strcmp(name, "luma_modlog_next") == 0) return reinterpret_cast<void*>(&next_entry);
    if (std::strcmp(name, "luma_modlog_next_mod") == 0) return reinterpret_cast<void*>(&next_mod);
    if (std::strcmp(name, "luma_modlog_row_words") == 0) return reinterpret_cast<void*>(&row_words);
    return nullptr;
}

std::uint32_t menu_step(void*, const char* step, char* shown, std::uint32_t size) {
    const galaxy::ui::MenuStepAnswer answer = galaxy::ui::menu_step(step);
    std::snprintf(shown, size, "%s", answer.shown.c_str());
    return static_cast<std::uint32_t>(answer.result);
}
}  // namespace

int main(int argc, char** argv) {
    // The menu asks which renderers start by starting this program again: no answer here.
    if (argc > 1 && std::strcmp(argv[1], "--check-renderers") == 0) return 1;
    namespace fs = std::filesystem;
    fs::path settings;
    std::vector<fs::path> extensions, imports;
    std::string words, column = "UsEnglish";
    bool safe = false;
    for (int i = 1; i + 1 < argc; ++i) {
        const std::string word = argv[i];
        if (word == "--settings") settings = argv[++i];
        else if (word == "--extension") extensions.emplace_back(argv[++i]);
        else if (word == "--import") imports.emplace_back(argv[++i]);
        else if (word == "--safe-start") safe = std::string(argv[++i]) == "1";
        else if (word == "--words") words = argv[++i];
        else if (word == "--column") column = argv[++i];
        else if (word == "--log-entry" && i + 4 < argc) {
            s_entry = {argv[i + 1], argv[i + 2], static_cast<std::uint32_t>(std::atoi(argv[i + 3])), static_cast<std::uint32_t>(std::atoi(argv[i + 4]))};
            i += 4;
        } else if (word.rfind("--", 0u) == 0u) ++i;
    }
    read_words(words.c_str(), column);
    galaxy::mods::set_mods_folder(settings / "mods", settings / "mods.ini", "RMGE01");
    // The start's own part (host_main.cpp): a safe start turns every mod off, a mod that crashed is off for this start, and
    // off until it is turned on after two crashes as it started.
    galaxy::mods::set_played_language(column);
    std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::scan_mods("RMGE01");
    if (galaxy::mods::take_safe_start(safe) != galaxy::mods::SafeStart::kNo) {
        for (galaxy::mods::ModInfo& mod : mods) mod.enabled = false;
    } else if (const galaxy::mods::CrashedMod crashed = galaxy::mods::crashed_mod(); !crashed.id.empty()) {
        for (galaxy::mods::ModInfo& mod : mods) mod.enabled = mod.enabled && mod.id != crashed.id;
        if (crashed.twice) (void)galaxy::mods::save_mod_settings(mods);
    }
    const galaxy::assets::AssetStore store;  // empty: no file of the game's is changed here
    (void)galaxy::mods::plan_mod_changes(store, "RMGE01", column, mods);

    static NebulaHostForExtension host{};
    host.version = NEBULA_HOST_EXTENSION_VERSION;
    host.size = sizeof(host);
    host.log = [](void*, const char* line) { std::fprintf(stderr, "extension: %s\n", line); };
    host.quit = [](void*) { s_quit = true; };
    host.menu_open = [](void*) -> std::uint32_t {
        return galaxy::render::native_settings_overlay_visible() ? NEBULA_EXT_MENU_SETTINGS : NEBULA_EXT_MENU_NONE;
    };
    host.menu_step = menu_step;
    host.menu_key = [](void*, std::uint32_t key) {
        // NEBULA_EXT_KEY_* as the Windows keyboard's codes, which the menu takes on every system (host_main.cpp).
        constexpr int kKeys[] = {0, 0x26, 0x28, 0x25, 0x27, 0x0D, 0x1B, 0x09, 0x08, 0x20, 0x70, 0x24};
        if (key != 0u && key < std::size(kKeys)) {
            // There is no window here whose queue would hand the key on: straight to what the window calls.
            (void)galaxy::render::native_settings_handle_window_key(static_cast<std::uintptr_t>(kKeys[key]), false, 0u, false);
        }
    };
    host.open_settings = [](void*, std::uint32_t page) { galaxy::render::host_window::open_native_settings(page); };
    std::string error;
    if (!galaxy::extensions::attach(extensions, host, error)) {
        std::fprintf(stderr, "fatal: --extension %s\n", error.c_str());
        return 2;
    }
    galaxy::modlog::begin(&game_symbol, 1u);
    if (!imports.empty()) galaxy::render::native_settings_files_dropped(imports);

    const auto began = std::chrono::steady_clock::now();
    bool title = false;
    for (std::uint64_t frame = 1u; !s_quit && std::chrono::steady_clock::now() - began < std::chrono::seconds(60); ++frame) {
        const bool open = galaxy::render::native_settings_overlay_visible();
        if (open) (void)galaxy::render::native_settings_view();
        if (!open && !title && frame > 30u) {
            title = true;
            galaxy::extensions::log_line("boot:", "title screen at 1 ms");
        }
        // The game's line of its frames, for a test that waits by it: one a second there, sooner here.
        if (title && frame % 10u == 0u) galaxy::extensions::log_line("host:", ("frame " + std::to_string(frame)).c_str());
        galaxy::extensions::frame({frame});
        (void)galaxy::extensions::picture_path(frame, 0u);  // the present that would keep a picture: none is drawn here
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    galaxy::modlog::begin(nullptr, 0u);
    (void)galaxy::render::finish_background_writes(10000u);
    galaxy::ui::finish_settings_threads(5000);
    galaxy::extensions::ending(false);
    std::fflush(stderr);
    if (!s_quit) std::fprintf(stderr, "the harness did not end the walk in 60 s\n");
    return s_quit ? 0 : 3;
}
