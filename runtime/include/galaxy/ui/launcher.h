// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>
#include <filesystem>
#include <string_view>

// Launcher mode (docs/using-nebula/command-line-arguments.md `--home`): the boot holds the title on a home screen (Play, Settings, Benchmark,
// Quit, and an update's notice when one is offered) in the menus' own look. The host keeps it (launcher_model.h: its keys and
// controllers' buttons); the game opens it at the title's hold and draws it as the HOME Menu's screen
// (NEBULA_HOME_MENU_LAUNCHER_*), and goes on to the title after Play.
namespace galaxy::ui {

// Before the game starts: whether the game's request opens the home screen.
void launcher_enable(bool on) noexcept;
// Before the game starts: whether the rows offer the benchmark (the host runs it in the game: bench::Options::here).
void launcher_offer_benchmark(bool on) noexcept;
// The game's request at the title's hold: true once, when launcher mode is on.
[[nodiscard]] bool launcher_open() noexcept;
// The offered update's notice alone (LauncherModel::open_notice): the title's press, once a session.
[[nodiscard]] bool launcher_open_notice() noexcept;
[[nodiscard]] bool launcher_visible() noexcept;
// LauncherModel::view(): -1 while closed.
[[nodiscard]] int launcher_view() noexcept;
// -1 nothing chosen yet, LauncherModel::kChoicePlay or kChoiceQuit.
[[nodiscard]] int launcher_poll() noexcept;
void launcher_point(unsigned answer) noexcept;
void launcher_choose(unsigned answer) noexcept;
// A key while the settings menu is closed; `accept` a controller's A. True when the home screen took it.
[[nodiscard]] bool launcher_key(std::uintptr_t key, bool was_down, bool accept) noexcept;
// An update was found (any thread): its version and notes (UTF-8) for the notice's page; `installs`: this install updates
// itself (the page's Update, LauncherModel::kChoiceUpdate), else the page only tells.
void launcher_offer_update(std::string_view version, std::string_view notes, bool installs);
// The notice's texts for the game: `which` 0 the version, 1 the notes; the code point at `index`, 0 past the end.
[[nodiscard]] unsigned launcher_text(unsigned which, unsigned index) noexcept;

}  // namespace galaxy::ui
