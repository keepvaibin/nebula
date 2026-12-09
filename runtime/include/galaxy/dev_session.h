// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Official Dev Mode's session (docs/modding: Dev Mode; LumaLink's launch): `--dev-mode --dev-session <file>`. LumaLink
// writes the file, starts the game and waits for `<file>.ack`. The game takes the session only when the file is of the
// session's form, LumaLink (the game's parent process) wrote it for this start (within 120 s), and it sits in the
// system's temporary folder or a LumaLink folder; then it writes the nonce to `<file>.ack` and removes the file.
// Anything else leaves Dev Mode off, and the log says why.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::dev_session {

// The largest session file read.
inline constexpr std::uintmax_t kMostBytes = 64u * 1024u;
// How old the session may be at the start (and how far ahead of this computer's clock), in seconds.
inline constexpr std::int64_t kMostAgeSeconds = 120;
inline constexpr std::int64_t kMostAheadSeconds = 5;

// The saves a dev session plays on (--dev-save, or the session's "save").
enum class Saves : std::uint8_t { Isolated, Main, Preset120 };
[[nodiscard]] std::optional<Saves> saves_named(std::string_view name);
// The folder under the saves folder each plays on: "dev", "" (the player's own), "dev-preset-120stars".
[[nodiscard]] std::string_view saves_folder(Saves saves);

struct Session {
    std::string nonce;  // 32 lower-case hex digits
    std::uint64_t parent_pid = 0;
    std::vector<std::string> dev_mods;  // valid mod ids
    std::vector<std::filesystem::path> watch;
    Saves saves = Saves::Isolated;
    std::vector<std::filesystem::path> mandatory;  // .luma files
    std::int64_t created = 0;  // Unix seconds
};

// "YYYY-MM-DDTHH:MM:SS[.fraction]Z" as Unix seconds; nothing for any other text.
[[nodiscard]] std::optional<std::int64_t> utc_seconds(std::string_view text);

// The file's text as a session (its form only): nothing, and `why` in English, for anything else.
[[nodiscard]] std::optional<Session> parse(std::string_view text, std::string& why);

// What the start knows to check a session against.
struct Facts {
    std::uint64_t parent_pid = 0;  // the game's parent process (0: unknown, which no session matches)
    std::int64_t now = 0;          // Unix seconds
    std::vector<std::filesystem::path> folders;  // where a session file may be (the temporary folder, LumaLink's)
};

struct Verdict {
    bool ok = false;
    std::string why;  // in English, for the log, when not ok
    Session session;
};

// The session file `file` with text `text` against `facts`: its form, its parent, its age and its place.
[[nodiscard]] Verdict check(const std::filesystem::path& file, std::string_view text, const Facts& facts);

// This start's facts: its parent process, the clock, the temporary folder and LumaLink's data folders.
[[nodiscard]] Facts this_start();

// The start's whole step: reads `file` (at most kMostBytes), checks it against this_start(); when it is taken, writes
// `<file>.ack` holding the nonce and removes the file. `why` says what stood in the way otherwise.
[[nodiscard]] Verdict take(const std::filesystem::path& file);

}  // namespace galaxy::dev_session
