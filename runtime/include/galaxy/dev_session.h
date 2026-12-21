// SPDX-FileCopyrightText: 2026 keepvaibin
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
// `created` is in whole seconds, and so is when the parent started: a session written in the parent's first second.
inline constexpr std::int64_t kParentSlackSeconds = 2;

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
    // When it started, in Unix seconds (0: unknown, which no session matches): a session from before that was written by
    // another process that had its number.
    std::int64_t parent_started = 0;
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

// The bytes of a session file, its size and what it is read from one handle: at most kMostBytes of a plain file that is this
// user's, which no other user can write to, and no link. Nothing, and `why` in English, for anything else.
[[nodiscard]] std::optional<std::string> read_own(const std::filesystem::path& file, std::string& why);

// The start's whole step: reads `file` (read_own), checks it against this_start(); when it is taken, writes
// `<file>.ack` holding the nonce and removes the file. `why` says what stood in the way otherwise.
[[nodiscard]] Verdict take(const std::filesystem::path& file);

// The session as its file holds it (format 1, the form parse reads), `created` as UTC.
[[nodiscard]] std::string session_text(const Session& session);

// A taken session handed on to the start that takes over from this one (a start-again after a cook, MODQA-041): the
// same session, for the new start's parent `parent_pid` and made now, in a new file in the system's temporary folder.
// The new start takes it as this one took LumaLink's (take: its parent, its age, its place), so it is never more than a
// session this start was given. The file's path; empty when it could not be written.
[[nodiscard]] std::filesystem::path hand_on(const Session& session, std::uint64_t parent_pid);

// A mandatory mod (--mandatory-mod: the dev toolkit) that is itself one of the session's mods in development (its
// dev_mods): the project played stands in for it, so the copy the target bundles is not loaded over the project
// (MODQA-062).
[[nodiscard]] bool mandatory_played_in_place(const Session& session, std::string_view mandatory_id);

// A hot-reload request (CONTRACT-M1-M2 8.3): `<mods>/.reload/<id>.request`, which LumaLink writes after it built or
// cooked the change into the installed mod. Its kind says what changed.
enum class ReloadKind : std::uint8_t { Code, Textures, Shaders, Tables, Messages, Manifest };
// "code", "textures", "shaders", "tables", "messages", "manifest".
[[nodiscard]] std::string_view reload_kind_name(ReloadKind kind);
[[nodiscard]] std::optional<ReloadKind> reload_kind_named(std::string_view name);
// The kinds this Nebula reloads; a request of another kind is answered not ok ("not served yet"). luma/capabilities.json
// says the same list as "reload_kinds" (crates/luma-validate target.rs RELOAD_KINDS): keep the two alike.
inline constexpr ReloadKind kReloadKindsServed[] = {ReloadKind::Code,   ReloadKind::Textures, ReloadKind::Shaders,
                                                   ReloadKind::Tables, ReloadKind::Messages, ReloadKind::Manifest};
[[nodiscard]] bool reload_kind_served(ReloadKind kind);

// The most paths one request names.
inline constexpr std::size_t kMostReloadPaths = 4096u;

struct ReloadRequest {
    std::string n = "null";  // its number, as JSON: an integer, or null when it gave none
    ReloadKind kind = ReloadKind::Code;
    std::vector<std::string> paths;  // the package paths that changed ("layers/base/textures/a.png"); none: all of the kind
};

// A request's text: {"n": <integer>, "kind": <kind>, "paths": [<package path>...]}, each key optional ("kind" code, no
// paths, n null), so 1.0's {"n": 7} is a code reload; keys it does not know are left alone. Nothing, and `why` in
// English, for anything else: not an object, n not an integer, an unknown kind, a path that is absolute or climbs out.
[[nodiscard]] std::optional<ReloadRequest> parse_reload_request(std::string_view text, std::string& why);

}  // namespace galaxy::dev_session
