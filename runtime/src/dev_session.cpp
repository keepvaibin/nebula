// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Official Dev Mode's session (dev_session.h): where the file may be, its parent and its age; the start's take. The
// file's form is read in luma.cpp, with the manifest's JSON reader.
#include "galaxy/dev_session.h"

#include "galaxy/atomic_file.h"
#include "galaxy/path_text.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <system_error>
#include <utility>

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
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <sys/sysctl.h>
#else
#include <ctime>
#include <fstream>
#endif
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

std::uint64_t parent_of(std::uint64_t process) {
#if defined(_WIN32)
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    std::uint64_t parent = 0;
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        if (entry.th32ProcessID == process) {
            parent = entry.th32ParentProcessID;
            break;
        }
    }
    CloseHandle(snapshot);
    return parent;
#else
    (void)process;  // Linux and macOS: only this process's parent is asked for
    const pid_t parent = getppid();
    return parent > 1 ? static_cast<std::uint64_t>(parent) : 0u;
#endif
}

std::uint64_t own_process() {
#if defined(_WIN32)
    return GetCurrentProcessId();
#else
    return static_cast<std::uint64_t>(getpid());
#endif
}

#if defined(_WIN32)
std::wstring program_of(std::uint64_t process) {
    const HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(process));
    if (handle == nullptr) return {};
    std::wstring path(32768u, L'\0');
    DWORD length = static_cast<DWORD>(path.size());
    if (QueryFullProcessImageNameW(handle, 0, path.data(), &length) == FALSE) length = 0;
    CloseHandle(handle);
    path.resize(length);
    return path;
}

// True when this process is <name>-x86-64-v2.exe and `process` is <name>.exe beside it: the AVX2 program, whose entry runs
// this build in its place on an older CPU (host_entry_win32.cpp) before any of the program's own code.
bool runs_in_place_of(std::uint64_t process) {
    constexpr std::wstring_view kBaseline = L"-x86-64-v2.exe";
    std::wstring own = program_of(GetCurrentProcessId());
    const std::wstring other = program_of(process);
    if (own.size() <= kBaseline.size() || other.empty()) return false;
    const std::size_t stem = own.size() - kBaseline.size();
    if (CompareStringOrdinal(own.c_str() + stem, -1, kBaseline.data(), -1, TRUE) != CSTR_EQUAL) return false;
    own.resize(stem);
    own += L".exe";
    return CompareStringOrdinal(own.c_str(), -1, other.c_str(), -1, TRUE) == CSTR_EQUAL;
}
#endif

// When a process started: `order` compares with another process's on this computer, `unix_seconds` with a clock's time.
struct Started {
    std::uint64_t order = 0;  // 0: it cannot be read
    std::int64_t unix_seconds = 0;
};

