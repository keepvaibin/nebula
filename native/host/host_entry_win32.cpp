// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The entry point of the Windows x64 host built for AVX2 (root CMakeLists.txt, nebula_host_cpu_entry: compiled without
// AVX, linked with /ENTRY). It runs before the C runtime, any static initialiser or any code built for AVX2. A CPU with
// x86-64-v3 goes straight on to the C runtime's start. A CPU without it runs the SSE4.2 build beside this program
// (<name>-x86-64-v2.exe) with this process's command line, startup information, inherited handles, environment and
// working folder, waits for it and ends with its exit code, so a caller sees one process's lifetime and code. The child
// is in a job that ends it when this process ends (a caller ending this process ends the game); processes the child
// starts (a restart, the crash report, the cooker) leave the job and live on their own as before. Only kernel32.
// nebula_run_sibling (run_sibling_win32.h) is that start and wait, also the Direct3D 12 host's hand-off to
// NebulaD11 (host_main.cpp): every x64 host links this file; only the AVX2 one enters here.
#if defined(_WIN32) && defined(_M_X64)
#include "galaxy/windows_api.h"

#include "cpu_level_x86.h"
#include "run_sibling_win32.h"

extern "C" DWORD mainCRTStartup(LPVOID);

namespace {

HANDLE gChild = nullptr;

// Ctrl+C and Ctrl+Break reach the child too (same console); the child decides. Close, log-off and shut-down end this
// process when the handler returns: it returns once the child has ended, within the system's own time limit.
BOOL WINAPI on_console_event(DWORD event) {
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT && gChild != nullptr) {
        WaitForSingleObject(gChild, INFINITE);
    }
    return TRUE;
}

void write_error(const char* text) {
    DWORD length = 0;
    while (text[length] != '\0') ++length;
    DWORD written = 0;
    const HANDLE error = GetStdHandle(STD_ERROR_HANDLE);
    if (error != nullptr && error != INVALID_HANDLE_VALUE) WriteFile(error, text, length, &written, nullptr);
    OutputDebugStringA(text);
}

__declspec(noinline) DWORD run_baseline_build() {
    const HANDLE heap = GetProcessHeap();
    constexpr DWORD kPathChars = 32768u;
    constexpr wchar_t kSuffix[] = L"-x86-64-v2.exe";
    constexpr DWORD kSuffixChars = sizeof(kSuffix) / sizeof(kSuffix[0]);  // with the terminator
    auto* path = static_cast<wchar_t*>(HeapAlloc(heap, 0, (kPathChars + kSuffixChars) * sizeof(wchar_t)));
    if (path == nullptr) return ERROR_OUTOFMEMORY;
    DWORD length = GetModuleFileNameW(nullptr, path, kPathChars);
    if (length == 0u || length >= kPathChars) return ERROR_FILENAME_EXCED_RANGE;
    // <name>.exe -> <name>-x86-64-v2.exe
    if (length > 4u && path[length - 4u] == L'.') length -= 4u;
    for (DWORD i = 0; i < kSuffixChars; ++i) path[length + i] = kSuffix[i];
    DWORD code = 1u;
    if (!nebula_run_sibling(path, &code)) {
        const DWORD error = GetLastError();
        write_error("host: the CPU lacks x86-64-v3 and the x86-64-v2 build beside the program did not start or was lost\n");
        return error != 0u ? error : ERROR_FILE_NOT_FOUND;
    }
    return code;
}

}  // namespace

