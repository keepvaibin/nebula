// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the host asks of Apple's systems (macOS, iOS, iPadOS) outside SDL.
#pragma once

#include <optional>
#include <string>

namespace galaxy::apple {

// An app opened from the Finder or the home screen has no command line. Fills in what it leaves out from the app's own
// layout (--data, --pak, --saves, --module; a command line's own values stay), sends the output to logs/game.log when
// nothing reads it, and names the system's language for the game (LANG). Called first in main; the argument list it
// leaves lives for the process.
void launch_arguments(int& argc, char**& argv);

// The system's audio answered when it was asked at the start (launch_arguments): a Mac's can hang in a driver, and a
// program that then opens a device waits for ever. False: this run plays no sound.
[[nodiscard]] bool audio_answers() noexcept;

// Brings up the Mac app (host_window_apple.mm): its delegate, menus and launch, once, before any window. Everything
// that shows a window calls it first: the delegate must be the app's before AppKit does anything else.
void start_app() noexcept;

// The game's data at `pak` opens as the game opens it (its store version, its index, a release the game plays).
[[nodiscard]] bool game_data_opens(const std::string& pak);

// RecompLauncher's setup step on a Mac (setup_apple.mm; recomplauncher.json): --prepare --game <disc image or folder> as the first
// arguments builds the game's data at --pak without a window, says how far it is on stdout, and gives the exit code. Nothing for any
// other start. After launch_arguments.
[[nodiscard]] std::optional<int> prepare_step(int argc, char** argv);

// A Mac's first start (setup_apple.mm): with no game.pak at --pak, asks the player for their disc image and builds it.
// False: the player left without setting up, and the app ends. After launch_arguments, on the main thread.
[[nodiscard]] bool ensure_game_data(int argc, char** argv);

// The game window has shown its first picture (it is transparent until then). True when there is no window. Main thread.
[[nodiscard]] bool window_has_picture() noexcept;

// A start that has shown nothing for a while: the window is made visible and a message with `title` and `text` says so; the
// window can be closed and the game goes on behind it. Main thread.
void show_stalled_start(const char* title, const char* text) noexcept;

// A message with `title` and `text` on a sheet over the game window, the game going on behind it (P-364). Main thread.
void show_note(const char* title, const char* text) noexcept;

}  // namespace galaxy::apple
