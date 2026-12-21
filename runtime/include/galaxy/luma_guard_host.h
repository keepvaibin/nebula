// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The guard's host half (native/host/luma_guard.cpp).
#pragma once

namespace galaxy::luma_guard {

// Once, before any LumaCore mod loads: the fault handler (Windows: the first vectored handler; POSIX: sigaction on an
// alternate stack, the previous handlers kept to pass on to) and the game module's luma_guard_install. False: the guard
// is off (no export, or the system refused); mods still load, a fault in their code reaches the crash report.
bool install(void* (*find_symbol)(const char*)) noexcept;

// Whether a thread is inside a mod's code under the guard's watch: the guard stops code that runs LUMA_GUARD_STUCK_MS
// without returning there, so the host's own stall watch (host_main.cpp) leaves such a wait to it. Any thread.
[[nodiscard]] bool mod_code_running() noexcept;

// A fault in a mod's code the guard did not resume (the first of the session), when it is the one at `pc` (the crash
// being reported): the sentence for the crash report; note_mod then gives the mod's id. Null otherwise.
[[nodiscard]] const char* note_text(const void* pc) noexcept;
[[nodiscard]] const char* note_mod() noexcept;

// A mod's library loaded (mod_plugins.cpp open_library) and about to be unloaded (close_library): while it is loaded, a
// fault in its code under any mod's boundary is a mod's fault (a library mod's function another mod called), resumed
// at that boundary as a fault in that mod's own code. Any thread; never from a fault handler.
void add_library(void* library) noexcept;
void remove_library(void* library) noexcept;

// Linux and macOS: the host's writer of a crash report line (its log's form, "[time] <tag> <text>"), called from the
// fault handler for a fault no other handler takes, so it may only use what a signal handler may. Without one the
// lines go to standard error. The default action of the signal follows the report (the process ends with it).
using CrashLine = void (*)(const char* tag, const char* text) noexcept;
void set_crash_line(CrashLine line) noexcept;

}  // namespace galaxy::luma_guard
