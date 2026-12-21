// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The host's compile options (CMakeLists.txt galaxy_host_options, D-43) stop a program whose stack a reader wrote past: a child of
// this program, built with those options, writes past a buffer and must end with the buffer security check's own code, before its
// function returns to what was written. And this program, linked as the hosts are, says it checks its indirect calls.
#include "galaxy/windows_api.h"

#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>

namespace {

constexpr wchar_t kChild[] = L"NEBULA_BUFFER_GUARD_TEST_CHILD";
constexpr DWORD kStopped = 0xC0000409u;  // STATUS_STACK_BUFFER_OVERRUN

#pragma warning(push)
#pragma warning(disable : 4789)  // the write past the buffer is the test
__declspec(noinline) int read_a_name(const char* from, volatile std::size_t size) {
    char name[16];
    std::memcpy(name, from, size);
    return name[3];
}
#pragma warning(pop)

int child() {
    static char given[256];
    std::memset(given, 1, sizeof(given));
    return read_a_name(given, 64u) == 1 ? 7 : 8;
}

bool guards_calls() {
    const auto* const base = reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* const pe = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    return (pe->OptionalHeader.DllCharacteristics & IMAGE_DLLCHARACTERISTICS_GUARD_CF) != 0;
}

}  // namespace

int main() {
    wchar_t value[8];
    if (GetEnvironmentVariableW(kChild, value, static_cast<DWORD>(std::size(value))) != 0u) return child();
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);  // the child's too: no window
    SetEnvironmentVariableW(kChild, L"1");
    wchar_t self[MAX_PATH * 4];
    GetModuleFileNameW(nullptr, self, static_cast<DWORD>(std::size(self)));
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    PROCESS_INFORMATION made{};
    if (!CreateProcessW(self, nullptr, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &made)) {
        std::printf("FAIL the child did not start (%lu)\n", GetLastError());
        return 1;
    }
    DWORD code = 0;
    const DWORD waited = WaitForSingleObject(made.hProcess, 60000u);
    if (waited != WAIT_OBJECT_0) TerminateProcess(made.hProcess, 1u);
    GetExitCodeProcess(made.hProcess, &code);
    CloseHandle(made.hThread);
    CloseHandle(made.hProcess);
    const bool stopped = waited == WAIT_OBJECT_0 && code == kStopped;
    if (!stopped) std::printf("FAIL a write past a buffer ended with %08lx, not %08lx\n", code, kStopped);
    const bool calls = guards_calls();
    if (!calls) std::printf("FAIL the program is linked without control flow guard\n");
    if (stopped && calls) std::puts("buffer guard tests passed");
    return stopped && calls ? 0 : 1;
}
