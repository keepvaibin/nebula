// SPDX-License-Identifier: GPL-3.0-only
// Official Dev Mode's session (dev_session.h): where the file may be, its parent and its age; the start's take. The
// file's form is read in luma.cpp, with the manifest's JSON reader.
#include "galaxy/dev_session.h"

#include "galaxy/atomic_file.h"
#include "galaxy/path_text.h"

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <system_error>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#else
#include <unistd.h>
#endif

namespace galaxy::dev_session {

namespace {

namespace fs = std::filesystem;

// The path as written, made whole and plain (no "..", no link) where it can be.
fs::path settled(const fs::path& path) {
    std::error_code error;
    fs::path whole = fs::weakly_canonical(path, error);
    if (error) whole = path.lexically_normal();
    return whole;
}

// True when `inner` is `folder` or under it, by whole names (case aside on Windows, where names are).
bool within(const fs::path& inner, const fs::path& folder) {
    auto a = inner.begin();
    auto b = folder.begin();
    for (; b != folder.end(); ++a, ++b) {
        if (b->empty()) continue;  // a folder's trailing separator
        if (a == inner.end()) return false;
#if defined(_WIN32)
        const std::wstring& x = a->native();
        const std::wstring& y = b->native();
        if (CompareStringOrdinal(x.c_str(), static_cast<int>(x.size()), y.c_str(), static_cast<int>(y.size()), TRUE) != CSTR_EQUAL) {
            return false;
        }
#else
        if (*a != *b) return false;
#endif
    }
    return true;
}

std::uint64_t parent_process() {
#if defined(_WIN32)
    const DWORD self = GetCurrentProcessId();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    std::uint64_t parent = 0;
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        if (entry.th32ProcessID == self) {
            parent = entry.th32ParentProcessID;
            break;
        }
    }
    CloseHandle(snapshot);
    return parent;
#else
    const pid_t parent = getppid();
    return parent > 1 ? static_cast<std::uint64_t>(parent) : 0u;
#endif
}

fs::path environment_folder(const char* name) {
#if defined(_WIN32)
    wchar_t wide[64] = {};
    for (std::size_t i = 0; name[i] != 0 && i + 1 < std::size(wide); ++i) wide[i] = static_cast<wchar_t>(name[i]);
    const DWORD length = GetEnvironmentVariableW(wide, nullptr, 0);
    if (length == 0) return {};
    std::wstring value(length, L'\0');
    const DWORD written = GetEnvironmentVariableW(wide, value.data(), length);
    value.resize(written);
    fs::path path(value);
#else
    const char* value = std::getenv(name);
    if (value == nullptr) return {};
    fs::path path(value);
#endif
    return path.is_absolute() ? path : fs::path();
}

// LumaLink's own data folder, by its rule (lumalink-core update.rs data_folder): LUMALINK_DATA, else the system's
// per-user place.
fs::path lumalink_folder() {
    if (fs::path data = environment_folder("LUMALINK_DATA"); !data.empty()) return data;
#if defined(_WIN32)
    const fs::path local = environment_folder("LOCALAPPDATA");
    return local.empty() ? fs::path() : local / "LumaLink";
#elif defined(__APPLE__)
    const fs::path home = environment_folder("HOME");
    return home.empty() ? fs::path() : home / "Library" / "Application Support" / "LumaLink";
#else
    if (const fs::path config = environment_folder("XDG_CONFIG_HOME"); !config.empty()) return config / "lumalink";
    const fs::path home = environment_folder("HOME");
    return home.empty() ? fs::path() : home / ".config" / "lumalink";
#endif
}

}  // namespace

Verdict check(const fs::path& file, std::string_view text, const Facts& facts) {
    Verdict verdict;
    std::optional<Session> session = parse(text, verdict.why);
    if (!session) return verdict;
    if (facts.parent_pid == 0 || session->parent_pid != facts.parent_pid) {
        verdict.why = "it was written for another start (its parent_pid is not the process that started the game)";
        return verdict;
    }
    if (session->created < facts.now - kMostAgeSeconds) {
        verdict.why = "it is older than 120 seconds";
        return verdict;
    }
    if (session->created > facts.now + kMostAheadSeconds) {
        verdict.why = "its created time is ahead of this computer's clock";
        return verdict;
    }
    const fs::path place = settled(file).parent_path();
    bool allowed = false;
    for (const fs::path& folder : facts.folders) {
        if (!folder.empty() && within(place, settled(folder))) {
            allowed = true;
            break;
        }
    }
    if (!allowed) {
        verdict.why = "it is not in the system's temporary folder or LumaLink's data folder";
        return verdict;
    }
    verdict.ok = true;
    verdict.session = std::move(*session);
    return verdict;
}

Facts this_start() {
    Facts facts;
    facts.parent_pid = parent_process();
    facts.now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::error_code error;
    if (fs::path temporary = fs::temp_directory_path(error); !error && !temporary.empty()) facts.folders.push_back(temporary);
    if (fs::path lumalink = lumalink_folder(); !lumalink.empty()) facts.folders.push_back(lumalink);
    return facts;
}

Verdict take(const fs::path& file) {
    Verdict verdict;
    std::error_code error;
    const std::uintmax_t bytes = fs::file_size(file, error);
    if (error) {
        verdict.why = "it cannot be read";
        return verdict;
    }
    if (bytes > kMostBytes) {
        verdict.why = "it is larger than 64 KiB";
        return verdict;
    }
    std::string text;
    {
        // Closed before the file is removed: Windows keeps an open file.
        std::ifstream in(file, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if (!in.good() && !in.eof()) {
            verdict.why = "it cannot be read";
            return verdict;
        }
    }
    verdict = check(file, text, this_start());
    if (!verdict.ok) return verdict;
    fs::path ack = file;
    ack += ".ack";
    if (!io::write_file_atomically(ack, verdict.session.nonce)) {
        verdict.ok = false;
        verdict.why = "its .ack could not be written beside it";
        return verdict;
    }
    fs::remove(file, error);  // LumaLink's own to clear if this fails; the session is taken either way
    return verdict;
}

}  // namespace galaxy::dev_session
