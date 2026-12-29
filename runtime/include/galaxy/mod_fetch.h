// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Downloads the file of a one-click link (mod_link.h) for the mod import. The player was asked before.
#pragma once

#include "galaxy/mod_link.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace galaxy::mods {

inline constexpr std::uint64_t kFetchMost = std::uint64_t{2} << 30u;  // bytes
inline constexpr std::chrono::minutes kFetchLongest{60};              // whole; a stall ends it after 30 s

struct Fetched {
    std::filesystem::path file;  // in a folder of its own; empty: nothing was downloaded, and `message` says why
    std::string message;         // in the menu's words
};

// `link`'s file into a new folder in `mods_folder`, named as an import's staging folder (a start removes one a closed game
// left, mod_import.h apply_pending_updates). Every address on the way is one link allows (mod_link::follows), and the last
// one names a mod's file, before anything is read from it. `progress` gets the bytes so far. Setting `cancel` stops it (it
// is set too when a limit here ends the download).
[[nodiscard]] Fetched fetch_mod(const galaxy::mod_link::Link& link, const std::filesystem::path& mods_folder,
                                std::atomic_bool& cancel, const std::function<void(std::uint64_t)>& progress);
// Removes what fetch_mod downloaded, with its folder. Nothing for any other file.
void drop_fetched(const std::filesystem::path& file) noexcept;

}  // namespace galaxy::mods
