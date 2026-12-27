// Crash-safe replacement of small files (settings, saves, stats, achievements, caches).
#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <system_error>

namespace galaxy::io {

// Writes `contents` to a uniquely named sibling (`<name>.tmp.<process id>.<sequence>`), then replaces the destination
// with it once the write, flush and close succeed. On failure the destination is untouched and the sibling is
// deleted; a preexisting file that holds the sibling's name is never removed.
//
// A file whose writes are held (hold_writes) is left as it is, and the write fails.
//
// Windows: the sibling is made with the temporary attribute, which is cleared before the replace, so the destination
// never keeps it. A replace refused because another program has the destination open (a sharing violation, or access
// denied while a virus scanner or a backup tool holds it) is tried again kReplaceRetries times, kReplaceRetryDelayMs
// apart, before the write fails.
[[nodiscard]] bool write_file_atomically(
    const std::filesystem::path& destination,
    std::string_view contents) noexcept;

// The file a path names once symbolic links of the file itself are followed (the path when it is no link, or is not there yet), also
// when the last one names a file that is not there. Empty when the links go round or cannot be read. write_file_atomically replaces
// a link; one who means the player's own linked file asks for this first.
[[nodiscard]] std::filesystem::path linked_file(std::filesystem::path path) noexcept;

// Deletes, in `folder` only (not its subfolders), the siblings write_file_atomically left behind when its process
// ended in the middle of a write: a file named `<name>.tmp.<process id>.<sequence>` whose process is gone, whose
// process id now belongs to a process that started after the file was last written, or that is older than an hour (a
// write lasts milliseconds). This process's own siblings younger than it are kept: another thread may be writing one.
// Returns how many it deleted. Called by each store before it first reads its folder.
std::size_t remove_stale_temporaries(const std::filesystem::path& folder) noexcept;

inline constexpr unsigned kReplaceRetries = 5u;
inline constexpr unsigned kReplaceRetryDelayMs = 50u;

// What reading a file ended in, and what a store may do then. Only Missing may be replaced by a first value: a file that is there holds
// what the player would lose.
//   Held: it cannot be read now (another program holds it: a sync client, a virus scanner, a backup tool; or the drive answers with an
//   error). The store goes on with what it has in memory and does not write the file until it has read it once (hold_writes).
//   Damaged: it was read whole and fails its own check (read_checked). The store takes the good copy beside it, and keeps the damaged
//   one under another name (keep_damaged).
enum class ReadResult {
    Found,    // `contents` holds the whole file
    Missing,  // no file at that path (or no folder, or an empty path)
    Held,
    Damaged,
};

// Reads the whole file. A file that is there but cannot be opened or read for a moment is tried again kReadRetries times, 50, 100,
// 150 and 200 ms apart; one still refused is Held, and `why` (when given) is the system's reason. Never Damaged.
[[nodiscard]] ReadResult read_file(const std::filesystem::path& path, std::string& contents,
                                   std::error_code* why = nullptr) noexcept;

// read_file, then the file's own check: Damaged when `sound` refuses what was read (`contents` still holds it).
[[nodiscard]] ReadResult read_checked(const std::filesystem::path& path, std::string& contents,
                                      const std::function<bool(std::string_view)>& sound,
                                      std::error_code* why = nullptr) noexcept;

// Whether there is a file at `path`, without opening it: Found, Missing (a folder there too) or Held (the system gives no answer,
// after the same retries). For what std::filesystem::is_regular_file answers with "no" to both of the last two. Links are followed.
[[nodiscard]] ReadResult look_at_file(const std::filesystem::path& path, std::error_code* why = nullptr) noexcept;

// A damaged file's bytes kept beside it as <name>.damaged, then <name>.damaged-2 to -9: an earlier one is never written over (with
// all nine taken the last is), and bytes kept already are not kept again. Where they are; empty when they could not be kept.
[[nodiscard]] std::filesystem::path keep_damaged(const std::filesystem::path& path, std::string_view contents) noexcept;

// A file that was Held when its store loaded it: write_file_atomically and the settings' commit (galaxy/ui/settings_journal.h) refuse
// to write it until the store has read it and calls allow_writes. For this process only.
void hold_writes(const std::filesystem::path& path) noexcept;
void allow_writes(const std::filesystem::path& path) noexcept;
[[nodiscard]] bool writes_held(const std::filesystem::path& path) noexcept;

// How long a job still waits for files another program holds: one for all its moves, so a folder nothing can be moved in costs this
// much once, not for each file.
struct Patience {
    std::chrono::milliseconds left{5000};
};

// Runs `act` until it leaves no error, again while the system says that the file is held. Windows: a virus scanner holds what was just
// written or unpacked for a moment (a folder counts as held while anything in it is), and a move, a link or a copy is refused then.
// 50 ms before the second try and 50 ms more before each next, while `patience` lasts. Any other error ends it at once, and other
// systems refuse none of these for a file in use. `error` is what the last try said.
void patiently(Patience& patience, std::error_code& error, const std::function<void(std::error_code&)>& act);

// std::filesystem::rename (a file takes the place of one that is there), patiently.
void move_path(const std::filesystem::path& from, const std::filesystem::path& to, std::error_code& error, Patience& patience);
void move_path(const std::filesystem::path& from, const std::filesystem::path& to, std::error_code& error);

inline constexpr unsigned kReadRetries = 4u;
inline constexpr unsigned kReadRetryStepMs = 50u;
// Larger than any store this reads (settings, saves, stats, achievements): a larger file is not one of them.
inline constexpr unsigned long long kReadLimitBytes = 64ull << 20u;

namespace detail {

// Tests: `on_collision` runs each time a sibling name is already taken.
[[nodiscard]] bool write_file_atomically_with_collision_hook(
    const std::filesystem::path& destination,
    std::string_view contents,
    void (*on_collision)(void*),
    void* user) noexcept;

struct AtomicWriteHooks {
    // Each time a sibling name is already taken.
    void (*on_collision)(void* user) = nullptr;
    // Before each retry of a refused replace: the retry's number (1..kReplaceRetries) and the system's error code.
    void (*on_replace_retry)(void* user, unsigned retry, unsigned long error) = nullptr;
    void* user = nullptr;
};

[[nodiscard]] bool write_file_atomically_with_hooks(
    const std::filesystem::path& destination,
    std::string_view contents,
    const AtomicWriteHooks& hooks) noexcept;

// A writer's sibling name: `<at least one character>.tmp.<digits>.<digits>`. Gives the process id.
[[nodiscard]] bool parse_temporary_name(const std::filesystem::path& file_name, unsigned long long& process_id) noexcept;

}  // namespace detail

}  // namespace galaxy::io
