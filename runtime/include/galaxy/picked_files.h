// SPDX-License-Identifier: GPL-3.0-only
#pragma once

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

}  // namespace galaxy
