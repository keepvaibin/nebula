// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A test that opened the settings menu and pressed Apply once wrote its default settings over a player's (2026-12-28). So
// before a test's main the data folder is moved to one of its own, by the variable the program finds it with
// (platform_paths.h), which also holds for a test that empties --data and --settings. Were it still the player's, the test
// fails here, with nothing written.
#include "galaxy/test_own_folder.h"

#include "galaxy/hidden_start.h"
#include "galaxy/platform_paths.h"
#include "galaxy/test_temp.h"

#include <cstdio>
#include <cstdlib>
#include <system_error>

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#include <Shlobj.h>
#else
#include <pwd.h>
#include <unistd.h>
#endif

namespace galaxy {

std::filesystem::path test_players_folder() {
#if defined(_WIN32)
    wchar_t local[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, local))) return {};
    return std::filesystem::path(local) / L"Nebula";
#else
    const passwd* const account = getpwuid(getuid());
    if (account == nullptr || account->pw_dir == nullptr) return {};
#if defined(__APPLE__)
    return std::filesystem::path(account->pw_dir) / "Library" / "Application Support" / "Nebula";
#else
    return std::filesystem::path(account->pw_dir) / ".local" / "share" / "Nebula";
#endif
#endif
}

const std::filesystem::path& test_own_folder() {
    static const std::filesystem::path folder = test_temp_path("nebula-test-data");
    return folder;
}

bool test_may_write_to(const std::filesystem::path& data) {
    const std::filesystem::path player = test_players_folder();
    return !data.empty() && data.is_absolute() && !player.empty() && !host::path_is_within(data, player);
}

namespace {

struct OwnFolder {
    OwnFolder() {
        const std::filesystem::path& own = test_own_folder();
#if defined(_WIN32)
        (void)_wputenv_s(L"LOCALAPPDATA", own.c_str());
#elif defined(__APPLE__)
        (void)setenv("HOME", own.c_str(), 1);
#else
        (void)setenv("XDG_DATA_HOME", own.c_str(), 1);
#endif
        if (!test_may_write_to(nebula_data_directory())) {
            std::fputs("FAIL: this test would write into the player's own Nebula folder; it is not run\n", stderr);
            std::fflush(stderr);
            std::_Exit(1);
        }
    }
    ~OwnFolder() {
        std::error_code error;
        std::filesystem::remove_all(test_own_folder(), error);
    }
    OwnFolder(const OwnFolder&) = delete;
    OwnFolder& operator=(const OwnFolder&) = delete;
};
const OwnFolder s_own_folder;

}  // namespace
}  // namespace galaxy
