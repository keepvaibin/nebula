// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The disc's RetroAchievements hash, which the import writes beside the pak it builds (<pak>.rahash). A setup that builds
// the pak under another name moves the hash with it.
#pragma once

#include "galaxy/atomic_file.h"

#include <filesystem>
#include <system_error>

namespace galaxy {

inline std::filesystem::path disc_hash_file(std::filesystem::path pak) {
    pak += ".rahash";
    return pak;
}

// `built` took the place of `pak`: its hash does too, and without one an earlier pak's hash goes.
inline void move_disc_hash(const std::filesystem::path& built, const std::filesystem::path& pak) {
    std::error_code error;
    io::move_path(disc_hash_file(built), disc_hash_file(pak), error);
    if (error) std::filesystem::remove(disc_hash_file(pak), error);
}

// `pak` goes, or was never finished.
inline void remove_disc_hash(const std::filesystem::path& pak) {
    std::error_code error;
    std::filesystem::remove(disc_hash_file(pak), error);
}

}  // namespace galaxy