namespace {

int kernel_assign(void* job, void* process) {
    return AssignProcessToJobObject(job, process);
}
unsigned long kernel_resume(void* thread) {
    return ResumeThread(thread);
}
unsigned long kernel_wait(void* handle, unsigned long ms) {
    return WaitForSingleObject(handle, ms);
}
int kernel_exit_code(void* process, unsigned long* code) {
    return GetExitCodeProcess(process, code);
}

// A child that could not be held, started or followed: ended (it is suspended or running in a job this process holds),
// its handles closed, the error kept for the caller.
int lose_child(const PROCESS_INFORMATION& process, HANDLE job, DWORD error) {
    TerminateProcess(process.hProcess, error != 0u ? error : 1u);
    WaitForSingleObject(process.hProcess, 5000u);
    if (process.hThread != nullptr) CloseHandle(process.hThread);
    gChild = nullptr;
    CloseHandle(process.hProcess);
    CloseHandle(job);
    SetLastError(error != 0u ? error : ERROR_GEN_FAILURE);
    return FALSE;
}

int run_in_place(const wchar_t* path, const wchar_t* more, unsigned long* exit_code, const NebulaSiblingCalls* calls) {
    const NebulaSiblingCalls kernel = {kernel_assign, kernel_resume, kernel_wait, kernel_exit_code};
    const NebulaSiblingCalls& call = calls != nullptr ? *calls : kernel;
    const HANDLE heap = GetProcessHeap();
    // CreateProcessW may write to the command line: a copy.
    const wchar_t* line = GetCommandLineW();
    DWORD line_chars = 0;
    while (line[line_chars] != L'\0') ++line_chars;
    DWORD more_chars = 0;
    while (more[more_chars] != L'\0') ++more_chars;
    auto* command = static_cast<wchar_t*>(HeapAlloc(heap, 0, (line_chars + more_chars + 1u) * sizeof(wchar_t)));
    if (command == nullptr) {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    for (DWORD i = 0; i < line_chars; ++i) command[i] = line[i];
    for (DWORD i = 0; i <= more_chars; ++i) command[line_chars + i] = more[i];

    STARTUPINFOEXW startup;
    GetStartupInfoW(&startup.StartupInfo);
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.lpReserved = nullptr;
    startup.lpAttributeList = nullptr;

    // A nested job: Windows 8 and later accept it inside a caller's job (the test driver's, a launcher's). Without it
    // the child would outlive this process when that one is killed: no start.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
    SecureZeroMemory(&limits, sizeof(limits));
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
    if (job == nullptr || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
        const DWORD error = GetLastError();
        HeapFree(heap, 0, command);
        if (job != nullptr) CloseHandle(job);
        SetLastError(error != 0u ? error : ERROR_GEN_FAILURE);
        return FALSE;
    }
    // The child is made in the job: made first and put in it after, it stands outside for a moment, and this process ended
    // then would leave it suspended for ever. A system that has no such start (before Windows 10) makes it the other way.
    constexpr DWORD_PTR kJobList = 0x0002000Du;  // PROC_THREAD_ATTRIBUTE_JOB_LIST
    alignas(16) unsigned char room[256];
    SIZE_T room_bytes = sizeof(room);
    const auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(room);
    const BOOL listed = InitializeProcThreadAttributeList(list, 1u, 0u, &room_bytes);
    if (listed && UpdateProcThreadAttribute(list, 0u, kJobList, &job, sizeof(job), nullptr, nullptr)) startup.lpAttributeList = list;
    PROCESS_INFORMATION process;
    const BOOL started = CreateProcessW(path, command, nullptr, nullptr, TRUE, CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                                       nullptr, nullptr, &startup.StartupInfo, &process);
    const DWORD start_error = GetLastError();
    if (listed) DeleteProcThreadAttributeList(list);
    HeapFree(heap, 0, command);
    if (!started) {
        CloseHandle(job);
        SetLastError(start_error);
        return FALSE;
    }
    // Suspended until it is known to be in the job (asked again, it stays in it), so it never runs outside it.
    if (!call.assign(job, process.hProcess)) return lose_child(process, job, GetLastError());
    gChild = process.hProcess;
    SetConsoleCtrlHandler(on_console_event, TRUE);
    if (call.resume(process.hThread) == static_cast<DWORD>(-1)) return lose_child(process, job, GetLastError());
    CloseHandle(process.hThread);
    process.hThread = nullptr;
    if (call.wait(process.hProcess, INFINITE) != WAIT_OBJECT_0) return lose_child(process, job, GetLastError());
    DWORD code = 1u;
    if (!call.exit_code(process.hProcess, &code)) return lose_child(process, job, GetLastError());
    gChild = nullptr;
    CloseHandle(process.hProcess);
    CloseHandle(job);
    *exit_code = code;
    return TRUE;
}

}  // namespace

extern "C" int nebula_run_sibling(const wchar_t* path, unsigned long* exit_code) {
    return run_in_place(path, L"", exit_code, nullptr);
}

extern "C" int nebula_run_sibling_adding(const wchar_t* path, const wchar_t* more, unsigned long* exit_code) {
    return run_in_place(path, more, exit_code, nullptr);
}

extern "C" int nebula_run_sibling_with(const wchar_t* path, unsigned long* exit_code, const NebulaSiblingCalls* calls) {
    return run_in_place(path, L"", exit_code, calls);
}

// No buffer security check here (compiled /GS-): the C runtime sets the cookie after this frame exists.
extern "C" DWORD nebula_host_entry(LPVOID peb) {
    if (cpu_runs_x86_64_v3()) return mainCRTStartup(peb);
    ExitProcess(run_baseline_build());
}
#endif
