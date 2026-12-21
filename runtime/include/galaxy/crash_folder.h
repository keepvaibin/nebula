// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Where crash dumps and reports go (host_main.cpp crash_folder; docs/using-nebula/command-line-arguments.md --crash-dumps):
// --crash-dumps, else `crashes` in Nebula's data folder for a player's program, else `crashes` in the working directory (the
// headless host's, a test's). The Linux SDL host is a player's program: it took the working directory (a start from the menu
// put ~/crashes in the player's home, an AppImage's beside it) where the docs, Windows and the launchers' data folder say
// the data folder.
#pragma once

#include "galaxy/atomic_file.h"

#include <filesystem>
#include <string>

namespace galaxy::crash {

[[nodiscard]] inline std::filesystem::path crash_folder_for(const std::filesystem::path& crash_dumps,
                                                            const std::filesystem::path& data, bool players_program) {
    if (!crash_dumps.empty()) return crash_dumps;
    if (players_program && !data.empty()) return data / "crashes";
    return std::filesystem::path("crashes");
}

// When the game starts itself again (Windows), the process that took over, for a tool waiting on this one (LumaLink's
// run follows it): `restarted` in the crash folder `folder`, "<id> <creation time>" and a line end. Written whole by
// atomic_file.h, which makes the folder when it is missing (MODQA-041: a crash folder is made only when a report is
// written, so a plain write found no folder, the record was never written, and LumaLink said "The game was closed."
// while the game played on); a reader never sees part of it. False when it could not be written.
[[nodiscard]] inline bool write_hand_over(const std::filesystem::path& folder, unsigned long id, unsigned long long created) {
    return ::galaxy::io::write_file_atomically(folder / "restarted", std::to_string(id) + ' ' + std::to_string(created) + '\n');
}

}  // namespace galaxy::crash
