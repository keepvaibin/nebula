// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// xess_library.h.
#include "galaxy/render/xess_library.h"

#include "locked_file.h"

#include "galaxy/platform_paths.h"
#include "galaxy/windows_paths.h"

#include <SoftPub.h>
#include <WinTrust.h>

#include <cstdlib>
#include <iostream>
#include <mutex>

#pragma comment(lib, "wintrust.lib")

namespace galaxy::render::xess_library {

namespace {

// An Authenticode signature chaining to a root Windows trusts.
bool signature_trusted(const wchar_t* path) {
    WINTRUST_FILE_INFO file{};
    file.cbStruct = sizeof(file);
    file.pcwszFilePath = path;
    WINTRUST_DATA data{};
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &file;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG result = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    (void)WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    return result == ERROR_SUCCESS;
}

}  // namespace

std::wstring directory() {
    const std::filesystem::path data = galaxy::nebula_data_directory();
    if (data.empty()) {
        return std::wstring{};
    }
    return (data / L"vendor" / L"xess-3.0.2").wstring();
}

// `name` from the XeSS folder once its signature is checked; null when absent, unsigned or not loadable.
static HMODULE load_signed(const wchar_t* name) {
    const std::wstring folder = directory();
    if (folder.empty()) {
        return nullptr;
    }
    const std::wstring path = galaxy::windows::library_path(folder + L"\\" + name);  // any length
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return nullptr;
    }
    // Held from the check to the load: the file checked is the file loaded.
    const LockedFile held(path.c_str());
    if (!held.held()) {
        std::wcerr << L"[xess] " << name << L" could not be opened: not loaded\n";
        return nullptr;
    }
    if (!signature_trusted(path.c_str())) {
        std::wcerr << L"[xess] " << name << L" is not signed: not loaded\n";
        return nullptr;
    }
    const HMODULE library = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (library == nullptr) {
        std::wcerr << L"[xess] " << name << L" did not load\n";
    }
    return library;
}

HMODULE module() noexcept {
    static std::once_flag once;
    static HMODULE library = nullptr;
    std::call_once(once, [] { library = load_signed(L"libxess.dll"); });
    return library;
}

HMODULE xell_module() noexcept {
    static std::once_flag once;
    static HMODULE library = nullptr;
    std::call_once(once, [] { library = load_signed(L"libxell.dll"); });
    return library;
}

}  // namespace galaxy::render::xess_library
