#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

// Nebula's all-time counters (jumps, spins, coins, lives lost, play time...): the game counts them and the achievement
// board shows them. Kept across save files in stats.ini next to the settings, written by a background thread so a
// count never waits on the disk.
namespace galaxy::stats {

// A counter's name: 1 to 32 of a-z, 0-9 and '_'. Others are ignored.
[[nodiscard]] bool valid_name(std::string_view name) noexcept;
void add(std::string_view name, std::uint64_t delta);
[[nodiscard]] std::uint64_t get(std::string_view name);
// Writes what is waiting now (the host's exit).
void flush();
// Reads the file (and merges a handed-over import) now, if not read yet: the host calls it at start off the game's
// thread, so a count or a read from the game's step finds the counters in memory (P-283).
void load();

// Save export and import (save_transfer): the counters as the file holds them ("<name>=<count>" lines), and another
// install's merged in: each counter takes the larger of the two (an import of the same install's counts again adds
// nothing). Returns how many counters changed.
[[nodiscard]] std::string text();
unsigned merge(std::string_view text);
// An import's counts for a run that is not this one: this file beside stats.ini is merged when the counts are first
// read, then removed.
inline constexpr std::string_view kImportFileName = "stats.ini.import";

// Tests: sets the file (empty: stats.ini in the settings folder), drops the cache and stops the writer.
void set_path_for_tests(const std::filesystem::path& path);
}  // namespace galaxy::stats
