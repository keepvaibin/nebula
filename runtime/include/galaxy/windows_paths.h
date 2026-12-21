// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Windows text of any length: an environment variable's value, the running program's path, a library's path.
#pragma once

#if defined(_WIN32)
#include "galaxy/windows_api.h"

#include <string>
#include <string_view>

namespace galaxy::windows {

// The value of an environment variable; empty when it is not set or is empty.
[[nodiscard]] inline std::wstring environment_text(const wchar_t* name) {
    std::wstring value(64u, L'\0');
    for (;;) {
        const DWORD length = GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size()));
        if (length == 0u) {
            return {};
        }
        const bool fits = length < value.size();
        value.resize(length);
        if (fits) {
            return value;
        }
    }
}

// The full path of the running program; empty when it cannot be read.
[[nodiscard]] inline std::wstring executable_path() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0u) {
            return {};
        }
        if (length < path.size()) {
            path.resize(length);
            return path;
        }
        if (path.size() >= 65536u) {
            return {};
        }
        path.resize(path.size() * 2u);
    }
}

// The length from which library_path gives a path its \\?\ form. Loading a library with what it imports, Windows refuses
// its plain path from 251 characters, below MAX_PATH, whatever the file's name (measured on Windows 11 in a
// long-path-aware program with Windows' long paths on: 250 loads, 251 fails with ERROR_FILENAME_EXCED_RANGE, 206); the
// game module in a 240-character folder, 253, stopped the game at its start (RTQA-019). Under 251 by a margin.
inline constexpr std::size_t kLibraryLongFrom = 240u;

// A library's full path as LoadLibraryExW takes it at any length. From kLibraryLongFrom characters on the \\?\ form,
// which loads at any length. That form takes no '/' and no "." or ".." parts: the separators become '\', the parts are
// folded. A drive's path gains \\?\, a share's \\?\UNC\; a shorter path, a relative one and one already in that form
// come back unchanged.
[[nodiscard]] inline std::wstring library_path(std::wstring path) {
    if (path.size() < kLibraryLongFrom || path.starts_with(L"\\\\?\\")) {
        return path;
    }
    for (wchar_t& c : path) {
        c = c == L'/' ? L'\\' : c;
    }
    const bool drive = path.size() > 2u && path[1] == L':' && path[2] == L'\\';
    std::size_t root = drive ? 2u : std::wstring::npos;
    if (!drive && path.starts_with(L"\\\\")) {
        const std::size_t server = path.find(L'\\', 2u);
        root = server == std::wstring::npos ? server : path.find(L'\\', server + 1u);
    }
    if (root == std::wstring::npos) {
        return path;
    }
    std::wstring out = drive ? L"\\\\?\\" + path.substr(0u, 2u) : L"\\\\?\\UNC\\" + path.substr(2u, root - 2u);
    const std::size_t kept = out.size();
    for (std::size_t at = root; at < path.size();) {
        const std::size_t found = path.find(L'\\', at + 1u);
        const std::size_t next = found == std::wstring::npos ? path.size() : found;
        const std::wstring_view part(path.data() + at + 1u, next - at - 1u);
        if (part == L"..") {
            const std::size_t cut = out.rfind(L'\\');
            out.resize(cut != std::wstring::npos && cut >= kept ? cut : out.size());
        } else if (!part.empty() && part != L".") {
            out.append(1u, L'\\').append(part);
        }
        at = next;
    }
    return out;
}

}  // namespace galaxy::windows
#endif
