// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the program with the renderer gives the `system` service 1.3 (galaxy/luma_system_platform.h HostHooks): the
// player's settings, read only, the F2 key's screenshots, and whether a benchmark runs. host_main.cpp includes it once.
#pragma once

#include "galaxy/benchmark.h"
#include "galaxy/connectivity.h"
#include "galaxy/luma_system_platform.h"
#include "galaxy/platform_paths.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/screenshot.h"
#include "galaxy/render_api.h"
#include "galaxy/runtime_settings.h"
#include "galaxy/stats.h"

#include <utility>

namespace nebula_host_system {

inline std::uint32_t icons_setting(galaxy::ButtonIcons icons) {
    switch (icons) {
    case galaxy::ButtonIcons::Game: return LUMA_SYSTEM_ICONS_GAME;
    case galaxy::ButtonIcons::Xbox: return LUMA_SYSTEM_ICONS_XBOX;
    case galaxy::ButtonIcons::Nintendo: return LUMA_SYSTEM_ICONS_NINTENDO;
    case galaxy::ButtonIcons::PlayStation: return LUMA_SYSTEM_ICONS_PLAYSTATION;
    case galaxy::ButtonIcons::Keyboard: return LUMA_SYSTEM_ICONS_KEYBOARD;
    default: return LUMA_SYSTEM_ICONS_AUTO;
    }
}

inline void settings(LumaSystemSettings& out) {
    const galaxy::RuntimeSettings player = galaxy::get_runtime_settings();
    const galaxy::AccessSettings& access = player.access;
    out.reduce_motion = access.reduce_motion ? 1u : 0u;
    out.high_contrast = access.high_contrast ? 1u : 0u;
    out.screen_shake = access.screen_shake;
    out.subtitle_scale = access.subtitle_scale;
    out.subtitle_backing = access.subtitle_backing;
    out.speaker_names = access.speaker_names ? 1u : 0u;
    out.colour_filter = static_cast<std::uint32_t>(access.colour_filter);
    out.colour_strength = access.colour_strength;
    out.mono_audio = access.mono_audio ? 1u : 0u;
    out.hud_scale = player.hud.scale;
    out.hud_margin = player.hud.margin;
    out.hud_shape = static_cast<std::uint32_t>(player.hud.shape);
    out.button_icons = icons_setting(player.button_icons);
    // The family the hints show (the menus' own answer: keyboard 0, Xbox 1, Nintendo 2, PlayStation 3, touch 4).
    constexpr std::uint32_t kShown[] = {LUMA_SYSTEM_ICONS_KEYBOARD, LUMA_SYSTEM_ICONS_XBOX, LUMA_SYSTEM_ICONS_NINTENDO,
                                        LUMA_SYSTEM_ICONS_PLAYSTATION, LUMA_SYSTEM_ICONS_TOUCH};
    const unsigned hint = galaxy::render::native_settings_hint_input();
    out.button_icons_shown = player.button_icons == galaxy::ButtonIcons::Game       ? LUMA_SYSTEM_ICONS_GAME
                             : player.button_icons == galaxy::ButtonIcons::Keyboard ? LUMA_SYSTEM_ICONS_KEYBOARD
                             : hint < 5u                                           ? kShown[hint]
                                                                                    : LUMA_SYSTEM_ICONS_KEYBOARD;
    const galaxy::render::RenderConfig config = galaxy::render::get_render_config();
    out.look = static_cast<std::uint32_t>(config.chosen.look);
    out.hdr = config.hdr ? 1u : 0u;
    out.paper_white = config.paper_white;
    out.fps_unlimited = galaxy::render::unlimited_frame_rate(config.max_fps) ? 1u : 0u;
    out.fps_cap = out.fps_unlimited == 0u && config.max_fps > 0.0f ? static_cast<std::uint32_t>(config.max_fps + 0.5f) : 0u;
}

inline bool screenshot(std::function<void(std::uint32_t, std::uint32_t, std::vector<std::uint8_t>)> done, bool save) {
    if (save) {  // the F2 key sets the folder as it is pressed; a mod's saved picture goes to the same one
        const std::filesystem::path data = galaxy::nebula_data_directory();
        galaxy::render::screenshot::set_folder(data.empty() ? data : data / "screenshots");
    }
    return galaxy::render::screenshot::request(std::move(done), save);
}

inline bool benchmark_running() {
    return galaxy::bench::running();
}

// `watched`: what wakes the loop that calls poll_settings when a mod opens a watch (null: it wakes by itself).
inline void install(void (*watched)() = nullptr) {
    galaxy::luma_system::HostHooks hooks;
    hooks.settings = settings;
    hooks.watched = watched;
    hooks.screenshot = screenshot;  // also on phones and tablets, which have no F2 key (screenshot::kOffered)
    hooks.benchmark_running = benchmark_running;
    hooks.online = [] { return galaxy::system_online(); };
    hooks.stat_valid = [](std::string_view name) { return galaxy::stats::valid_name(name); };
    hooks.stat_add = [](std::string_view name, std::uint64_t delta) { galaxy::stats::add(name, delta); };
    hooks.stat_get = [](std::string_view name) { return std::uint64_t{galaxy::stats::get(name)}; };
    hooks.stat_text = [] { return std::string(galaxy::stats::text()); };
    galaxy::luma_system::set_host_hooks(hooks);
}

}  // namespace nebula_host_system
