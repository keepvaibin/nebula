// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What no catch sees: an access violation, an exception in a thread, abort(). Setup ended then without a word (2.0.0). The
// stopped program cannot be trusted with a window or a file, so it only starts its own file again with the same command
// line and `--stopped CODE` at its end; that start says it (setup.cpp Stopped).
#pragma once

#include <windows.h>

#include <csignal>
#include <cstdlib>
#include <cwchar>

#include <atomic>

namespace nebula::stopped {

// The command line of that start, made by Watch(): nothing is allocated once the program is stopped.
inline wchar_t again[33000];
inline std::atomic<bool> said{false};

inline void Say(DWORD code) noexcept {
    if (again[0] == 0 || said.exchange(true)) return;
    wchar_t* at = again + std::wcslen(again);
    for (int shift = 28; shift >= 0; shift -= 4) *at++ = L"0123456789ABCDEF"[code >> shift & 15];
    *at = 0;
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    if (CreateProcessW(nullptr, again, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
}

// Ends the program after saying it: Windows' own handling of a fault would only close it.
[[noreturn]] inline void End(DWORD code) noexcept {
    Say(code);
    TerminateProcess(GetCurrentProcess(), code);
    std::_Exit(1);
}

// Every way a program of this kind ends by a fault. Called once, first of all, and not by the start that says it.
inline void Watch() noexcept {
    const wchar_t* line = GetCommandLineW();
    constexpr wchar_t option[] = L" --stopped 0x";
    if (std::wcslen(line) + std::size(option) + 8 > std::size(again)) return;
    wcscpy_s(again, line);
    wcscat_s(again, option);
    SetUnhandledExceptionFilter([](EXCEPTION_POINTERS* about) -> LONG { End(about->ExceptionRecord->ExceptionCode); });
    // abort(), which std::terminate comes to (an exception that leaves a thread or a noexcept function).
    std::signal(SIGABRT, [](int) { End(0x40000015); });  // STATUS_FATAL_APP_EXIT
    _set_invalid_parameter_handler([](const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {
        End(0xC0000417);  // STATUS_INVALID_CRUNTIME_PARAMETER
    });
}

}  // namespace nebula::stopped
