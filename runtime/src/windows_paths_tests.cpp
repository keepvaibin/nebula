// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// windows_paths.h's library_path: the \\?\ form of a long library path, its parts folded; and a library 300 and 255
// characters deep (past MAX_PATH, and under it) with its import beside it, which the plain path cannot load
// (ERROR_FILENAME_EXCED_RANGE), loaded by it (RTQA-019's deep install).
#include "galaxy/windows_paths.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

bool expect(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAILED: %s\n", what);
    }
    return condition;
}

bool folds_long_paths() {
    bool ok = true;
    const std::wstring part(130u, L'p');  // the paths below 268 characters and more
    const std::wstring tail = L"\\" + part + L"\\" + part + L"\\x.dll";
    ok &= expect(galaxy::windows::library_path(L"C:\\a\\x.dll") == L"C:\\a\\x.dll", "a short path stays as it is");
    ok &= expect(galaxy::windows::library_path(L"x.dll") == L"x.dll", "a library's name alone stays as it is");
    const std::wstring under = L"\\" + std::wstring(120u, L'u') + L"\\" + std::wstring(120u, L'u') + L"\\x.dll";
    ok &= expect(under.size() + 2u < MAX_PATH && galaxy::windows::library_path(L"D:" + under) == L"\\\\?\\D:" + under,
                 "a drive path of 250 characters, under MAX_PATH, gains \\\\?\\ (Windows refuses its plain form)");
    ok &= expect(galaxy::windows::library_path(L"D:" + tail) == L"\\\\?\\D:" + tail, "a long drive path gains \\\\?\\");
    ok &= expect(galaxy::windows::library_path(L"D:/" + part + L"/./" + part + L"/x.dll") == L"\\\\?\\D:" + tail,
                 "its '/' become '\\' and its '.' parts go");
    ok &= expect(galaxy::windows::library_path(L"D:\\" + part + L"\\gone\\..\\" + part + L"\\\\x.dll") == L"\\\\?\\D:" + tail,
                 "a '..' part takes the part before it; an empty part goes");
    ok &= expect(galaxy::windows::library_path(L"D:\\..\\..\\" + part + L"\\" + part + L"\\x.dll") == L"\\\\?\\D:" + tail,
                 "a '..' at the root stays at the root");
    ok &= expect(galaxy::windows::library_path(L"\\\\server\\share" + tail) == L"\\\\?\\UNC\\server\\share" + tail,
                 "a long share path gains \\\\?\\UNC\\");
    ok &= expect(galaxy::windows::library_path(L"\\\\?\\D:" + tail) == L"\\\\?\\D:" + tail, "a path in that form stays as it is");
    const std::wstring relative = part + L"\\" + part + L"\\" + part + L"\\x.dll";
    ok &= expect(galaxy::windows::library_path(relative) == relative, "a long relative path stays as it is");
    return ok;
}

// The probe and the library it imports (windows_paths_probe.cpp; their paths the test's arguments) copied into a folder
// under the temporary folder where the probe's path is `length` characters, as a deep install holds the game module, the
// test extension or a mod plugin with what it imports beside it: by the plain path Windows cannot look in that folder for
// the import (ERROR_FILENAME_EXCED_RANGE); by library_path's form it loads, the import from beside it.
bool loads_from_a_deep_folder(const wchar_t* probe, const wchar_t* dependency, std::size_t length) {
    wchar_t temp[MAX_PATH];
    const DWORD temp_length = GetTempPathW(MAX_PATH, temp);
    if (!expect(temp_length > 0u && temp_length < MAX_PATH, "the temporary folder is read")) {
        return false;
    }
    const auto name_of = [](const std::wstring& path) { return path.substr(path.find_last_of(L"\\/") + 1u); };
    const std::wstring first = std::wstring(temp) + L"nebula_paths_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
                               std::to_wstring(length);
    const std::size_t deep = length - 1u - name_of(probe).size();  // the folder's length
    std::wstring folder = first;
    std::vector<std::wstring> made;
    for (wchar_t letter = L'a'; folder.size() + 1u < deep; ++letter) {
        const std::size_t left = deep - folder.size() - 1u;
        folder += L"\\" + std::wstring(left > 100u ? 100u : left, letter);
        made.push_back(folder);
    }
    bool ok = true;
    // Each folder and file by the \\?\ form (the file functions take it at any length).
    const auto long_form = [](const std::wstring& path) { return L"\\\\?\\" + path; };
    ok &= expect(CreateDirectoryW(long_form(first).c_str(), nullptr) != FALSE || GetLastError() == ERROR_ALREADY_EXISTS, "the first folder is made");
    for (const std::wstring& each : made) {
        ok &= expect(CreateDirectoryW(long_form(each).c_str(), nullptr) != FALSE || GetLastError() == ERROR_ALREADY_EXISTS, "a folder is made");
    }
    const std::wstring library = folder + L"\\" + name_of(probe);
    const std::wstring beside = folder + L"\\" + name_of(dependency);
    ok &= expect(CopyFileW(probe, long_form(library).c_str(), FALSE) != FALSE, "the probe is copied in");
    ok &= expect(CopyFileW(dependency, long_form(beside).c_str(), FALSE) != FALSE, "its import is copied in beside it");
    ok &= expect(library.size() == length, "the probe's path is as long as asked");
    if (ok) {
        HMODULE plain = LoadLibraryExW(library.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        const DWORD plain_error = plain == nullptr ? GetLastError() : 0u;
        ok &= expect(plain == nullptr && plain_error == ERROR_FILENAME_EXCED_RANGE,
                     "by its plain path the probe does not load (error 206): the check can fail");
        if (plain != nullptr) {
            FreeLibrary(plain);
        }
        HMODULE loaded = LoadLibraryExW(galaxy::windows::library_path(library).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        ok &= expect(loaded != nullptr, "by library_path's form it loads");
        using Value = int (*)();
        const auto value = loaded != nullptr ? reinterpret_cast<Value>(GetProcAddress(loaded, "galaxy_paths_probe_value")) : nullptr;
        ok &= expect(value != nullptr && value() == 42, "its import from beside it answers");
        wchar_t named[1024] = {};
        ok &= expect(loaded != nullptr && GetModuleFileNameW(loaded, named, 1024u) >= length, "the module loaded is the deep copy");
        if (loaded != nullptr) {
            FreeLibrary(loaded);
        }
    }
    DeleteFileW(long_form(library).c_str());
    DeleteFileW(long_form(beside).c_str());
    for (auto each = made.rbegin(); each != made.rend(); ++each) {
        RemoveDirectoryW(long_form(*each).c_str());
    }
    RemoveDirectoryW(long_form(first).c_str());
    return ok;
}

}  // namespace

// Arguments: the probe's path, its import's path (CMakeLists.txt).
int wmain(int argc, wchar_t** argv) {
    bool ok = folds_long_paths();
    ok &= expect(argc == 3, "the probe's and its import's paths are given");
    ok &= argc == 3 && loads_from_a_deep_folder(argv[1], argv[2], 300u);
    // Under MAX_PATH: the game module in a 240-character folder (RTQA-019).
    ok &= argc == 3 && loads_from_a_deep_folder(argv[1], argv[2], 255u);
    std::printf(ok ? "windows paths tests passed\n" : "windows paths tests FAILED\n");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
