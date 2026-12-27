// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The crash watcher (Windows): a second, idle instance of the executable, started with the game, that writes the
// game's minidump from outside when the game crashes.
//
// Why outside: MiniDumpWriteDump called in the crashing process suspends every other thread and then takes locks of
// its own process (the heap, the loader); a thread suspended while holding one of them stops it for ever, and with it
// the crashed thread it suspended too, so the process neither writes its dump nor ends (an empty .dmp and a game left
// running, seen under load: 1633, 1130, and the driver faults of p0432 to p0451). From another process it reads the
// game's memory and takes no lock of the game's.
//
// The game's side needs no heap at the crash: the folder is kept from the start, the dump's path and the request go
// into memory shared with the watcher, and two events carry the request and the answer.
#pragma once

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <chrono>
#include <cstddef>
#include <filesystem>

namespace galaxy::crash_watch {

// The watcher's command line: argv[1] is kSwitch, argv[2] the game's process id, argv[3] the shared objects' name, and
// argv[4], when given, the list of displays the game turned Windows HDR on for (render/os_hdr.h): the caller of run turns
// them off once the game has ended.
inline constexpr const char* kSwitch = "--crash-watch";

// The watcher's whole run: waits for the game's request or its end, writes the dump asked for, ends when the game
// does (returning 0; any other code: it could not watch). A game that ended with a fault's status (0xC0000409 of a fast fail, which no handler in the process sees, or
// any other the game's handlers did not end it with) gets crash lines in the game's log from here. Returns the
// process's exit code.
int run(int argc, char** argv);

// The game's side, at its start: starts the watcher (dumps go to `folder`, made when the first is written; its lines
// go to this process's standard output, timed from `log_zero` as the game's own). A watcher that cannot start leaves
// write_dump answering kNoWatcher.
void start(const std::filesystem::path& folder, std::chrono::steady_clock::time_point log_zero,
           const std::filesystem::path& hdr_list = {});

enum class Result { kNoWatcher, kWritten, kFailed };

// The game's side, at a crash (any thread but the crashed one): the watcher writes the dump of this process with
// `thread`'s exception `pointers` (null: no exception) of MINIDUMP_TYPE `type` and names it in `path` (`size`
// characters with its NUL). A watcher still starting (a crash in the game's first moments, a PC with no time to spare)
// is waited for, half of `wait_ms` at most. kNoWatcher: none runs (write_own_dump is left); kFailed: *error says why
// (a Windows error code), and `path` is still the file it tried. *snapshot: 0 when the dump read a snapshot of the
// process (the game's threads ran on unseen), else why it read the live process (ERROR_NOT_READY: no dump was tried).
// Waits for the watcher at most `wait_ms`. `kind` begins the file's name: nebula-native for a crash, nebula-hang for a
// game that stopped making frames (a test run's stall).
Result write_dump(DWORD thread, EXCEPTION_POINTERS* pointers, unsigned type, wchar_t* path, std::size_t size, DWORD* error,
                  DWORD* snapshot, DWORD wait_ms, const wchar_t* kind = L"nebula-native") noexcept;

// The dump of this process written by itself to `path`, for a crash without a watcher (kNoWatcher); any thread but the
// crashed one. Read from a snapshot of the process, so no thread is stopped: a lock another thread holds is let go in
// its time, and the crashed thread still ends the process when its wait is over. Read live, the dump stopped every
// other thread first, and one stopped with the heap's lock in hand left an empty .dmp and a game that stood still for
// good (6703 and 2283 on Direct3D 11, a full PC). So where no snapshot can be taken (before Windows 8.1) none is
// written: kFailed, *error says why, no file is left.
Result write_own_dump(DWORD thread, EXCEPTION_POINTERS* pointers, unsigned type, const wchar_t* path, DWORD* error) noexcept;

}  // namespace galaxy::crash_watch
#endif
