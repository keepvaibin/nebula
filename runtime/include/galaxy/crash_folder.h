// SPDX-License-Identifier: GPL-3.0-only
// Where crash dumps and reports go (host_main.cpp crash_folder; docs/using-nebula/command-line-arguments.md --crash-dumps):
// --crash-dumps, else `crashes` in Nebula's data folder for a player's program, else `crashes` in the working directory (the
// headless host's, a test's). The Linux SDL host is a player's program: it took the working directory (a start from the menu
// put ~/crashes in the player's home, an AppImage's beside it) where the docs, Windows and the launchers' data folder say
// the data folder.
#pragma once

#include <filesystem>

namespace galaxy::crash {

[[nodiscard]] inline std::filesystem::path crash_folder_for(const std::filesystem::path& crash_dumps,
                                                            const std::filesystem::path& data, bool players_program) {
    if (!crash_dumps.empty()) return crash_dumps;
    if (players_program && !data.empty()) return data / "crashes";
    return std::filesystem::path("crashes");
}

}  // namespace galaxy::crash
