// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The crash watcher (crash_watch.h).
#include "crash_watch.h"
#include "galaxy/crash_report.h"
#include "galaxy/windows_later.h"

#if defined(_WIN32)
#include <dbghelp.h>
#include <processsnapshot.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>
#include <system_error>

namespace galaxy::crash_watch {
namespace {

// The memory the game and its watcher share: the request, then the answer.
struct Block {
    DWORD version;
    DWORD thread;      // the crashed thread
    ULONG64 pointers;  // its EXCEPTION_POINTERS, an address in the game's memory (0: none)
    DWORD type;        // MINIDUMP_TYPE
    LONG written;      // the answer: 1 written, 0 not
    DWORD error;       // why not (a Windows error code)
    DWORD snapshot;    // PssCaptureSnapshot's answer: 0, the dump read a snapshot; else why not (it read the live process)
    ULONG64 out;       // the game's standard output, a handle of the game's (0: none)
    LONG64 log_zero;   // the game's log clock's zero, steady_clock nanoseconds (one clock for every process)
    LONG request;      // the request's number (1, 2, ...), set by the game before it asks
    LONG answered;     // the number of the request the watcher answered last, set after its answer
    wchar_t path[galaxy::crash::kCrashPathChars];
};
constexpr DWORD kVersion = 5u;

// The game's side.
HANDLE g_process = nullptr;  // the watcher
HANDLE g_ask = nullptr;
HANDLE g_done = nullptr;
HANDLE g_ready = nullptr;  // set once the watcher has the game's process open
Block* g_block = nullptr;
wchar_t g_folder[galaxy::crash::kCrashPathChars];  // where dumps go, kept from the start (no heap at the crash)
// One request at a time: the block and the two events are one request's. A crash while the stall's dump is written
// (or the reverse) waits for it, within its own wait.
volatile LONG g_asking = 0;
// The requests made (the last one's number). A request that gave up waiting is still the watcher's until it answers:
// the next one waits for that answer before it writes the block, and takes as its own only an answer with its number.
LONG g_requests = 0;
// The dumps this process asked for: each file's name carries its count, so two in one millisecond are two files.
LONG g_files = 0;

void name_of(wchar_t* out, std::size_t size, const wchar_t* base, const wchar_t* what) {
    std::swprintf(out, size, L"%ls-%ls", base, what);
}

// MiniDumpWriteDump given a process snapshot: it reads the snapshot (S_FALSE to IsProcessSnapshotCallback).
BOOL CALLBACK snapshot_callback(PVOID, const PMINIDUMP_CALLBACK_INPUT input, PMINIDUMP_CALLBACK_OUTPUT output) {
    if (input->CallbackType == IsProcessSnapshotCallback) {
        output->Status = S_FALSE;
    }
    return TRUE;
}

// The dump of the game's process as it is now, read from a snapshot: its address space cloned (copy on write), its
// threads and their contexts, its handles. The game's other threads run on while the dump is written, a driver's among
// them; read live, a fault in a graphics driver stopped the dump at ERROR_PARTIAL_COPY with nothing in it (p0479
// kit-replay, p0480 3511: its memory freed while it was read), MiniDumpIgnoreInaccessibleMemory or not. The clone
// breaks away from the game's job when the job allows it: PSS_CREATE_BREAKAWAY_OPTIONAL is taken only with
// PSS_CREATE_BREAKAWAY (alone, the system refuses every snapshot with ERROR_INVALID_PARAMETER: until intm10 no dump
// read one, p0482 3206's driver fault among them). No snapshot: the live process, and *snapshot_error says why.
// A process that dumps itself (live_too false) reads a snapshot or nothing: write_own_dump says why.
BOOL write_dump(decltype(&MiniDumpWriteDump) write, HANDLE game, DWORD pid, HANDLE file, MINIDUMP_TYPE type,
                MINIDUMP_EXCEPTION_INFORMATION* exception, DWORD* snapshot_error, bool live_too = true) {
    HPSS snapshot = nullptr;
    const auto flags = static_cast<PSS_CAPTURE_FLAGS>(
        PSS_CAPTURE_VA_CLONE | PSS_CAPTURE_HANDLES | PSS_CAPTURE_HANDLE_NAME_INFORMATION | PSS_CAPTURE_HANDLE_BASIC_INFORMATION |
        PSS_CAPTURE_HANDLE_TYPE_SPECIFIC_INFORMATION | PSS_CAPTURE_HANDLE_TRACE | PSS_CAPTURE_THREADS | PSS_CAPTURE_THREAD_CONTEXT |
        PSS_CAPTURE_THREAD_CONTEXT_EXTENDED | PSS_CREATE_BREAKAWAY | PSS_CREATE_BREAKAWAY_OPTIONAL | PSS_CREATE_USE_VM_ALLOCATIONS |
        PSS_CREATE_RELEASE_SECTION);
    *snapshot_error = ::galaxy::win::pss_capture_snapshot(game, flags, CONTEXT_ALL, &snapshot);
    if (*snapshot_error != ERROR_SUCCESS) {
        if (!live_too) {
            SetLastError(*snapshot_error);
            return FALSE;
        }
        return write(game, pid, file, type, exception, nullptr, nullptr);
    }
    MINIDUMP_CALLBACK_INFORMATION callback{snapshot_callback, nullptr};
    const BOOL ok = write(reinterpret_cast<HANDLE>(snapshot), pid, file, type, exception, nullptr, &callback);
    const DWORD error = ok ? 0u : GetLastError();
    ::galaxy::win::pss_free_snapshot(GetCurrentProcess(), snapshot);
    SetLastError(error);
    return ok;
}

// One line in the game's log, in its form ("[   12.345] crash: ..."), timed by the game's log clock.
void log_to_game(HANDLE out, LONG64 log_zero, const char* text) noexcept {
    const LONG64 now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    char line[512];
    const int n = std::snprintf(line, sizeof(line), "[%9.3f] crash: %s\n", static_cast<double>(now - log_zero) / 1e9, text);
    if (n > 0) {
        DWORD written = 0;
        WriteFile(out, line, static_cast<DWORD>(n < static_cast<int>(sizeof(line)) ? n : static_cast<int>(sizeof(line)) - 1),
                  &written, nullptr);
    }
}

// The game has ended. Its own handlers end it with 3 (a fatal, an abort) or 4 (a fault, after its report); an
// NTSTATUS of error severity is the system's end of a process for a fault no handler of the process ended it for:
// a fast fail (0xC0000409: __fastfail, which a /GS or CFG check, the C runtime's invalid parameter and its abort report
// call, goes from the kernel to the process's end with no exception the process sees), or a fault raised while the
// game's handlers were already reporting another. The process is gone, so there is no dump to write: the lines say what
// ended it. 0xC000013A is the console's Ctrl+C or close, not a fault.
void report_end(HANDLE game, HANDLE out, LONG64 log_zero, unsigned dumps) noexcept {
    DWORD code = 0;
    if (out == nullptr || !GetExitCodeProcess(game, &code) || (code & 0xC0000000u) != 0xC0000000u || code == 0xC000013Au) {
        return;
    }
    const char* what = "a fault";
    switch (code) {
    case 0xC0000409u: what = "a fast fail: a security check (/GS, CFG), the C runtime's invalid parameter or abort report, or __fastfail"; break;
    case 0xC0000374u: what = "heap corruption"; break;
    case 0xC00000FDu: what = "a stack overflow"; break;
    case 0xC0000005u: what = "an access violation"; break;
    case 0xE06D7363u: what = "a C++ exception"; break;
    default: break;
    }
    char text[384];
    std::snprintf(text, sizeof(text), "the game ended with 0x%08lX (%s), which no handler of the game reported", code, what);
    log_to_game(out, log_zero, text);
    std::snprintf(text, sizeof(text), dumps == 0 ? "no dump: the process was gone when the watcher saw it end"
                                                 : "no dump of this end: the process was gone when the watcher saw it end (%u written before)",
                  dumps);
    log_to_game(out, log_zero, text);
}

}  // namespace

int run(int argc, char** argv) {
    if (argc < 4) {
        return 2;
    }
    const DWORD pid = static_cast<DWORD>(std::strtoul(argv[2], nullptr, 10));
    wchar_t base[96];
    std::swprintf(base, sizeof(base) / sizeof(base[0]), L"%hs", argv[3]);
    wchar_t name[128];
    name_of(name, 128, base, L"block");
    const HANDLE mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
    name_of(name, 128, base, L"ask");
    const HANDLE ask = OpenEventW(SYNCHRONIZE, FALSE, name);
    name_of(name, 128, base, L"done");
    const HANDLE done = OpenEventW(EVENT_MODIFY_STATE, FALSE, name);
    name_of(name, 128, base, L"ready");
    const HANDLE ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, name);
    // What MiniDumpWriteDump reads of another process: its memory, threads and handles; PROCESS_CREATE_PROCESS for the
    // snapshot's clone of its address space (write_dump).
    const HANDLE game = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_DUP_HANDLE | PROCESS_CREATE_PROCESS | SYNCHRONIZE,
                                    FALSE, pid);
    auto* const block = mapping != nullptr ? static_cast<Block*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Block)))
                                           : nullptr;
    const HMODULE dbghelp = LoadLibraryW(L"dbghelp.dll");
    using WriteFn = decltype(&MiniDumpWriteDump);
    const auto write = dbghelp != nullptr ? reinterpret_cast<WriteFn>(GetProcAddress(dbghelp, "MiniDumpWriteDump")) : nullptr;
    if (block == nullptr || ask == nullptr || done == nullptr || ready == nullptr || game == nullptr || write == nullptr ||
        block->version != kVersion) {
        return 3;
    }
    // Started below the game (its start is the only work it does unasked). From here it only waits, which takes no
    // time at any priority, and what wakes it must be done at once: a dump the crashed game waits for, or its own
    // end when the game ends (its executable stays open until then). Below normal on a busy machine, a woken thread
    // waits seconds for a processor.
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
    // The game's standard output, taken now: a process's handles are gone once it has ended.
    HANDLE out = nullptr;
    if (block->out != 0 &&
        !DuplicateHandle(game, reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(block->out)), GetCurrentProcess(), &out, 0,
                         FALSE, DUPLICATE_SAME_ACCESS)) {
        out = nullptr;
    }
    const LONG64 log_zero = block->log_zero;
    unsigned dumps = 0;
    SetEvent(ready);
    const HANDLE waits[2] = {game, ask};
    for (;;) {
        const DWORD woke = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
        if (woke != WAIT_OBJECT_0 + 1) {
            // The game ended (or the wait failed): nothing left to watch.
            if (woke == WAIT_OBJECT_0) {
                report_end(game, out, log_zero, dumps);
            }
            return 0;
        }
        const LONG number = InterlockedCompareExchange(&block->request, 0, 0);
        block->path[sizeof(block->path) / sizeof(block->path[0]) - 1] = 0;
        const std::filesystem::path path(block->path);
        std::error_code ignored;
        std::filesystem::create_directories(path.parent_path(), ignored);
        const HANDLE file = CreateFileW(block->path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        BOOL ok = FALSE;
        DWORD error = 0;
        DWORD snapshot = ERROR_NOT_READY;  // no file: no dump tried
        if (file == INVALID_HANDLE_VALUE) {
            error = GetLastError();
        } else {
            MINIDUMP_EXCEPTION_INFORMATION exception{block->thread,
                                                     reinterpret_cast<EXCEPTION_POINTERS*>(static_cast<std::uintptr_t>(block->pointers)),
                                                     TRUE};
            ok = write_dump(write, game, pid, file, static_cast<MINIDUMP_TYPE>(block->type), block->pointers != 0 ? &exception : nullptr,
                            &snapshot);
            // MiniDumpWriteDump's failure is an HRESULT in the last error.
            error = ok ? 0u : GetLastError();
            CloseHandle(file);
        }
        block->error = error;
        block->snapshot = snapshot;
        block->written = ok ? 1 : 0;
        dumps += ok ? 1u : 0u;
        InterlockedExchange(&block->answered, number);  // after the answer: the game reads it once this is its number
        SetEvent(done);
    }
}

