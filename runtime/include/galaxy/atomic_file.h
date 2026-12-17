// Crash-safe replacement of small files (settings, saves, stats, achievements, caches).
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

namespace galaxy::io {

// Writes `contents` to a uniquely named sibling (`<name>.tmp.<process id>.<sequence>`), then replaces the destination
// with it once the write, flush and close succeed. On failure the destination is untouched and the sibling is
// deleted; a preexisting file that holds the sibling's name is never removed.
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

enum class ReadResult {
    Read,        // `contents` holds the whole file
    Missing,     // no file at that path (or no folder, or an empty path): only then may a store start empty
    Unreadable,  // a file is there but could not be opened or read, after the retries
};

// Reads the whole file. A file that is there but cannot be opened or read for a moment (another program holds it
// without read sharing: a sync client, a virus scanner, a backup tool) is tried again kReadRetries times, 50, 100,
// 150 and 200 ms apart. A store must never write over a file this called Unreadable: it holds what the store would lose.
[[nodiscard]] ReadResult read_file(const std::filesystem::path& path, std::string& contents) noexcept;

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
