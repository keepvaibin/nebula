// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// xess_library.h.
#include "galaxy/render/xess_library.h"

#include "locked_file.h"

#include "galaxy/platform_paths.h"
#include "galaxy/vendor_download.h"
#include "galaxy/windows_paths.h"

#include <cstdlib>
#include <iostream>
#include <mutex>

namespace galaxy::render::xess_library {

std::wstring directory() {
    const std::filesystem::path data = galaxy::nebula_data_directory();
    if (data.empty()) {
        return std::wstring{};
    }
    return (data / L"vendor" / L"xess-3.0.2").wstring();
}

HMODULE load_pinned(const std::wstring& folder, const wchar_t* name) noexcept {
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
    // A signature alone would take any signed library under this name; the pinned SHA-256 takes Intel's file and no other.
    if (!vendor_download::is_pinned(vendor_download::Package::Xess, path)) {
        std::wcerr << L"[xess] " << name << L" is not the file Nebula fetches from Intel: not loaded\n";
        return nullptr;
    }
    // What it imports comes from the program's folder and System32 (Intel's two need nothing else), never from the XeSS
    // folder, which any program can write.
    const HMODULE library = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (library == nullptr) {
        std::wcerr << L"[xess] " << name << L" did not load\n";
    }
    return library;
}

HMODULE module() noexcept {
    static std::once_flag once;
    static HMODULE library = nullptr;
    std::call_once(once, [] { library = load_pinned(directory(), L"libxess.dll"); });
    return library;
}

HMODULE xell_module() noexcept {
    static std::once_flag once;
    static HMODULE library = nullptr;
    std::call_once(once, [] { library = load_pinned(directory(), L"libxell.dll"); });
    return library;
}

}  // namespace galaxy::render::xess_library
