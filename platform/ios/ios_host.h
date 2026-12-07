// SPDX-License-Identifier: GPL-3.0-only
// The iPhone and iPad host's own pieces beside SDL's (platform/ios/ios_host.mm): what SDL's UIKit backend does not
// do for the game. Built into the iOS program only (platform/apple/metal.cmake); called from the SDL host on the main
// thread (SDL's thread there).
#pragma once

#include "galaxy/picked_files.h"

#include <filesystem>
#include <functional>
#include <string>

namespace galaxy::ios {

// The system's document picker for the settings menu's pickers (host_window.h pick_files; SDL has no file dialog on
// iOS): files are handed over as copies the game reads by path (the picker's own copies, in the app's tmp folder), a
// folder where it lies, its access kept for the run. `folder`: one folder (mod folders); `many`: several files.
// `done` runs on a queue of its own, not the main thread, with nothing on a cancel. Any thread.
void pick_documents(bool folder, bool many, std::function<void(galaxy::PickedFiles)> done);
// The picker's export of `file` (host_window.h save_copy): the player chooses where a copy goes, in Files or a
// provider's folder. `done(0)` saved, `done(1)` cancelled, `done(2)` failed; off the main thread. Any thread.
void export_copy(const std::filesystem::path& file, std::function<void(int)> done);

// The mods the player put in Nebula's folder in the Files app (Documents: a .luma or another archive the importer
// reads, or a folder with a luma.json), once a run: each is moved into Documents/Imported and handed over as a copy in
// the app's tmp folder, to go where a dropped file goes (native_settings_files_dropped: the importer, with its consent
// screens). A file left in Documents is imported at the next start.
[[nodiscard]] std::vector<std::filesystem::path> files_folder_imports();

// Before SDL's delegate gets a file other apps open Nebula with (Open in Nebula, share, launch URL): a file lent from
// outside the app is read inside the system's security-scoped access and handed on as a copy in the app's tmp folder.
void watch_opened_files() noexcept;

// The orientations the window may take, as SDL_HINT_ORIENTATIONS names them, set before SDL makes the window: every
// one on an iPad (portrait, upside down, both landscapes), and on an iPhone both landscapes and portrait (SDL leaves
// out upside down on a phone, for answering calls). The game fills any of these shapes (display_aspect.h: Hor+ wider
// than 16:9, Vert+ narrower than 4:3).
void set_orientations() noexcept;

// The audio session, before SDL opens the sound: solo ambient, a game's (the silent switch silences it, other apps'
// sound stops while it plays; SDL's own default would play through the switch and mix). SDL pauses and resumes the
// sound for an interruption (a call, an alarm) and follows the route to the new output. `headphones_out` runs (on the
// main thread) when the output the sound went to is gone (headphones or a Bluetooth headset taken away), so that the
// game stops before it plays aloud.
void set_audio_session(void (*headphones_out)()) noexcept;

// After SDL made the window (an SDL_Window*): the test orientation NEBULA_IOS_ORIENTATION names, and the test controller
// NEBULA_IOS_TEST_PAD, if any.
void window_made(void* sdl_window) noexcept;

// The screen's potential EDR headroom (UIScreen potentialEDRHeadroom: its brightest value over SDR white; 1 on a screen
// with none), read on the main thread as the window is made. Any thread.
[[nodiscard]] float edr_headroom() noexcept;

// The first start (ios_setup.mm), as a Mac's (apple_host.h ensure_game_data): with no game.pak at --pak that this
// version reads, one is taken from Nebula's folder in the Files app, or made from a disc image found there or chosen in
// the document picker. False: there was no screen to ask on. After launch_arguments, on the main thread.
[[nodiscard]] bool ensure_game_data(int argc, char** argv);
// The game's data at `pak` opens as the game opens it (its store version, its index, a release the game plays).
[[nodiscard]] bool game_data_opens(const std::string& pak);

}  // namespace galaxy::ios
