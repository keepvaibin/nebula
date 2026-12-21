// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Where crash dumps and reports go (galaxy/crash_folder.h): --crash-dumps, else the data folder's `crashes` for a player's program
// (the Linux SDL host too: it took the working directory, ~/crashes for a start from the menu), else the working directory's.
#include "galaxy/crash_folder.h"
#include "galaxy/test_temp.h"

#include <fstream>
#include <iostream>
#include <sstream>

namespace {

bool expect(bool condition, const char* message) {
    if (!condition) std::cerr << "FAILED: " << message << '\n';
    return condition;
}

}  // namespace

int main() {
    using galaxy::crash::crash_folder_for;
    using std::filesystem::path;
    bool ok = true;
    const path data = "/home/player/.local/share/Nebula";  // release-check: allow
    ok &= expect(crash_folder_for({}, data, true) == data / "crashes",
                 "a player's program with no --crash-dumps: the data folder's crashes, not the working directory's");
    ok &= expect(crash_folder_for("/tmp/run", data, true) == path("/tmp/run"), "--crash-dumps comes first");
    ok &= expect(crash_folder_for("/tmp/run", {}, false) == path("/tmp/run"), "--crash-dumps for the headless host too");
    ok &= expect(crash_folder_for({}, data, false) == path("crashes"), "the headless host keeps the working directory's");
    ok &= expect(crash_folder_for({}, {}, true) == path("crashes"), "no data folder (no HOME): the working directory's");

    // The hand-over record (MODQA-041): written into a crash folder no report has made yet, whole, and again over the
    // last one; nothing else is left in the folder.
    const path root = galaxy::test_temp_path("nebula-crash-folder");
    std::error_code error;
    std::filesystem::remove_all(root, error);
    const path folder = root / "data" / "crashes";
    const auto read = [](const path& file) {
        std::ifstream in(file, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
    };
    ok &= expect(galaxy::crash::write_hand_over(folder, 4242ul, 133800000000000000ull), "the record is written where no crash folder is yet");
    ok &= expect(read(folder / "restarted") == "4242 133800000000000000\n", "its id and creation time, and a line end");
    ok &= expect(galaxy::crash::write_hand_over(folder, 7ul, 9ull) && read(folder / "restarted") == "7 9\n", "a later start again replaces it");
    std::size_t files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(folder, error)) files += entry.is_regular_file() ? 1u : 0u;
    ok &= expect(files == 1u, "only the record is left in the folder");
    {
        std::ofstream(root / "a file") << "x";
    }
    ok &= expect(!galaxy::crash::write_hand_over(root / "a file" / "crashes", 1ul, 1ull), "a folder that can't be made: false");
    std::filesystem::remove_all(root, error);
    if (!ok) return 1;
    std::cout << "crash folder tests passed\n";
    return 0;
}
