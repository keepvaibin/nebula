// SPDX-License-Identifier: GPL-3.0-only
// Official Dev Mode's session (dev_session.h): where the file may be, its parent and its age; the start's take. The
// file's form is read in luma.cpp, with the manifest's JSON reader.
#include "galaxy/dev_session.h"

#include "galaxy/atomic_file.h"
#include "galaxy/path_text.h"

#include <chrono>
#include <cstdio>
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

namespace {

// A JSON string of `text` (UTF-8): quotes, backslashes and control characters escaped.
std::string json_string(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20u) {
            char escaped[8];
            std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
            out += escaped;
        } else {
            out += c;
        }
    }
    return out + "\"";
}

std::string json_list(const std::vector<std::string>& items) {
    std::string out = "[";
    for (std::size_t i = 0; i < items.size(); ++i) out += (i == 0 ? "" : ",") + json_string(items[i]);
    return out + "]";
}

// Unix seconds as "YYYY-MM-DDTHH:MM:SSZ" (the proleptic Gregorian calendar, by days since 1970-01-01).
std::string utc_text(std::int64_t seconds) {
    std::int64_t days = seconds / 86400;
    std::int64_t rest = seconds % 86400;
    if (rest < 0) {
        rest += 86400;
        --days;
    }
    days += 719468;
    const std::int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const std::int64_t of_era = days - era * 146097;
    const std::int64_t year_of_era = (of_era - of_era / 1460 + of_era / 36524 - of_era / 146096) / 365;
    const std::int64_t day_of_year = of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    const std::int64_t month_index = (5 * day_of_year + 2) / 153;
    const std::int64_t day = day_of_year - (153 * month_index + 2) / 5 + 1;
    const std::int64_t month = month_index < 10 ? month_index + 3 : month_index - 9;
    const std::int64_t year = year_of_era + era * 400 + (month <= 2 ? 1 : 0);
    char text[40];
    std::snprintf(text, sizeof(text), "%04lld-%02lld-%02lldT%02lld:%02lld:%02lldZ", static_cast<long long>(year),
                  static_cast<long long>(month), static_cast<long long>(day), static_cast<long long>(rest / 3600),
                  static_cast<long long>(rest / 60 % 60), static_cast<long long>(rest % 60));
    return text;
}

std::uint64_t own_process() {
#if defined(_WIN32)
    return GetCurrentProcessId();
#else
    return static_cast<std::uint64_t>(getpid());
#endif
}

}  // namespace

std::string session_text(const Session& session) {
    std::vector<std::string> watch;
    for (const fs::path& path : session.watch) watch.push_back(galaxy::path_text(path));
    std::vector<std::string> mandatory;
    for (const fs::path& path : session.mandatory) mandatory.push_back(galaxy::path_text(path));
    const std::string_view save = session.saves == Saves::Main ? "main" : session.saves == Saves::Preset120 ? "preset:120stars" : "isolated";
    return "{\"format\":1,\"nonce\":" + json_string(session.nonce) + ",\"parent_pid\":" + std::to_string(session.parent_pid) +
           ",\"dev_mods\":" + json_list(session.dev_mods) + ",\"watch\":" + json_list(watch) + ",\"save\":" + json_string(save) +
           ",\"mandatory\":" + json_list(mandatory) + ",\"created\":" + json_string(utc_text(session.created)) + "}";
}

bool mandatory_played_in_place(const Session& session, std::string_view mandatory_id) {
    for (const std::string& id : session.dev_mods) {
        if (id == mandatory_id) return true;
    }
    return false;
}

fs::path hand_on(const Session& session, std::uint64_t parent_pid) {
    std::error_code error;
    const fs::path temporary = fs::temp_directory_path(error);
    if (error || temporary.empty()) return {};
    Session next = session;
    next.parent_pid = parent_pid;
    next.created = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const fs::path file = temporary / ("nebula-dev-session-" + std::to_string(own_process()) + "-" + session.nonce + ".json");
    if (!io::write_file_atomically(file, session_text(next))) return {};
    return file;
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
