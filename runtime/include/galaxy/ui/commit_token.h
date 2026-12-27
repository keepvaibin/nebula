// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Who may write the player's settings. set_render_config, set_runtime_settings and set_mods take a CommitToken, and only
// SettingsTransaction (the menu's Apply) and StartupLoader (the files read at the start) can make one: a page, a dialog or
// a finished download that tries to write a setting does not compile.
//
// The engine itself writes settings in a few places that are no choice of the player's on a page: the first start's
// measured height, a benchmark's run. Those files are named here, and a call from any other file does not compile either.

#include <cstddef>
#include <source_location>
#include <string_view>

namespace galaxy {
void load_runtime_settings_from_file();
}  // namespace galaxy

namespace galaxy::render {
void load_render_config_from_file();
bool reload_render_config_if_changed();
bool read_held_render_config();
}  // namespace galaxy::render

namespace galaxy::ui {

class CommitToken {
public:
    CommitToken(const CommitToken&) = delete;  // lent for one write, never kept
    CommitToken& operator=(const CommitToken&) = delete;

private:
    constexpr CommitToken() noexcept {}
    friend class SettingsTransaction;
    friend class StartupLoader;
};

// The settings files as a start (or a look at a file changed outside) reads them.
class StartupLoader {
    static constexpr CommitToken token() noexcept { return CommitToken{}; }
    friend void galaxy::load_runtime_settings_from_file();
    friend void galaxy::render::load_render_config_from_file();
    friend bool galaxy::render::reload_render_config_if_changed();
    friend bool galaxy::render::read_held_render_config();
};

namespace detail {

// Not constexpr and never defined: named in a compile error.
void only_apply_writes_settings_make_the_change_in_the_settings_draft();

inline constexpr std::string_view kEngineWriters[] = {
    "benchmark.cpp",    // its runs' own settings, put back when it ends
    "render_core.cpp",  // the first start's measured height and even frame rate
    "renderer_mtl.mm",  // the first start's upscaling on Apple's systems
    "host_main.cpp",    // the start, before there is a menu
    "mod_import.cpp",   // a mod installed, updated or removed: an action, asked for by its own page
    "luma_mods.cpp",    // a mod's option set by the mod (mods.set_option) or committed by its button: an action
};

constexpr bool engine_writer(std::string_view path) noexcept {
    const std::size_t slash = path.find_last_of("/\\");
    const std::string_view file = slash == std::string_view::npos ? path : path.substr(slash + 1u);
    for (const std::string_view writer : kEngineWriters) {
        if (file == writer) return true;
    }
    return file.ends_with("_tests.cpp");
}

}  // namespace detail

// The file a call is written in, checked as the call is compiled; always the default argument NEBULA_ENGINE_CALLER. MSVC
// works a consteval default argument out at the declaration unless the text of __builtin_FILE() stands in it; Clang does it
// the other way round.
struct EngineCaller {
#if defined(_MSC_VER) && !defined(__clang__)
    consteval EngineCaller(const char* file) {
        if (!detail::engine_writer(file)) {
            detail::only_apply_writes_settings_make_the_change_in_the_settings_draft();
        }
    }
#define NEBULA_ENGINE_CALLER __builtin_FILE()
#else
    consteval explicit EngineCaller(std::source_location where) {
        if (!detail::engine_writer(where.file_name())) {
            detail::only_apply_writes_settings_make_the_change_in_the_settings_draft();
        }
    }
#define NEBULA_ENGINE_CALLER ::galaxy::ui::EngineCaller(std::source_location::current())
#endif
};

}  // namespace galaxy::ui
