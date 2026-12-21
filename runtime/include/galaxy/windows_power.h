// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Thread naming, the timer-resolution hold and the power-throttling opt-out for the host's threads.
#pragma once

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#include "galaxy/windows_later.h"
#include <atomic>
#include <mutex>
#include <thread>

#include <cstddef>
#include <cstdio>

// SetProcessInformation (Windows 8), looked up (windows_later.h); windows_power_tests.cpp defines its own.
#if !defined(GALAXY_SET_PROCESS_INFORMATION)
#define GALAXY_SET_PROCESS_INFORMATION ::galaxy::win::set_process_information
#endif

namespace galaxy::host {

// The stack kept back on each of Nebula's threads for its own stack overflow (ST4): the crash handler, the report's
// facts and the hand-over to the crash writer run on what is left of the overflowing thread's stack, and Windows
// leaves a thread a page or two of it unless the thread asked for more.
inline constexpr ULONG kThreadStackGuarantee = 64u * 1024u;

// The calling thread keeps `bytes` of its stack back for its stack overflow's handlers. Each thread asks for itself,
// first thing (name_current_thread does). False when the system refused (the thread's stack is too small for it).
inline bool set_thread_stack_guarantee(ULONG bytes = kThreadStackGuarantee) noexcept {
    ULONG asked = bytes;
    return SetThreadStackGuarantee(&asked) != FALSE;
}

// What the calling thread keeps back now (0: the system's default).
[[nodiscard]] inline ULONG thread_stack_guarantee() noexcept {
    ULONG current = 0;
    return SetThreadStackGuarantee(&current) != FALSE ? current : 0u;
}

// Names the calling thread for debuggers, profilers and minidumps, and logs the
// mapping once so a crash line's thread id identifies the thread's role. Every Nebula thread names itself first
// thing, so this also keeps its stack guarantee back (set_thread_stack_guarantee).
inline void name_current_thread(const wchar_t* name) noexcept {
    (void)set_thread_stack_guarantee();
    (void)::galaxy::win::set_thread_description(GetCurrentThread(), name);
    char narrow[96]{};
    for (std::size_t i = 0; name[i] != L'\0' && i + 1u < sizeof(narrow); ++i) {
        narrow[i] = name[i] < 0x80 ? static_cast<char>(name[i]) : '?';
    }
    std::fprintf(stderr, "[thread] name=%s id=%lu\n", narrow,
                 static_cast<unsigned long>(GetCurrentThreadId()));
}

// Whether the machine runs on its battery, as the OS says (SYSTEM_POWER_STATUS: ACLineStatus 0 offline, 1 online, 255 not
// known); false when it cannot say.
[[nodiscard]] inline bool running_on_battery() noexcept {
    SYSTEM_POWER_STATUS status{};
    return GetSystemPowerStatus(&status) != FALSE && status.ACLineStatus == 0;
}

// The calling thread asks the OS for efficiency (EcoQoS: efficiency cores and lower clocks), or takes the request back.
inline void set_current_thread_efficiency(bool efficient) noexcept {
    THREAD_POWER_THROTTLING_STATE state{};
    state.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
    state.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
    state.StateMask = efficient ? THREAD_POWER_THROTTLING_EXECUTION_SPEED : 0u;
    (void)::galaxy::win::set_thread_information(GetCurrentThread(), ThreadPowerThrottling, &state, sizeof(state));
}

// Background work (the shape builder, loaders): the calling thread runs where the game's and the renderer's threads leave a
// core idle, and on battery asks for efficiency too (the frame threads never do: the frame's time is what the battery buys).
inline void lower_current_thread_priority() noexcept {
    (void)SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    if (running_on_battery()) {
        set_current_thread_efficiency(true);
    }
}

// A lowered background thread whose work a frame thread or a load now waits for (a pipeline a draw missed, a scene's load
// gate), from itself: the normal priority and no efficiency request while `waited`; lower_current_thread_priority's again
// after.
inline void set_current_thread_waited_for(bool waited) noexcept {
    if (!waited) {
        lower_current_thread_priority();
        return;
    }
    (void)SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
    set_current_thread_efficiency(false);
}

// A lowered background thread another thread now waits for (a stop's join): the normal priority again and no efficiency
// request, so the job it is in finishes at a frame thread's pace. Windows' priorities are strict: beside busy threads of
// the normal priority, one at the lowest runs only when the scheduler lifts it against starvation, seconds apart, and a
// device restore that joined such threads took 16 s on a loaded PC (N-1072).
inline void raise_waited_thread(std::thread& thread) noexcept {
    const HANDLE handle = static_cast<HANDLE>(thread.native_handle());
    (void)SetThreadPriority(handle, THREAD_PRIORITY_NORMAL);
    THREAD_POWER_THROTTLING_STATE state{};
    state.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
    state.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
    state.StateMask = 0u;
    (void)::galaxy::win::set_thread_information(handle, ThreadPowerThrottling, &state, sizeof(state));
}

// The calling thread's id, for raise_thread_for_wait.
inline unsigned long current_thread_id() noexcept {
    return GetCurrentThreadId();
}

// A thread of this process below the normal priority, by its id, raised as raise_waited_thread does while another thread
// waits for what it holds (a Present for a pipeline creation in flight: present_gate.h). True when it was below and is
// raised now; false when it already ran at the normal priority or above, or could not be opened. The raised thread lowers
// itself again when its own work allows (Pipelines::worker).
inline bool raise_thread_for_wait(unsigned long id) noexcept {
    const HANDLE handle = OpenThread(THREAD_SET_INFORMATION | THREAD_QUERY_LIMITED_INFORMATION, FALSE, id);
    if (handle == nullptr) {
        return false;
    }
    const int before = GetThreadPriority(handle);
    bool raised = false;
    if (before != THREAD_PRIORITY_ERROR_RETURN && before < THREAD_PRIORITY_NORMAL &&
        SetThreadPriority(handle, THREAD_PRIORITY_NORMAL) != FALSE) {
        THREAD_POWER_THROTTLING_STATE state{};
        state.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
        state.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
        state.StateMask = 0u;
        (void)::galaxy::win::set_thread_information(handle, ThreadPowerThrottling, &state, sizeof(state));
        raised = true;
    }
    (void)CloseHandle(handle);
    return raised;
}

// timeBeginPeriod(1) while held; repeated calls with the same value do nothing. Any thread (PW11): the state and its
// call change together under one lock, so a begin and an end from two threads never cross (an end first was a release
// of a period never begun, then a begin never ended).
inline void hold_high_resolution_timer(bool hold) noexcept {
    static std::mutex lock;
    static bool held = false;
    const std::lock_guard<std::mutex> guard(lock);
    if (held == hold) return;
    if (HMODULE winmm = LoadLibraryW(L"winmm.dll")) {
        using PeriodFn = UINT(WINAPI*)(UINT);
        if (auto call = reinterpret_cast<PeriodFn>(GetProcAddress(winmm, hold ? "timeBeginPeriod" : "timeEndPeriod"))) {
            if (call(1) == 0u) held = hold;  // TIMERR_NOERROR
        }
    }
}

// Request execution-speed QoS for the process, and retain its timer-resolution requests when Windows supports that
// policy. This does not select a core or override thermal/power limits. The timer flag requires a newer OS than
// execution-speed control, so the older policy is requested if the combined request is rejected. Unsupported OS
// versions may reject both.
inline void opt_out_of_power_throttling_process() noexcept {
    PROCESS_POWER_THROTTLING_STATE state{};
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    // PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION == 0x4.
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | 0x4u;
    state.StateMask = 0;
    if (!GALAXY_SET_PROCESS_INFORMATION(
            GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state))) {
        state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
        (void)GALAXY_SET_PROCESS_INFORMATION(
            GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
    }
}

// The process asks the OS for efficiency (EcoQoS: efficiency cores, lower clocks, and no wish to keep the timer fast), or goes
// back to the opt-out above. A thread that must keep its time (the audio device's) opts out on its own with
// set_current_thread_efficiency(false); that wins over the process. The same fallback as the opt-out: the combined request first,
// then execution speed alone.
inline void set_process_efficiency(bool efficient) noexcept {
    if (!efficient) {
        opt_out_of_power_throttling_process();
        return;
    }
    PROCESS_POWER_THROTTLING_STATE state{};
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | 0x4u;
    state.StateMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | 0x4u;
    if (!GALAXY_SET_PROCESS_INFORMATION(
            GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state))) {
        state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
        state.StateMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
        (void)GALAXY_SET_PROCESS_INFORMATION(
            GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
    }
}

// The display (and with it the system) stays awake while held, or the OS's own idle timers rule again. Per thread: call both from
// the same thread (the host's main thread).
inline void keep_display_on(bool keep) noexcept {
    (void)SetThreadExecutionState(keep ? (ES_CONTINUOUS | ES_DISPLAY_REQUIRED) : ES_CONTINUOUS);
}

}  // namespace galaxy::host
#else
#include <pthread.h>
#include <thread>
#if defined(__APPLE__)
#include <pthread/qos.h>
#else
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include <cstddef>

