// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A program the game starts for its own work and waits for (the mods' cook, the shader compiler) ends with the game,
// however the game ends (exit, crash, killed from outside): it runs in one job object of this process that kills its
// members when its last handle closes. That handle is never closed and never inherited, so it closes only when the
// system ends this process. The game itself is not in that job, so what the game starts without start_child (its own
// start-again, the crash report, the launcher) outlives it as before.
//
// The game may run inside another job (a launcher's, a test harness's, a debugger's): with breakaway allowed silently
// a child leaves that job and joins only this one; otherwise it is in both (nested jobs, Windows 8 and later).
#pragma once

#if defined(_WIN32)
#include "galaxy/windows_api.h"

#include <atomic>
#include <cstdio>
#include <string>

namespace galaxy::windows {

// The job, made on first use; null when the system refused to make it.
[[nodiscard]] inline HANDLE children_job() noexcept {
    static const HANDLE job = []() noexcept -> HANDLE {
        const HANDLE made = CreateJobObjectW(nullptr, nullptr);
        if (made == nullptr) return nullptr;
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(made, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
            CloseHandle(made);
            return nullptr;
        }
        return made;
    }();
    return job;
}

// Where the one line goes that says a child could not be tied to the game (the host's log). Set before the first
// start_child; null: nothing is said.
inline std::atomic<void (*)(const char* text)>& child_note() noexcept {
    static std::atomic<void (*)(const char* text)> note{nullptr};
    return note;
}

enum class ChildStart { NotStarted, Tied, Untied };

// CreateProcessW for start_child. `job`: the new process is in it from its first moment (null: it is in none yet).
// `output`, an inheritable handle: its standard output and error, the one handle it inherits (null: it inherits none).
[[nodiscard]] inline bool create_child(const wchar_t* program, std::wstring& command, DWORD flags, HANDLE job, HANDLE output,
                                       PROCESS_INFORMATION& process) noexcept {
    constexpr DWORD_PTR kJobList = 0x0002000Du;  // PROC_THREAD_ATTRIBUTE_JOB_LIST (Windows 10)
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    if (output != nullptr) {
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdOutput = output;
        startup.StartupInfo.hStdError = output;
    }
    // A list of one or two attributes, about 70 bytes; a system that wanted more would refuse it, which is an error here.
    alignas(16) unsigned char room[256];
    SIZE_T bytes = sizeof(room);
    const DWORD attributes = (job != nullptr ? 1u : 0u) + (output != nullptr ? 1u : 0u);
    const auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(room);
    if (attributes != 0u) {
        if (!InitializeProcThreadAttributeList(list, attributes, 0u, &bytes)) return false;
        startup.lpAttributeList = list;
    }
    BOOL made = (job == nullptr || UpdateProcThreadAttribute(list, 0u, kJobList, &job, sizeof(job), nullptr, nullptr)) &&
                (output == nullptr || UpdateProcThreadAttribute(list, 0u, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &output,
                                                                sizeof(output), nullptr, nullptr));
    made = made && CreateProcessW(program, command.data(), nullptr, nullptr, output != nullptr,
                                  flags | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &startup.StartupInfo, &process);
    const DWORD why = made ? 0u : GetLastError();
    if (attributes != 0u) DeleteProcThreadAttributeList(list);
    if (made) return true;
    process = {};
    SetLastError(why);
    return false;
}

// CreateProcessW(program, command, ..., flags) for such a program, made in the job. A program made first and put in the job
// after stands outside it for a moment: a game that ended then left it there, suspended for ever, its file locked. Only where
// the system refuses to make it in the job is it made that way. Untied: it runs, but the system refused to put it in the job
// (the error is said once a session through child_note), so it may outlive the game. NotStarted: `process` is empty and
// GetLastError holds why. `output`: create_child.
[[nodiscard]] inline ChildStart start_child(const wchar_t* program, std::wstring& command, DWORD flags,
                                            PROCESS_INFORMATION& process, HANDLE output = nullptr) noexcept {
    process = {};
    const HANDLE job = children_job();
    if (job != nullptr && create_child(program, command, flags, job, output, process)) return ChildStart::Tied;
    if (!create_child(program, command, flags | CREATE_SUSPENDED, nullptr, output, process)) return ChildStart::NotStarted;
    const bool tied = job != nullptr && AssignProcessToJobObject(job, process.hProcess) != FALSE;
    const DWORD why = tied ? 0u : (job == nullptr ? ERROR_INVALID_HANDLE : GetLastError());
    if (ResumeThread(process.hThread) == static_cast<DWORD>(-1)) {
        const DWORD resume_error = GetLastError();
        TerminateProcess(process.hProcess, 1u);
        WaitForSingleObject(process.hProcess, 5000u);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        process = {};
        SetLastError(resume_error);
        return ChildStart::NotStarted;
    }
    if (tied) return ChildStart::Tied;
    static std::atomic<bool> said{false};
    if (!said.exchange(true)) {
        if (void (*const note)(const char*) = child_note().load()) {
            char text[160];
            std::snprintf(text, sizeof(text),
                          "a program started for the game could not be tied to it (error %lu): it may outlive the game",
                          static_cast<unsigned long>(why));
            note(text);
        }
    }
    return ChildStart::Untied;
}

}  // namespace galaxy::windows
#endif
