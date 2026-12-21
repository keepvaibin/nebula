// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A picker's answer (galaxy/picked_files.h, P-342): a desktop picker's paths are every file chosen and no problem; a file
// Android could not copy is said, for want of room or not, one or several, with what the others gave. A problem left
// unsaid (the failure dropped) or a full device not named is refused.
#include "galaxy/picked_files.h"

#include <iostream>
#include <stdexcept>

namespace {
void check(bool value, const char* label) {
    if (!value) throw std::runtime_error(label);
}
}  // namespace

int main() {
    try {
        const galaxy::PickedFiles chosen(std::vector<std::filesystem::path>{"a.luma", "b.zip"});
        check(chosen.files.size() == 2u && chosen.failed == 0u && !chosen.storage_low, "a desktop picker's paths are every file");
        check(galaxy::picked_files_problem(chosen).empty(), "nothing to say when every file came");
        check(galaxy::picked_files_problem(galaxy::PickedFiles{}).empty(), "nothing to say when the picker is cancelled");

        galaxy::PickedFiles full;
        full.failed = 1u;
        full.storage_low = true;
        check(galaxy::picked_files_problem(full).find("NO ROOM") != std::string::npos, "a full device is named");

        galaxy::PickedFiles one(std::vector<std::filesystem::path>{"a.mii"});
        one.failed = 1u;
        check(galaxy::picked_files_problem(one) == "A FILE CHOSEN COULD NOT BE READ", "one file that could not be copied");
        one.failed = 3u;
        check(galaxy::picked_files_problem(one) == "3 FILES CHOSEN COULD NOT BE READ", "several, counted");
        check(one.files.size() == 1u, "the files that came stay with the problem");
        // A picker that could not open is said, not taken for a cancel (P-036).
        galaxy::PickedFiles none;
        none.no_picker = true;
        check(galaxy::picked_files_problem(none).find("ZENITY") != std::string::npos, "a picker that could not open is named");
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
    std::cout << "picked files: all passed\n";
    return 0;
}
