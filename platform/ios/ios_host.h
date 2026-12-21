// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The iPhone and iPad host's own pieces beside SDL's (platform/ios/ios_host.mm): what SDL's UIKit backend does not
// do for the game. Built into the iOS program only (platform/apple/metal.cmake); called from the SDL host on the main
// thread (SDL's thread there).
#pragma once

#include "galaxy/picked_files.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace galaxy::ios {

// The system's document picker for the settings menu's pickers (host_window.h pick_files; SDL has no file dialog on
// iOS): files are handed over as copies the game reads by path (the picker's own copies, in the app's tmp folder), a
// folder copied (off the main thread) inside its lent access, which then ends. `folder`: one folder (mod folders); `many`: several files.
// `done` runs on a queue of its own, not the main thread, with nothing on a cancel. Any thread.
void pick_documents(bool folder, bool many, std::function<void(galaxy::PickedFiles)> done);
// The picker's export of `file` (host_window.h save_copy): the player chooses where a copy goes, in Files or a
// provider's folder. `done(0)` saved, `done(1)` cancelled, `done(2)` failed; off the main thread. Any thread.
void export_copy(const std::filesystem::path& file, std::function<void(int)> done);

// The mods the player put in Nebula's folder in the Files app (Documents: a .luma or another archive the importer
// reads, or a folder with a luma.json), looked for off the main thread at the first call and each time the app comes
// back to the front: each is moved into Documents/Imported and handed over (at a later call, once ready) as a copy in
// the app's tmp folder, to go where a dropped file goes (native_settings_files_dropped: the importer, with its consent
// screens). One that cannot be moved stays in Documents and is not taken. The copy in Imported goes once the import has
// taken the mod (galaxy::imported_file); one the import did not take stays there. Main thread.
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
// The session also asks for 48 kHz and a 10 ms IO buffer (512 frames for SDL's device), takes the session back when an
// interruption ends with the system's leave to resume, and runs the reset hook when the media services restart.
void set_audio_session(void (*headphones_out)()) noexcept;

// The output's own delay in frames at `rate` (AVAudioSession outputLatency + IOBufferDuration: tens of ms on the speaker,
// 150 to 250 ms on Bluetooth), read again on every route change. Any thread.
[[nodiscard]] std::uint32_t output_latency_frames(std::uint32_t rate) noexcept;
// The session let go for the background (setActive:NO, telling other apps they may play again); SDL activates it again
// when the stream reopens. Main thread.
void release_audio_session() noexcept;
// What runs (on the main thread) when the system's media services restart
// (AVAudioSessionMediaServicesWereResetNotification): every audio object is gone and the sound is made again. nullptr: none.
void set_audio_reset_hook(void (*reset)()) noexcept;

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
// The Home Screen quick action "Reset to touch controls" (Info.ios.plist.in UIApplicationShortcutItems). Chosen with the
// game not running, ensure_game_data writes input_mode=phone into the settings file before the game reads it; chosen
// while it runs, `use_touch` is called (on the main thread: the window's request to the game, as a finger on a lost
// controller's message asks).
void set_touch_quick_action(void (*use_touch)()) noexcept;
// The game's data at `pak` opens as the game opens it (its store version, its index, a release the game plays).
[[nodiscard]] bool game_data_opens(const std::string& pak);

}  // namespace galaxy::ios