void start(const std::filesystem::path& folder, std::chrono::steady_clock::time_point log_zero, const std::filesystem::path& hdr_list) {
    std::size_t at = 0;
    g_folder[0] = 0;
    // A folder too long for the request's path would name another file once cut: no watcher, and the game's own
    // writer (which takes a path of any length) writes the dump.
    if (!galaxy::crash::append_whole(g_folder, sizeof(g_folder) / sizeof(g_folder[0]), &at,
                                     std::filesystem::absolute(folder).wstring().c_str())) {
        g_folder[0] = 0;
        return;
    }
    // Objects named for this process and start (a restarted game is a new process, a new name).
    const DWORD pid = GetCurrentProcessId();
    char base_narrow[96];
    std::snprintf(base_narrow, sizeof(base_narrow), "Local\\NebulaCrashWatch-%lu-%llu", pid,
                  static_cast<unsigned long long>(GetTickCount64()));
    wchar_t base[96];
    std::swprintf(base, sizeof(base) / sizeof(base[0]), L"%hs", base_narrow);
    wchar_t name[128];
    name_of(name, 128, base, L"block");
    const HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Block), name);
    name_of(name, 128, base, L"ask");
    g_ask = CreateEventW(nullptr, FALSE, FALSE, name);
    name_of(name, 128, base, L"done");
    g_done = CreateEventW(nullptr, FALSE, FALSE, name);
    name_of(name, 128, base, L"ready");
    g_ready = CreateEventW(nullptr, TRUE, FALSE, name);
    g_block = mapping != nullptr ? static_cast<Block*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Block))) : nullptr;
    if (g_block == nullptr || g_ask == nullptr || g_done == nullptr || g_ready == nullptr) {
        return;
    }
    g_block->version = kVersion;
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    g_block->out = out != INVALID_HANDLE_VALUE ? static_cast<ULONG64>(reinterpret_cast<std::uintptr_t>(out)) : 0u;
    g_block->log_zero = std::chrono::duration_cast<std::chrono::nanoseconds>(log_zero.time_since_epoch()).count();
    wchar_t exe[MAX_PATH * 2];
    const DWORD length = GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
    if (length == 0 || length >= MAX_PATH * 2) {
        return;
    }
    std::wstring command = L"\"" + std::wstring(exe) + L"\" --crash-watch " + std::to_wstring(pid) + L" " + base;
    if (!hdr_list.empty()) {
        command += L" \"" + hdr_list.wstring() + L"\"";
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    // No handles inherited and no window. The watcher takes a copy of the game's standard output itself (run) and
    // ends with the game, so a reader of that output sees its end when the game's lines and the watcher's are written.
    if (CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr,
                       nullptr, &startup, &process)) {
        CloseHandle(process.hThread);
        g_process = process.hProcess;
    }
}