Started started(std::uint64_t pid) {
    Started out;
#if defined(_WIN32)
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (process == nullptr) return out;
    FILETIME made{}, ended{}, kernel{}, user{};
    if (GetProcessTimes(process, &made, &ended, &kernel, &user) != FALSE) {
        out.order = std::uint64_t{made.dwHighDateTime} << 32u | made.dwLowDateTime;  // 100 ns since 1601
        out.unix_seconds = static_cast<std::int64_t>(out.order / 10000000u) - 11644473600;
    }
    CloseHandle(process);
#elif defined(__APPLE__)
    int name[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, static_cast<int>(pid)};
    kinfo_proc info{};
    std::size_t size = sizeof(info);
    if (sysctl(name, 4u, &info, &size, nullptr, 0u) == 0 && size == sizeof(info)) {
        const timeval& made = info.kp_proc.p_starttime;
        out.order = static_cast<std::uint64_t>(made.tv_sec) * 1000000u + static_cast<std::uint64_t>(made.tv_usec);
        out.unix_seconds = made.tv_sec;
    }
#else
    // /proc/<pid>/stat: the name is in parentheses and may hold anything; the start is the 20th field after it, in clock
    // ticks since this computer started. The two clocks beside each other give when that was.
    std::ifstream stat("/proc/" + std::to_string(pid) + "/stat");
    std::string text;
    std::getline(stat, text, '\0');
    std::size_t at = text.rfind(')');
    for (int field = 0; field < 20 && at != std::string::npos; ++field) at = text.find(' ', at + 1u);
    timespec wall{}, since_start{};
    const long ticks = sysconf(_SC_CLK_TCK);
    if (at != std::string::npos && ticks > 0 && clock_gettime(CLOCK_REALTIME, &wall) == 0 && clock_gettime(CLOCK_BOOTTIME, &since_start) == 0) {
        const std::uint64_t start = std::strtoull(text.c_str() + at + 1u, nullptr, 10);
        out.order = start + 1u;  // 0 is kept for "unknown"
        out.unix_seconds = static_cast<std::int64_t>(wall.tv_sec) - static_cast<std::int64_t>(since_start.tv_sec) +
                           static_cast<std::int64_t>(start / static_cast<std::uint64_t>(ticks));
    }
#endif
    return out;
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
    if (facts.parent_started == 0) {
        verdict.why = "when the process that started the game started cannot be read";
        return verdict;
    }
    if (facts.parent_started > session->created + kParentSlackSeconds) {
        verdict.why = "it is older than the process that started the game, so another one wrote it";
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
    // A process number is given again once its process ended: one that started after this start is no parent of it.
    std::uint64_t parent = parent_of(own_process());
#if defined(_WIN32)
    // Started in the AVX2 program's place, the session was written for the start above that one.
    if (runs_in_place_of(parent)) parent = parent_of(parent);
#endif
    const Started theirs = parent == 0u ? Started{} : started(parent);
    const Started own = started(own_process());
    if (theirs.order == 0u || own.order == 0u || theirs.order <= own.order) {
        facts.parent_pid = parent;
        facts.parent_started = own.order == 0u ? 0 : theirs.unix_seconds;
    }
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

std::optional<std::string> read_own(const fs::path& file, std::string& why) {
    std::string text(static_cast<std::size_t>(kMostBytes) + 1u, '\0');
    std::size_t have = 0;
    why = "it cannot be read";
#if defined(_WIN32)
    // The system's temporary folder and LumaLink's are this user's own on Windows, by their permissions.
    const HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                      FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);  // a folder opens too, to be told as one
    if (handle == INVALID_HANDLE_VALUE) return std::nullopt;
    struct Close {
        HANDLE handle;
        ~Close() { CloseHandle(handle); }
    } close{handle};
    FILE_ATTRIBUTE_TAG_INFO kind{};
    if (GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &kind, sizeof(kind)) == FALSE) return std::nullopt;
    if ((kind.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0u) {
        why = "it is a link or a folder, not a file";
        return std::nullopt;
    }
    while (have < text.size()) {
        DWORD got = 0;
        if (ReadFile(handle, text.data() + have, static_cast<DWORD>(text.size() - have), &got, nullptr) == FALSE) return std::nullopt;
        if (got == 0u) break;
        have += got;
    }
#else
    const int handle = ::open(file.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (handle < 0) {
        if (errno == ELOOP) why = "it is a link or a folder, not a file";
        return std::nullopt;
    }
    struct Close {
        int handle;
        ~Close() { ::close(handle); }
    } close{handle};
    struct stat kind {};
    if (::fstat(handle, &kind) != 0) return std::nullopt;
    if (!S_ISREG(kind.st_mode)) {
        why = "it is a link or a folder, not a file";
        return std::nullopt;
    }
    // The temporary folder is every user's: a file another one made, or can write to, says nothing about this start. A
    // group of this user's own (what a umask of 002 is for) is this user.
    if (kind.st_uid != ::geteuid()) {
        why = "it is another user's file";
        return std::nullopt;
    }
    if ((kind.st_mode & S_IWOTH) != 0u || ((kind.st_mode & S_IWGRP) != 0u && kind.st_gid != ::getegid())) {
        why = "other users can write to it";
        return std::nullopt;
    }
    while (have < text.size()) {
        const ssize_t got = ::read(handle, text.data() + have, text.size() - have);
        if (got < 0 && errno == EINTR) continue;
        if (got < 0) return std::nullopt;
        if (got == 0) break;
        have += static_cast<std::size_t>(got);
    }
#endif
    if (have > kMostBytes) {
        why = "it is larger than 64 KiB";
        return std::nullopt;
    }
    why.clear();
    text.resize(have);
    return text;
}

Verdict take(const fs::path& file) {
    Verdict verdict;
    std::error_code error;
    const std::optional<std::string> read = read_own(file, verdict.why);  // closed here: Windows keeps an open file
    if (!read) return verdict;
    const std::string& text = *read;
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
