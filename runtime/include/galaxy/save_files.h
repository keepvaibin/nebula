// The game's save files (Nebula.sav) in the player's save folder, by name: whole-file reads, atomic whole-file
// writes and deletes. The results are the native game's save request results (NEBULA_SAVE_*).
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace galaxy::saves {

enum Result : std::int32_t {
    kDone = 0,
    kNoFile = -1,    // read or delete of a file that is not there
    kTooLarge = -2,  // read: the file is longer than the buffer (its length is still reported)
    kFailed = -3,    // a name that is not a plain file name, or the file system refused
    kHeld = -4,      // read: the file is there and cannot be read now (another program holds it, the drive gives an error)
};

// A plain file name: not empty, no separators, not "." or "..".
[[nodiscard]] bool is_plain_name(std::string_view name) noexcept;

// Mods' global files (docs/modding/reference/services/save.md) go by the game's save requests as "luma/<plain name>": in the save
// folder's `luma` folder, written whole without the backups the game's own file keeps (a forgotten mod's file goes
// whole). The plain name of such a request, or empty for any other name.
inline constexpr std::string_view kModFolder = "luma";
[[nodiscard]] std::string_view mod_file_name(std::string_view request_name) noexcept;
// A user file save.game's offer replaced (services-save 8) goes by "luma/replaced/<plain name>": kept in the luma
// folder's `replaced` folder, written once, without backups. The plain name of such a request, or empty.
inline constexpr std::string_view kReplacedFolder = "replaced";
[[nodiscard]] std::string_view replaced_file_name(std::string_view request_name) noexcept;

// Whether a write keeps backups beside the file (<name>.1, <name>.2; see write).
enum class Backups { kKeep, kNone };

// The backups' spacing (SV4): <name>.1 is taken at a session's first write over the file and again after
// kSessionBackupRefresh in one session; <name>.2 takes <name>.1 when that is kDayBackupSpacing newer than it.
inline constexpr std::chrono::hours kSessionBackupRefresh{24};
inline constexpr std::chrono::hours kDayBackupSpacing{24};

// Where a game's saves are under the save root, as a path from it: the game's four-character code ("/RMGE": Nebula.sav
// and its backups). A console save is the importer's (save_transfer.h), never read here.
struct SaveFolders {
    std::string current;
};
[[nodiscard]] SaveFolders save_folders(std::string_view code);

// A file that is only out of reach is kHeld, never kNoFile, and write leaves it as it is (kFailed): what it holds is
// not known and no backup of it can be taken (galaxy/atomic_file.h).
[[nodiscard]] Result read(const std::filesystem::path& folder, std::string_view name, void* buffer,
                          std::uint32_t capacity, std::uint32_t* length) noexcept;
// Replaces the whole file: a reader sees the old contents or the new, never a part (galaxy/atomic_file.h). With
// Backups::kKeep two backups spaced in time stay beside it, each written atomically: <name>.1, the file as it was
// before this session's first write over it, and <name>.2, a copy a day or more older (kDayBackupSpacing). A quick
// run of saves never leaves both minutes old, so they guard against a mistake as well as a damaged file. A file of
// another format (the same 4-byte tag, another little-endian format word after it: a newer build's, or an older one
// the game has converted) is first kept as <name>.v<format>, once (keep_other_format). The first read or write in a
// folder deletes what a crashed write left there (io::remove_stale_temporaries).
[[nodiscard]] Result write(const std::filesystem::path& folder, std::string_view name, const void* data,
                           std::uint32_t size, Backups backups = Backups::kKeep) noexcept;
[[nodiscard]] Result remove(const std::filesystem::path& folder, std::string_view name) noexcept;

namespace detail {
// Tests: the next write is a new session's first (its backups are taken again), and folders are cleaned again.
void forget_session_backups_for_tests() noexcept;
}  // namespace detail

// A save request's result, stored by the save worker into the game's status word with release ordering: the game's
// acquire load of the word sees the request's buffer and length as the worker left them. The game polls the word each
// step and never waits on it (G8.2: a request made while one runs is queued behind it, SaveDataHandler).
void store_status(std::int32_t* status, std::int32_t value) noexcept;

// The player's answer at the exit while a save is still being written.
enum class ExitAnswer { kWait, kQuit, kCannotAsk };
// The exit's wait for the saves still on the worker (P-272): bounded, so a drive that stopped answering (a network
// folder gone, a card pulled) never holds the game. `wait_for(slice)` waits up to `slice` and returns whether they
// ended; after each slice in vain the player is asked (`ask`) whether to wait another slice or quit without them; where
// no question can be shown (kCannotAsk) the wait ends once `unasked` has passed. True when the saves ended; false
// when the game ends without them (a write cut off keeps the file it was replacing whole: atomic_file.h).
[[nodiscard]] bool wait_at_exit(const std::function<bool(std::chrono::milliseconds)>& wait_for,
                                const std::function<ExitAnswer()>& ask, std::chrono::milliseconds slice,
                                std::chrono::milliseconds unasked);

}  // namespace galaxy::saves