static Result ask(DWORD thread, EXCEPTION_POINTERS* pointers, unsigned type, wchar_t* path, std::size_t size, DWORD* error,
                  DWORD* snapshot, DWORD wait_ms, const wchar_t* kind) noexcept;

Result write_dump(DWORD thread, EXCEPTION_POINTERS* pointers, unsigned type, wchar_t* path, std::size_t size, DWORD* error,
                  DWORD* snapshot, DWORD wait_ms, const wchar_t* kind) noexcept {
    *error = 0;
    *snapshot = ERROR_NOT_READY;
    if (size != 0) path[0] = 0;
    if (g_process == nullptr || g_block == nullptr) {
        return Result::kNoWatcher;
    }
    const ULONGLONG asked = GetTickCount64();
    // Still starting: below the game until it is ready (start), so on a full PC it may not have had its turn yet. Now
    // it is what the player waits for.
    if (WaitForSingleObject(g_ready, 0) != WAIT_OBJECT_0) {
        SetPriorityClass(g_process, ABOVE_NORMAL_PRIORITY_CLASS);
        const HANDLE up[2] = {g_ready, g_process};
        if (WaitForMultipleObjects(2, up, FALSE, wait_ms / 2u) != WAIT_OBJECT_0) {
            return Result::kNoWatcher;
        }
    }
    if (WaitForSingleObject(g_process, 0) != WAIT_TIMEOUT) {
        return Result::kNoWatcher;
    }
    while (InterlockedCompareExchange(&g_asking, 1, 0) != 0) {
        const ULONGLONG waited = GetTickCount64() - asked;
        if (waited >= wait_ms) {
            *error = ERROR_BUSY;
            return Result::kFailed;
        }
        Sleep(10);
    }
    const ULONGLONG waited = GetTickCount64() - asked;
    wait_ms = waited >= wait_ms ? 0u : wait_ms - static_cast<DWORD>(waited);
    const Result result = ask(thread, pointers, type, path, size, error, snapshot, wait_ms, kind);
    InterlockedExchange(&g_asking, 0);
    return result;
}

