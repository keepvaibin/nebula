// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// nebula_run_sibling (run_sibling_win32.h, P-273): a child that runs to its end gives its code; a child that cannot be put
// in the job or resumed is ended before it runs, and one that cannot be waited for or whose code cannot be read is ended
// while it runs; each gives false and the call's error. A start that ignores a failed call (the child left running,
// suspended, or outside the job, or a made-up code handed back) fails here.
#include "galaxy/windows_api.h"

#include "run_sibling_win32.h"

#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>

namespace {

int sFailures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL %s\n", what);
        ++sFailures;
    }
}

// The child's run: it writes "<pid>" to the started file, then stays (the stay variable set) or ends with code 7.
constexpr wchar_t kStarted[] = L"NEBULA_SIBLING_TEST_STARTED";
constexpr wchar_t kStay[] = L"NEBULA_SIBLING_TEST_STAY";
constexpr unsigned long kChildCode = 7u;
constexpr unsigned long kAddedCode = 9u;

std::wstring variable(const wchar_t* name) {
    wchar_t value[1024];
    const DWORD length = GetEnvironmentVariableW(name, value, 1024u);
    return length != 0u && length < 1024u ? std::wstring(value, length) : std::wstring();
}

int run_child(const std::wstring& started) {
    const HANDLE file = CreateFileW(started.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        char text[32];
        const int length = std::snprintf(text, sizeof(text), "%lu", GetCurrentProcessId());
        DWORD written = 0;
        WriteFile(file, text, static_cast<DWORD>(length), &written, nullptr);
        CloseHandle(file);
    }
    if (!variable(kStay).empty()) Sleep(120000u);
    // What the parent added to the command line reached the child.
    return static_cast<int>(std::wcsstr(GetCommandLineW(), L"--added-for-the-child") != nullptr ? kAddedCode : kChildCode);
}

std::wstring sStarted;  // the file this run's child writes

bool started() {
    return GetFileAttributesW(sStarted.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// The child's process, found by the pid it wrote: ended within 10 s (or never there).
bool child_ended() {
    char text[32] = {};
    const HANDLE file = CreateFileW(sStarted.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return true;
    DWORD read = 0;
    ReadFile(file, text, sizeof(text) - 1u, &read, nullptr);
    CloseHandle(file);
    const HANDLE child = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(std::strtoul(text, nullptr, 10)));
    if (child == nullptr) return true;
    const bool ended = WaitForSingleObject(child, 10000u) == WAIT_OBJECT_0;
    CloseHandle(child);
    return ended;
}

int refuse_assign(void*, void*) {
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}
unsigned long refuse_resume(void*) {
    SetLastError(ERROR_INVALID_HANDLE);
    return static_cast<unsigned long>(-1);
}
// The wait fails once the child runs (it has written its file): it is ended while it runs.
unsigned long refuse_wait_running(void*, unsigned long) {
    for (int i = 0; i < 600 && !started(); ++i) Sleep(100u);
    SetLastError(ERROR_INVALID_HANDLE);
    return WAIT_FAILED;
}
int refuse_exit_code(void*, unsigned long*) {
    SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
}
// Set where the child was in the job before it was put there: no moment leaves it outside.
bool sMadeInJob = false;
int seen_assign(void* job, void* process) {
    BOOL in_job = FALSE;
    sMadeInJob = IsProcessInJob(process, job, &in_job) && in_job;
    return AssignProcessToJobObject(job, process);
}
int kernel_assign(void* job, void* process) {
    return AssignProcessToJobObject(job, process);
}
unsigned long kernel_resume(void* thread) {
    return ResumeThread(thread);
}
unsigned long kernel_wait(void* handle, unsigned long ms) {
    return WaitForSingleObject(handle, ms);
}
// A wait of at most ten seconds: a child left suspended (a refused resume not acted on) is ended and the wait fails with
// WAIT_TIMEOUT, so that fault fails the test instead of hanging it.
unsigned long bounded_wait(void* handle, unsigned long) {
    const DWORD result = WaitForSingleObject(handle, 10000u);
    if (result != WAIT_TIMEOUT) return result;
    TerminateProcess(handle, 1u);
    SetLastError(WAIT_TIMEOUT);
    return WAIT_FAILED;
}
int kernel_exit_code(void* process, unsigned long* code) {
    return GetExitCodeProcess(process, code);
}

struct Run {
    int result;
    DWORD error;
    unsigned long code;
};

Run run(const wchar_t* self, const NebulaSiblingCalls* calls, bool stay) {
    DeleteFileW(sStarted.c_str());
    SetEnvironmentVariableW(kStay, stay ? L"1" : nullptr);
    Run out{0, 0u, 12345u};
    SetLastError(0u);
    out.result = calls != nullptr ? nebula_run_sibling_with(self, &out.code, calls) : nebula_run_sibling(self, &out.code);
    out.error = GetLastError();
    return out;
}

}  // namespace

int main() {
    const std::wstring child = variable(kStarted);
    if (!child.empty()) return run_child(child);

    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    wchar_t folder[MAX_PATH];
    GetTempPathW(MAX_PATH, folder);
    sStarted = std::wstring(folder) + L"nebula-sibling-" + std::to_wstring(GetCurrentProcessId()) + L".txt";
    SetEnvironmentVariableW(kStarted, sStarted.c_str());

    const Run whole = run(self, nullptr, false);
    check(whole.result == TRUE && whole.code == kChildCode && started(), "a child that runs to its end gives its code");

    const NebulaSiblingCalls seen = {seen_assign, kernel_resume, kernel_wait, kernel_exit_code};
    const Run made = run(self, &seen, false);
    check(made.result == TRUE && made.code == kChildCode && sMadeInJob, "the child is made in the job, not put there after");

    const NebulaSiblingCalls assign = {refuse_assign, kernel_resume, kernel_wait, kernel_exit_code};
    const Run held = run(self, &assign, false);
    check(held.result == FALSE && held.error == ERROR_ACCESS_DENIED && held.code == 12345u,
          "a child that cannot be put in the job: false with the error");
    check(!started(), "a child that cannot be put in the job never runs");

    const NebulaSiblingCalls resume = {kernel_assign, refuse_resume, bounded_wait, kernel_exit_code};
    const Run suspended = run(self, &resume, false);
    check(suspended.result == FALSE && suspended.error == ERROR_INVALID_HANDLE, "a child that cannot be resumed: false with the error");
    check(!started(), "a child that cannot be resumed is ended, not left suspended");

    const NebulaSiblingCalls wait = {kernel_assign, kernel_resume, refuse_wait_running, kernel_exit_code};
    const Run lost = run(self, &wait, true);
    check(lost.result == FALSE && lost.error == ERROR_INVALID_HANDLE, "a child that cannot be waited for: false with the error");
    check(started() && child_ended(), "a running child that cannot be waited for is ended");

    const NebulaSiblingCalls code = {kernel_assign, kernel_resume, kernel_wait, refuse_exit_code};
    const Run unread = run(self, &code, false);
    check(unread.result == FALSE && unread.error == ERROR_INVALID_HANDLE && unread.code == 12345u,
          "a code that cannot be read: false, no made-up code");

    DeleteFileW(sStarted.c_str());
    unsigned long added = 0u;
    check(nebula_run_sibling_adding(self, L" --added-for-the-child \"a b\"", &added) == TRUE && added == kAddedCode,
          "what is added to the command line reaches the child");

    DeleteFileW(sStarted.c_str());
    if (sFailures != 0) return 1;
    std::printf("run sibling: all passed\n");
    return 0;
}
