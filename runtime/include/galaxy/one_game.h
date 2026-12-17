// One game per settings folder on Linux and macOS, so two never write the same saves (Windows: host_main.cpp, a mutex and the window's
// own message). The game holds a lock on a file of the folder for its whole run; the system lets go of it however the process ends, so a
// killed game leaves nothing behind. A second start leaves what it was started to open in the folder, and the running game takes it.
#pragma once

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace galaxy::one_game {

enum class Start {
    kFirst,     // this process is the folder's game (or the folder cannot be locked: a system without locks never keeps the player out)
    kHanded,    // another is, and has taken what this one was started with
    kNotTaken,  // another is, and did not answer in time
};

// Takes the folder for this process. When another game has it, `opened` (mod files, folders, nebula:// links) goes to that game: waits up to
// `wait` for it to take them, or for it to end, after which this process is the folder's game.
[[nodiscard]] Start take(const std::filesystem::path& folder, const std::vector<std::filesystem::path>& opened,
                         std::chrono::milliseconds wait);

// The running game's: what a second start left since the last call; nothing when there was none. An empty list is a start with nothing to
// open: the window comes forward all the same.
[[nodiscard]] std::optional<std::vector<std::filesystem::path>> asked();

}  // namespace galaxy::one_game