Result write_own_dump(DWORD thread, EXCEPTION_POINTERS* pointers, unsigned type, const wchar_t* path, DWORD* error) noexcept {
    const HMODULE dbghelp = LoadLibraryW(L"dbghelp.dll");
    using WriteFn = decltype(&MiniDumpWriteDump);
    const auto write = dbghelp != nullptr ? reinterpret_cast<WriteFn>(GetProcAddress(dbghelp, "MiniDumpWriteDump")) : nullptr;
    if (write == nullptr) {
        *error = GetLastError();
        return Result::kFailed;
    }
    const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        *error = GetLastError();
        return Result::kFailed;
    }
    // Its pointers are read in the snapshot, another address space than the caller's.
    MINIDUMP_EXCEPTION_INFORMATION exception{thread, pointers, TRUE};
    DWORD snapshot = ERROR_NOT_READY;
    const BOOL ok = write_dump(write, GetCurrentProcess(), GetCurrentProcessId(), file, static_cast<MINIDUMP_TYPE>(type),
                               pointers != nullptr ? &exception : nullptr, &snapshot, false);
    *error = ok ? 0u : GetLastError();
    CloseHandle(file);
    if (!ok) {
        DeleteFileW(path);
    }
    return ok ? Result::kWritten : Result::kFailed;
}

