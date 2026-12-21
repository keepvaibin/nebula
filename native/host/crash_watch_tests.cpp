// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The crash watcher (crash_watch.h) with a real watcher process: this program, started again with --crash-watch.
// A dump request that gives up while the watcher still writes its dump, then a second request: the second gets its
// own answer and file (P-045: the late answer of the first woke it, and it took that answer as its own). ST13: each dump's
// name carries the millisecond and the process's count of dumps, a caller's path too short for the name gets no dump, and
// a folder too long for the request's path starts no watcher (the game's own writer then writes the dump).
#include "crash_watch.h"

#include <dbghelp.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace {

bool expect(bool condition, const char* what) {
    if (!condition) std::printf("FAILED: %s\n", what);
    return condition;
}

// A run of decimal digits at p (exactly `exact` of them, or one or more when 0), moved past; false when there is none.
bool digits(const wchar_t*& p, int exact, unsigned long long& value) {
    value = 0;
    int count = 0;
    while (*p >= L'0' && *p <= L'9' && (exact == 0 || count < exact)) {
        value = value * 10u + static_cast<unsigned>(*p - L'0');
        ++p;
        ++count;
    }
    return count > 0 && (exact == 0 || count == exact);
}

// The count at the end of a dump's name (kind-YYYYMMDD-HHMMSS-mmm-pid-count.dmp), or -1 when the name has not that form.
long dump_count(const wchar_t* path, const wchar_t* kind) {
    const wchar_t* name = std::wcsrchr(path, L'\\');
    name = name != nullptr ? name + 1 : path;
    const std::size_t kind_length = std::wcslen(kind);
    if (std::wcsncmp(name, kind, kind_length) != 0) return -1;
    const wchar_t* p = name + kind_length;
    unsigned long long date = 0, time = 0, ms = 0, pid = 0, count = 0;
    const auto dash = [&p] { return *p++ == L'-'; };
    if (!dash() || !digits(p, 8, date) || !dash() || !digits(p, 6, time) || !dash() || !digits(p, 3, ms) || !dash() ||
        !digits(p, 0, pid) || !dash() || !digits(p, 0, count) || std::wcscmp(p, L".dmp") != 0) {
        return -1;
    }
    if (pid != GetCurrentProcessId() || date < 20000101u || time > 235959u) return -1;
    return static_cast<long>(count);
}

std::size_t files_in(const std::filesystem::path& folder) {
    std::error_code ignored;
    std::size_t count = 0;
    for (auto it = std::filesystem::directory_iterator(folder, ignored); it != std::filesystem::directory_iterator(); it.increment(ignored)) {
        ++count;
    }
    return count;
}

}  // namespace

int main(int argc, char** argv) {
    namespace cw = galaxy::crash_watch;
    if (argc >= 2 && std::strcmp(argv[1], cw::kSwitch) == 0) return cw::run(argc, argv);
    namespace fs = std::filesystem;
    if (argc >= 2 && std::strcmp(argv[1], "--long-folder") == 0) {
        // ST13: a folder whose path does not fit the request's room (kCrashPathChars) starts no watcher.
        const fs::path folder = fs::temp_directory_path() / std::wstring(1100, L'f');
        cw::start(folder, std::chrono::steady_clock::now());
        wchar_t path[64];
        DWORD error = 0, snapshot = 0;
        const cw::Result result = cw::write_dump(GetCurrentThreadId(), nullptr, MiniDumpNormal, path, 64, &error, &snapshot, 2000, L"long");
        return result == cw::Result::kNoWatcher ? 0 : 1;
    }
    const fs::path folder = fs::temp_directory_path() / ("galaxy_crash_watch_tests-" + std::to_string(GetCurrentProcessId()));
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    fs::create_directories(folder);
    // Memory a full dump writes: far more than a 20 ms wait.
    std::vector<unsigned char> memory(384u << 20);
    for (std::size_t i = 0; i < memory.size(); i += 4096) memory[i] = static_cast<unsigned char>(i >> 12);

    cw::start(folder, std::chrono::steady_clock::now());
    bool passed = true;
    wchar_t path[1024];
    DWORD error = 0, snapshot = 0;
    // The watcher is ready once it has the game open: a small dump with a long wait.
    cw::Result result = cw::Result::kNoWatcher;
    // Its start is waited for until the deadline, which only reports that it never came (N-1073).
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (result == cw::Result::kNoWatcher && std::chrono::steady_clock::now() < deadline) {
        result = cw::write_dump(GetCurrentThreadId(), nullptr, MiniDumpNormal, path, 1024, &error, &snapshot, 30000, L"ready");
        if (result == cw::Result::kNoWatcher) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    passed &= expect(result == cw::Result::kWritten, "the watcher writes a dump");

    wchar_t first[1024];
    result = cw::write_dump(GetCurrentThreadId(), nullptr, MiniDumpWithFullMemory, first, 1024, &error, &snapshot, 20, L"first");
    passed &= expect(result == cw::Result::kFailed && error == WAIT_TIMEOUT, "a full dump outlasts a 20 ms wait");

    wchar_t second[1024];
    result = cw::write_dump(GetCurrentThreadId(), nullptr, MiniDumpNormal, second, 1024, &error, &snapshot, 60000, L"second");
    passed &= expect(result == cw::Result::kWritten, "the next request is answered");
    passed &= expect(std::wcsstr(second, L"second") != nullptr && fs::is_regular_file(second, ignored) &&
                         fs::file_size(second, ignored) > 0u,
                     "its answer is its own: its dump file is written when it returns");
    passed &= expect(fs::is_regular_file(first, ignored), "the first dump was written too");

    // ST13: the names. Each carries the millisecond and the process's count: the three dumps are three files.
    const long count_ready = dump_count(path, L"ready"), count_first = dump_count(first, L"first"),
               count_second = dump_count(second, L"second");
    passed &= expect(count_ready >= 1 && count_first == count_ready + 1 && count_second == count_first + 1,
                     "each dump's name carries the date, the millisecond, the process and its count of dumps");

    // ST13: a caller's path too short for the name: no dump, and the caller is told why.
    const std::size_t before = files_in(folder);
    wchar_t tiny[12];
    error = 0;
    result = cw::write_dump(GetCurrentThreadId(), nullptr, MiniDumpNormal, tiny, 12, &error, &snapshot, 60000, L"tiny");
    passed &= expect(result == cw::Result::kFailed && error == ERROR_INSUFFICIENT_BUFFER && files_in(folder) == before,
                     "a path too short for the dump's name writes no dump (never a cut name)");
    result = cw::write_dump(GetCurrentThreadId(), nullptr, MiniDumpNormal, second, 1024, &error, &snapshot, 60000, L"after");
    passed &= expect(result == cw::Result::kWritten, "the watcher answers the next request after a refused one");

    // ST13: a folder too long for the request's path: no watcher (the test, started again, says so by its exit).
    {
        wchar_t self[MAX_PATH];
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        std::wstring command = L"\"" + std::wstring(self) + L"\" --long-folder";
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        DWORD code = 99;
        if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
            WaitForSingleObject(process.hProcess, 60000);
            GetExitCodeProcess(process.hProcess, &code);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
        }
        passed &= expect(code == 0u, "a folder too long for the request's path starts no watcher");
    }

    fs::remove_all(folder, ignored);
    if (!passed) return 1;
    std::printf("crash watch tests passed\n");
    return 0;
}
