// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace galaxy {

// What a file picker gave the game: the files it can read by path, and the ones chosen that it could not have. Android
// copies each chosen document where the game reads it, and a copy can fail (a full device, a document that cannot be
// read); the desktop pickers hand over the chosen paths and fail none.
struct PickedFiles {
    std::vector<std::filesystem::path> files;
    unsigned failed = 0;       // chosen, not handed over
    bool storage_low = false;  // a failure was for want of room on the device
    bool no_picker = false;    // no picker could open (Linux with no XDG desktop portal and no Zenity, P-036)

    PickedFiles() = default;
    // A desktop picker's answer: every file chosen is there.
    PickedFiles(std::vector<std::filesystem::path> chosen) : files(std::move(chosen)) {}  // NOLINT: implicit on purpose
};

// What the settings menu tells the player of the files a picker could not hand over; empty when every one came. Each
// text has its row in localization/NebulaText.tsv (tools/nebula_text.py reads this file's capitals).
inline std::string picked_files_problem(const PickedFiles& picked) {
    if (picked.no_picker) return "NO FILE PICKER COULD OPEN: INSTALL XDG-DESKTOP-PORTAL OR ZENITY";
    if (picked.failed == 0u) return {};
    if (picked.storage_low) return "NO ROOM ON THIS DEVICE FOR A FILE CHOSEN: FREE UP SPACE, THEN TRY AGAIN";
    if (picked.failed == 1u) return "A FILE CHOSEN COULD NOT BE READ";
    char text[48];
    std::snprintf(text, sizeof(text), "%u FILES CHOSEN COULD NOT BE READ", picked.failed);
    return text;
}

// A host that keeps a copy of each file it hands to the mod import (iOS keeps a mod taken from the Files folder in
// Documents/Imported, so a failed import loses nothing) is told how each import ended, and lets its copy go once the mod
// is in the mods folder. `handed` is the path the host gave the import; `imported` is true when the import took it
// (added, updated or already there). Called on the import's thread; the hook is set once, before the first hand-over.
using ImportedFileHook = void (*)(const std::filesystem::path& handed, bool imported);

namespace picked_detail {
inline std::atomic<ImportedFileHook> imported_file_hook{nullptr};
}  // namespace picked_detail

inline void set_imported_file_hook(ImportedFileHook hook) noexcept {
    picked_detail::imported_file_hook.store(hook, std::memory_order_release);
}

inline void imported_file(const std::filesystem::path& handed, bool imported) noexcept {
    if (const ImportedFileHook hook = picked_detail::imported_file_hook.load(std::memory_order_acquire)) hook(handed, imported);
}

}  // namespace galaxy
