// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The crash watcher (crash_watch.h) with a real watcher process: this program, started again with --crash-watch.
// A dump request that gives up while the watcher still writes its dump, then a second request: the second gets its
// own answer and file (P-045: the late answer of the first woke it, and it took that answer as its own). ST13: each dump's
// name carries the millisecond and the process's count of dumps, a caller's path too short for the name gets no dump, and
// a folder too long for the request's path starts no watcher (the game's own writer then writes the dump). A watcher
// that is still starting is waited for, one that ended is not, and the game's own dump never stops its threads.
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

// This program started again with `mode` (and the folder): its exit code, or 98 when it still ran after a minute.
DWORD run_again(const wchar_t* mode, const std::filesystem::path& folder) {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring command = L"\"" + std::wstring(self) + L"\" " + mode + L" \"" + folder.wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) return 99;
    DWORD code = 98;
    if (WaitForSingleObject(process.hProcess, 60000) == WAIT_OBJECT_0) {
        GetExitCodeProcess(process.hProcess, &code);
    } else {
        TerminateProcess(process.hProcess, 98);
        WaitForSingleObject(process.hProcess, 10000);
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return code;
}

// The exception's code a dump file holds, 0 when it holds none (or is no dump).
DWORD exception_in(const wchar_t* path) {
    const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return 0;
    DWORD code = 0;
    if (const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr)) {
        if (void* const view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0)) {
            const HMODULE dbghelp = LoadLibraryW(L"dbghelp.dll");
            const auto read = dbghelp != nullptr
                                  ? reinterpret_cast<decltype(&MiniDumpReadDumpStream)>(GetProcAddress(dbghelp, "MiniDumpReadDumpStream"))
                                  : nullptr;
            void* stream = nullptr;
            ULONG size = 0;
            if (read != nullptr && read(view, ExceptionStream, nullptr, &stream, &size) && stream != nullptr) {
                code = static_cast<const MINIDUMP_EXCEPTION_STREAM*>(stream)->ExceptionRecord.ExceptionCode;
            }
            UnmapViewOfFile(view);
        }
        CloseHandle(mapping);
    }
    CloseHandle(file);
    return code;
}

constexpr const wchar_t* kWatcherStart = L"GALAXY_CRASH_WATCH_TEST_START";  // to the watcher: milliseconds late, or "gone"

}  // namespace

int main(int argc, char** argv) {
    namespace cw = galaxy::crash_watch;
    if (argc >= 2 && std::strcmp(argv[1], cw::kSwitch) == 0) {
        wchar_t how[16] = L"";
        if (GetEnvironmentVariableW(kWatcherStart, how, 16) != 0) {
            if (std::wcscmp(how, L"gone") == 0) return 9;
            Sleep(std::wcstoul(how, nullptr, 10));
        }
        return cw::run(argc, argv);
    }
    namespace fs = std::filesystem;
    if (argc >= 3 && std::strcmp(argv[1], "--late-watcher") == 0) {
        // A crash while the watcher is still starting (a mod's fault in the first second, a PC with no time to spare):
        // it is waited for and writes the dump.
        SetEnvironmentVariableW(kWatcherStart, L"3000");
        cw::start(fs::path(argv[2]), std::chrono::steady_clock::now());
        wchar_t path[1024];
        DWORD error = 0, snapshot = 0;
        const cw::Result result =
            cw::write_dump(GetCurrentThreadId(), nullptr, MiniDumpNormal, path, 1024, &error, &snapshot, 30000, L"late");
        return result == cw::Result::kWritten ? 0 : 1;
    }
    if (argc >= 3 && std::strcmp(argv[1], "--gone-watcher") == 0) {
        // A watcher that ended at its start: said at once, not after the wait.
        SetEnvironmentVariableW(kWatcherStart, L"gone");
        const ULONGLONG began = GetTickCount64();
        cw::start(fs::path(argv[2]), std::chrono::steady_clock::now());
        wchar_t path[1024];
        DWORD error = 0, snapshot = 0;
        const cw::Result result =
            cw::write_dump(GetCurrentThreadId(), nullptr, MiniDumpNormal, path, 1024, &error, &snapshot, 50000, L"gone");
        return result == cw::Result::kNoWatcher && GetTickCount64() - began < 20000u ? 0 : 1;
    }
    if (argc >= 3 && std::strcmp(argv[1], "--own-dump") == 0) {
        // The process writes its own dump while another thread holds the heap's lock nearly all the time: a dump that
        // stopped that thread would wait for the lock for ever.
        std::thread([] {
            for (;;) {
                HeapLock(GetProcessHeap());
                Sleep(5);
                HeapUnlock(GetProcessHeap());
            }
        }).detach();
        Sleep(50);
        CONTEXT context{};
        RtlCaptureContext(&context);
        EXCEPTION_RECORD record{};
        record.ExceptionCode = 0xE0000042u;
        EXCEPTION_POINTERS pointers{&record, &context};
        const std::wstring path = (fs::path(argv[2]) / L"own.dmp").wstring();
        DWORD error = 0;
        cw::Result result = cw::Result::kFailed;
        const DWORD crashed = GetCurrentThreadId();
        std::thread([&] { result = cw::write_own_dump(crashed, &pointers, MiniDumpNormal, path.c_str(), &error); }).join();
        if (result != cw::Result::kWritten) {
            std::printf("the own dump failed: 0x%08lX\n", error);
            return 1;
        }
        const DWORD code = exception_in(path.c_str());
        if (code != 0xE0000042u) std::printf("the own dump's exception: 0x%08lX\n", code);
        return code == 0xE0000042u ? 0 : 1;
    }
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
        const DWORD code = run_again(L"--long-folder", folder);
        passed &= expect(code == 0u, "a folder too long for the request's path starts no watcher");
    }
    passed &= expect(run_again(L"--late-watcher", folder) == 0u, "a watcher still starting is waited for and writes the dump");
    passed &= expect(run_again(L"--gone-watcher", folder) == 0u, "a watcher that ended is not waited for");
    passed &= expect(run_again(L"--own-dump", folder) == 0u,
                     "without a watcher the process writes its own dump, its other threads running on");

    fs::remove_all(folder, ignored);
    if (!passed) return 1;
    std::printf("crash watch tests passed\n");
    return 0;
}
