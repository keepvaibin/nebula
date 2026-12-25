// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Where the denoiser plug-in (NVIDIA NRD, tools/nrd_plugin) lies: in the program's own folder, where Nebula Setup puts it, else
// in the player's data folder, where the settings menu's download puts it. Nebula takes only the file its table names
// (nrd_packages.h): both folders can be written by other programs. Header only, so that the renderer's tests need nothing more.
#pragma once

#include "galaxy/nrd_packages.h"
#include "galaxy/platform_paths.h"
#include "galaxy/sha256.h"

#include <array>
#include <filesystem>
#include <fstream>
#include <vector>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace galaxy {

// This system's archive; null where the plug-in is not made for it (a phone or tablet, an ARM computer other than a Mac).
[[nodiscard]] constexpr const NrdPackage* nrd_package() noexcept {
#if defined(_WIN32) && defined(_M_X64)
    return &kNrdWin64;
#elif defined(__APPLE__) && TARGET_OS_OSX
    return &kNrdMacos;
#elif defined(__linux__) && !defined(__ANDROID__) && defined(__x86_64__)
    return &kNrdLinux64;
#else
    return nullptr;
#endif
}

// Where the settings menu's download goes; empty without a data folder.
[[nodiscard]] inline std::filesystem::path nrd_download_directory() {
    const std::filesystem::path data = nebula_data_directory();
    return data.empty() ? data : data / "plugins" / "nrd";
}

// The folders the plug-in is looked for in, in this order; an empty one is none.
[[nodiscard]] inline std::array<std::filesystem::path, 2> nrd_directories() {
    std::filesystem::path program = program_directory();
#if defined(__APPLE__)
    // A Mac app's plug-ins lie beside its MacOS folder.
    if (program.filename() == "MacOS") return {program.parent_path() / "PlugIns" / "nrd", nrd_download_directory()};
#endif
    if (!program.empty()) program = program / "plugins" / "nrd";
    return {program, nrd_download_directory()};
}

// `file` holds the pinned library, read now. Who loads it holds it against writes first.
[[nodiscard]] inline bool nrd_library_is_pinned(const std::filesystem::path& file) {
    const NrdPackage* const package = nrd_package();
    std::error_code error;
    if (package == nullptr || std::filesystem::file_size(file, error) != package->files[0].size || error) return false;
    std::ifstream in(file, std::ios::binary);
    std::vector<char> bytes(static_cast<std::size_t>(package->files[0].size));
    if (!in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) return false;
    Sha256 hash;
    hash.update(bytes.data(), bytes.size());
    return hash.hex() == package->files[0].sha256;
}

// The library to load; empty when neither folder has it.
[[nodiscard]] inline std::filesystem::path find_nrd_library() {
    if (const NrdPackage* const package = nrd_package(); package != nullptr) {
        for (const std::filesystem::path& folder : nrd_directories()) {
            if (folder.empty()) continue;
            std::filesystem::path file = folder / package->files[0].name;
            if (nrd_library_is_pinned(file)) return file;
        }
    }
    return {};
}

}  // namespace galaxy
