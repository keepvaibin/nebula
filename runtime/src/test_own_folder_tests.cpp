// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// No unit test writes into the player's data folder (galaxy/test_own_folder.h).
#include "galaxy/test_own_folder.h"

#include "galaxy/hidden_start.h"
#include "galaxy/launch_args.h"
#include "galaxy/platform_paths.h"

#include <algorithm>
#include <cwctype>
#include <cstdio>
#include <string>

namespace {
int failures = 0;
void expect(bool ok, const char* what) {
    if (ok) return;
    std::printf("FAIL: %s\n", what);
    ++failures;
}
}  // namespace

int main() {
    const std::filesystem::path player = galaxy::test_players_folder();
    const std::filesystem::path own = galaxy::nebula_data_directory();
    expect(!player.empty() && player.is_absolute(), "the player's folder is known");
    expect(galaxy::launch_args().data.empty() && galaxy::launch_args().settings.empty(), "no folder is named here");
    expect(galaxy::host::path_is_within(own, galaxy::test_own_folder()), "with none named, the data folder is the test's own");
    expect(galaxy::test_may_write_to(own), "which it may write to");
    expect(!galaxy::test_may_write_to(player), "the player's is refused");
    expect(!galaxy::test_may_write_to(player / "saves" / ".." / "mods"), "and what is inside it");
    expect(!galaxy::test_may_write_to({}) && !galaxy::test_may_write_to("Nebula"), "and a folder nobody can place");
#if defined(_WIN32)
    std::wstring capitals = player.native();
    std::transform(capitals.begin(), capitals.end(), capitals.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
    expect(!galaxy::test_may_write_to(capitals), "in capitals as well");
#endif
    if (failures == 0) std::puts("own folder: every case holds");
    return failures == 0 ? 0 : 1;
}
