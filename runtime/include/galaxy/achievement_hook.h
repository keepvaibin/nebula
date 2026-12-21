// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The achievements' event stream for other programs (docs/achievements-hook.md): one JSON object a line, schema 1, to a
// file (jsonl:), a named pipe (pipe:) or a socket on this machine (socket:), named by --achievement-hook, and to host
// extensions that take them (nebula_host_extension.h on_achievement_unlocked, on_achievements_catalog). A "catalog" event (every achievement and what is unlocked) comes
// first and again at each new connection; an "unlocked" event at each unlock. The game never waits for it: events go
// through a queue to a thread of their own, and one the listener cannot take is dropped (the state file,
// achievements_state.json, always has the whole picture). No event during a benchmark or a test run (dropped), nor while
// the HDR calibration is up (held until it closes).

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace galaxy::achievement_hook {

enum class Transport { Jsonl, Pipe, Socket };
struct Target {
    Transport transport = Transport::Jsonl;
    std::string where;        // the file, or the pipe's name (Windows) or the named pipe's path (elsewhere)
    std::uint16_t port = 0u;  // socket: the port on 127.0.0.1
};
// "jsonl:<file>", "pipe:<name>" (Windows: \\.\pipe\<name>; elsewhere: <name> is a named pipe's path), "socket:<port>",
// "socket:127.0.0.1:<port>" or "socket:localhost:<port>" (this machine only: no other host is taken). Null with the
// reason in `error` for anything else.
[[nodiscard]] std::optional<Target> parse(std::string_view spec, std::string& error);
inline constexpr int kSchema = 1;
// Events waiting at most; past it the oldest is dropped.
inline constexpr std::size_t kQueueMost = 256u;

// Why an event is not sent now: No (send), Drop (a benchmark or a test run: never sent), Hold (the HDR calibration: sent
// when it closes).
enum class Quiet { No, Drop, Hold };
// Asked before each event is sent (on the hook's thread). Null: No.
void set_quiet(Quiet (*quiet)()) noexcept;
// Host extensions' functions for each event's line (on the hook's thread, in order). Null: none.
struct ExtensionSink {
    void (*unlocked)(const char* event_json) = nullptr;
    void (*catalog)(const char* catalog_json) = nullptr;
};
void set_extension_sink(const ExtensionSink& sink) noexcept;

// Starts the hook's thread toward `target` (none: only the extensions' sink, if set) and asks for the catalog event.
// False when there is nowhere to send.
bool start(const std::optional<Target>& target);
// The achievement store's listener (achievements::set_unlock_listener): an "unlocked" event, queued.
void unlocked(std::string_view id, std::string_view when);

// An "unlocked" event's line (no line end): its id, group ("mod" for a mod's), English name (null for a mod's), whether
// it is a mod's, its time, and the catalogue's unlocked count and size after it.
[[nodiscard]] std::string unlocked_event(std::string_view id, std::string_view when);
// The "catalog" event's line: achievements_state.json's object on one line with "event":"catalog".
[[nodiscard]] std::string catalog_event();

// The game's end: events still waiting are dropped, a line being sent is given up (its wait ends at once), and the
// thread is waited for at most `limit`. True when it ended within it; else it is left to end by itself (each wait it
// makes is bounded) and the game's end goes on. A listener that stopped reading never holds the quit (INST-03).
bool shutdown(std::chrono::milliseconds limit);

// Tests: waits until no event is waiting to be sent (an event held counts as waiting only while Quiet is not Hold), up
// to `limit`; true when it came.
bool drain_for_tests(std::chrono::milliseconds limit);
// Tests: stops the thread (events still waiting are dropped) and forgets the target, the sink and the quiet check.
void stop_for_tests();

}  // namespace galaxy::achievement_hook
