// SPDX-License-Identifier: GPL-3.0-only
// Where crash dumps and reports go (galaxy/crash_folder.h): --crash-dumps, else the data folder's `crashes` for a player's program
// (the Linux SDL host too: it took the working directory, ~/crashes for a start from the menu), else the working directory's.
#include "galaxy/crash_folder.h"

#include <iostream>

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
    const path data = "/home/player/.local/share/Nebula";
    ok &= expect(crash_folder_for({}, data, true) == data / "crashes",
                 "a player's program with no --crash-dumps: the data folder's crashes, not the working directory's");
    ok &= expect(crash_folder_for("/tmp/run", data, true) == path("/tmp/run"), "--crash-dumps comes first");
    ok &= expect(crash_folder_for("/tmp/run", {}, false) == path("/tmp/run"), "--crash-dumps for the headless host too");
    ok &= expect(crash_folder_for({}, data, false) == path("crashes"), "the headless host keeps the working directory's");
    ok &= expect(crash_folder_for({}, {}, true) == path("crashes"), "no data folder (no HOME): the working directory's");
    if (!ok) return 1;
    std::cout << "crash folder tests passed\n";
    return 0;
}
