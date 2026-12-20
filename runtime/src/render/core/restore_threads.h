// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// While a lost device is replaced, the threads the restore waits for run above the normal priority (DUO1/F-003).
//
// With every processor busy at the normal priority a restore stands wherever it waits for another thread, and which one it
// is differs from loss to loss: one of ours at the lowest priority that holds a lock of the driver's or of the pipeline
// library's (40 s once), or a thread of the graphics driver's that is woken 50 to 100 times while a device ends and queues
// some 16 ms behind the load each time (0.8 to 4.6 s). So for that time alone every thread of this process below the normal
// priority, and the graphics driver's and Direct3D's own threads at it, run where the render thread does. Each has its
// priority back after, unless it was set anew meanwhile. Only Windows needs it: elsewhere a low priority still gets its
// share of a busy processor.

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iterator>
#include <map>
#include <thread>
#include <vector>
#endif

#include <cstddef>

namespace galaxy::render::core {

#if defined(_WIN32)
class RestoreThreads {
public:
    static constexpr int kLifted = THREAD_PRIORITY_ABOVE_NORMAL;  // the render thread's

    RestoreThreads() {
        const HMODULE system = GetModuleHandleW(L"ntdll.dll");
        if (system == nullptr) {
            return;
        }
        next_ = reinterpret_cast<Next>(reinterpret_cast<void*>(GetProcAddress(system, "NtGetNextThread")));
        query_ = reinterpret_cast<Query>(reinterpret_cast<void*>(GetProcAddress(system, "NtQueryInformationThread")));
        if (next_ == nullptr || query_ == nullptr) {
            return;
        }
        find_drivers();
        try {
            // Again and again: such a thread may be started, or lowered, at any time of the restore.
            lifter_ = std::thread([this] {
                (void)SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
                while (!over_.load(std::memory_order_acquire)) {
                    lift();
                    std::this_thread::sleep_for(kEvery);
                }
            });
        } catch (...) {  // no thread to be had: the restore takes what it takes
        }
    }
    RestoreThreads(const RestoreThreads&) = delete;
    RestoreThreads& operator=(const RestoreThreads&) = delete;
    ~RestoreThreads() { end(); }

    // Every thread lifted has its priority back when this returns. How many there were.
    std::size_t end() noexcept {
        over_.store(true, std::memory_order_release);
        if (lifter_.joinable()) {
            lifter_.join();
        }
        const std::size_t count = lifted_.size();
        for (const auto& [id, thread] : lifted_) {
            if (GetThreadPriority(thread.handle) == kLifted) {  // else it was set anew
                (void)SetThreadPriority(thread.handle, thread.priority);
            }
            CloseHandle(thread.handle);
        }
        lifted_.clear();
        return count;
    }

private:
    using Next = LONG(NTAPI*)(HANDLE process, HANDLE thread, ACCESS_MASK access, ULONG attributes, ULONG flags, HANDLE* next);
    using Query = LONG(NTAPI*)(HANDLE, int, void*, ULONG, ULONG*);
    static constexpr int kStartAddress = 9;  // ThreadQuerySetWin32StartAddress
    static constexpr std::chrono::milliseconds kEvery{5};
    struct Lifted {
        HANDLE handle = nullptr;
        int priority = THREAD_PRIORITY_NORMAL;
    };

    // The modules whose threads a restore waits for: each graphics driver this process has loaded, known by the function its
    // runtime or loader asks every such driver for, and Direct3D 12 itself.
    void find_drivers() {
        HMODULE modules[1024];
        DWORD bytes = 0u;
        if (!K32EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &bytes)) {
            return;
        }
        for (std::size_t i = 0u; i < std::min<std::size_t>(bytes / sizeof(HMODULE), std::size(modules)); ++i) {
            if (GetProcAddress(modules[i], "OpenAdapter12") != nullptr || GetProcAddress(modules[i], "vk_icdGetInstanceProcAddr") != nullptr) {
                drivers_.push_back(modules[i]);
            }
        }
        for (const wchar_t* const name : {L"D3D12Core.dll", L"d3d12.dll"}) {
            if (const HMODULE runtime = GetModuleHandleW(name); runtime != nullptr) {
                drivers_.push_back(runtime);
            }
        }
    }
    [[nodiscard]] bool drivers_own(HANDLE thread) const noexcept {
        void* start = nullptr;
        HMODULE of = nullptr;
        return query_(thread, kStartAddress, &start, sizeof(start), nullptr) >= 0 && start != nullptr &&
               GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                  static_cast<LPCWSTR>(start), &of) != FALSE &&
               std::find(drivers_.begin(), drivers_.end(), of) != drivers_.end();
    }
    void lift() noexcept {
        constexpr ACCESS_MASK kAccess = THREAD_QUERY_INFORMATION | THREAD_SET_INFORMATION;
        HANDLE at = nullptr;
        for (HANDLE next = nullptr; next_(GetCurrentProcess(), at, kAccess, 0u, 0u, &next) >= 0; next = nullptr) {
            if (at != nullptr) {
                CloseHandle(at);
            }
            at = next;
            const int priority = GetThreadPriority(at);
            if (priority < THREAD_PRIORITY_NORMAL || (priority == THREAD_PRIORITY_NORMAL && drivers_own(at))) {
                keep(at, priority);
            }
        }
        if (at != nullptr) {
            CloseHandle(at);
        }
    }
    void keep(HANDLE thread, int priority) noexcept {
        try {
            Lifted& kept = lifted_[GetThreadId(thread)];
            if (kept.handle == nullptr && !DuplicateHandle(GetCurrentProcess(), thread, GetCurrentProcess(), &kept.handle, 0u, FALSE, DUPLICATE_SAME_ACCESS)) {
                kept.handle = nullptr;
                return;
            }
            kept.priority = priority;  // the last it was given by its own
            (void)SetThreadPriority(thread, kLifted);
        } catch (...) {  // no memory for its place: it stays as it is
        }
    }

    Next next_ = nullptr;
    Query query_ = nullptr;
    std::vector<HMODULE> drivers_;
    std::atomic<bool> over_{false};
    std::map<DWORD, Lifted> lifted_;  // by the thread's id, which a kept handle holds; the lifter's until it has ended
    std::thread lifter_;
};
#else
class RestoreThreads {
public:
    RestoreThreads() {}
    std::size_t end() noexcept { return 0u; }
};
#endif

}  // namespace galaxy::render::core