static Result ask(DWORD thread, EXCEPTION_POINTERS* pointers, unsigned type, wchar_t* path, std::size_t size, DWORD* error,
                  DWORD* snapshot, DWORD wait_ms, const wchar_t* kind) noexcept {
    const ULONGLONG started = GetTickCount64();
    const auto left = [started, wait_ms]() -> DWORD {
        const ULONGLONG waited = GetTickCount64() - started;
        return waited >= wait_ms ? 0u : wait_ms - static_cast<DWORD>(waited);
    };
    const auto answered = [] { return InterlockedCompareExchange(&g_block->answered, 0, 0); };
    const HANDLE waits[2] = {g_done, g_process};
    // The last request gave up before its answer (its dump outlasted its wait): the watcher still reads the block, and
    // its answer is not this request's. Its answer first, within this request's wait.
    while (answered() != g_requests) {
        const DWORD woke = WaitForMultipleObjects(2, waits, FALSE, left());
        if (woke != WAIT_OBJECT_0 && answered() != g_requests) {
            *error = woke == WAIT_TIMEOUT ? ERROR_BUSY : ERROR_PROCESS_ABORTED;
            return Result::kFailed;
        }
    }
    // The kind, the date and time to the millisecond, the process and its count of dumps: two dumps of one second, or
    // of one millisecond, are two files. The folder is any length up to the path's room; a path that would be cut is
    // no dump (it would name another file).
    SYSTEMTIME now;
    GetLocalTime(&now);
    const galaxy::crash::DumpStamp stamp{now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds};
    wchar_t file[96];
    const unsigned count = static_cast<unsigned>(InterlockedIncrement(&g_files));
    const std::size_t room = sizeof(g_block->path) / sizeof(g_block->path[0]);
    std::size_t at = 0;
    wchar_t whole[galaxy::crash::kCrashPathChars];
    if (!galaxy::crash::dump_file_name(file, sizeof(file) / sizeof(file[0]), kind, stamp, GetCurrentProcessId(), count, L".dmp") ||
        !galaxy::crash::append_whole(whole, room, &at, g_folder) || !galaxy::crash::append_whole(whole, room, &at, L"\\") ||
        !galaxy::crash::append_whole(whole, room, &at, file)) {
        *error = ERROR_FILENAME_EXCED_RANGE;
        return Result::kFailed;
    }
    std::size_t copied = 0;
    if (size == 0 || !galaxy::crash::append_whole(path, size, &copied, whole)) {
        *error = ERROR_INSUFFICIENT_BUFFER;  // the caller could not name the dump: none is written
        return Result::kFailed;
    }
    std::memcpy(g_block->path, whole, (at + 1) * sizeof(wchar_t));
    g_block->thread = thread;
    g_block->pointers = reinterpret_cast<std::uintptr_t>(pointers);
    g_block->type = type;
    g_block->written = 0;
    g_block->error = 0;
    g_block->snapshot = ERROR_NOT_READY;
    const LONG number = ++g_requests;
    InterlockedExchange(&g_block->request, number);
    SetEvent(g_ask);
    // Woken by an answer with another number (none can come now, but the event is the watcher's to set): waits on.
    while (answered() != number) {
        const DWORD woke = WaitForMultipleObjects(2, waits, FALSE, left());
        if (woke != WAIT_OBJECT_0 && answered() != number) {
            *error = woke == WAIT_TIMEOUT ? WAIT_TIMEOUT : ERROR_PROCESS_ABORTED;
            return Result::kFailed;
        }
    }
    *error = g_block->error;
    *snapshot = g_block->snapshot;
    return g_block->written != 0 ? Result::kWritten : Result::kFailed;
}

}  // namespace galaxy::crash_watch
#endif