namespace galaxy::host {
// The thread's name in the platform's tools (top, perf, debuggers): its first 15 characters, as Linux keeps.
inline void name_current_thread(const wchar_t* name) noexcept {
    char narrow[16]{};
    for (std::size_t i = 0; name[i] != L'\0' && i + 1u < sizeof(narrow); ++i) {
        narrow[i] = name[i] < 0x80 ? static_cast<char>(name[i]) : '?';
    }
#if defined(__APPLE__)
    (void)pthread_setname_np(narrow);
#else
    (void)pthread_setname_np(pthread_self(), narrow);
#endif
}
// Background work (the pipeline workers): the frame's threads run first wherever a core is contended. Apple: the class for
// long work nobody waits on (the frame's threads are user-interactive, perf_hint.cpp). Linux and Android: nice 10 (Android's
// THREAD_PRIORITY_BACKGROUND), about a tenth of a core's time beside a frame thread at nice 0 when both want it.
inline void lower_current_thread_priority() noexcept {
#if defined(__APPLE__)
    (void)pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#else
    (void)setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);
#endif
}
// A lowered background thread whose work a frame thread or a load now waits for, from itself: Apple's user-initiated class,
// nice 0 on Linux and Android where the system allows it (RLIMIT_NICE; refused, the thread keeps nice 10) while `waited`;
// lower_current_thread_priority's again after.
inline void set_current_thread_waited_for(bool waited) noexcept {
#if defined(__APPLE__)
    (void)pthread_set_qos_class_self_np(waited ? QOS_CLASS_USER_INITIATED : QOS_CLASS_UTILITY, 0);
#else
    (void)setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), waited ? 0 : 10);
#endif
}
// A waited-for lowered thread keeps its class here: Linux's fair scheduler gives nice 10 its share of a contended core and
// Apple's utility class is not starved, so a join is not held as on Windows (N-1072).
inline void raise_waited_thread(std::thread&) noexcept {}
// The present gate is Direct3D 12's alone: nothing to raise here.
inline unsigned long current_thread_id() noexcept {
    return 0u;
}
inline bool raise_thread_for_wait(unsigned long) noexcept {
    return false;
}
inline void opt_out_of_power_throttling_process() noexcept {}
}  // namespace galaxy::host
#endif
