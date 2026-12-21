// SPDX-FileCopyrightText: 2026 keepvaibin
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
//
// The thread that lifts stands ready from the renderer's start (prepare), and the first lift is the restore's own. A thread
// started at the loss came too late: a new thread begins under the process's loader lock, and so do the driver's, which end
// and begin by the dozen at a loss, at the idle priority. Each stood 4.7 s with that lock before Windows ran it, one after the
// other, and the lifter behind them: its first pass came after 32, 48 and 82 s, when nothing was left to lift. So nothing here
// may ask for that lock before the first pass, or in any pass.

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iterator>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>
#endif

#include <cstddef>
#include <cstdint>

namespace galaxy::render::core {

#if defined(_WIN32)
// The one that lifts, for the whole process: never freed, as its thread may wait in it at the process's end.
class ThreadLifter {
public:
    static constexpr int kLifted = THREAD_PRIORITY_ABOVE_NORMAL;  // the render thread's
    // How long the driver's own threads stay at the normal priority at least after a restore: it still ends and begins some.
    static constexpr std::chrono::milliseconds kAfter{5000};
    // How long after a restore a frame that does not end lifts the threads once more, while every pipeline is made again. The
    // driver's threads and the workers that make them hold its locks, the heap's and the address space's at their low
    // priorities: a game stood 110 s behind one after the other, 4.7 s each, a second after a restore that had taken 0.15 s.
    static constexpr std::chrono::milliseconds kWatched{60000};
    static constexpr std::chrono::milliseconds kStuck{100};  // no frame for so long

    static ThreadLifter& one() {
        static ThreadLifter* const lifter = new ThreadLifter();
        return *lifter;
    }

    // `also`: a module taken for a driver (the tests').
    void begin(HMODULE also) {
        {
            const std::lock_guard guard(lock_);
            if (users_++ == 0u) {
                count_ = 0u;
            }
            pass(kLifted);  // now, on this thread: those below the normal priority need no driver known
        }
        wake_.notify_one();
        std::vector<Range> drivers = find_drivers(also);  // outside the lock: this may wait for the loader's
        const std::lock_guard guard(lock_);
        drivers_ = std::move(drivers);
    }

    // A frame is through (the render thread).
    void frame_done() noexcept { frames_.fetch_add(1u, std::memory_order_relaxed); }

    // With the last restore's end every thread of ours has its priority back when this returns, the driver's after kAfter.
    // How many were lifted.
    std::size_t end() noexcept {
        const std::lock_guard guard(lock_);
        if (--users_ == 0u) {
            ended_ = moved_ = std::chrono::steady_clock::now();
            watched_ = true;
            settle(true);
        }
        return count_;
    }

private:
    using Next = LONG(NTAPI*)(HANDLE process, HANDLE thread, ACCESS_MASK access, ULONG attributes, ULONG flags, HANDLE* next);
    using Query = LONG(NTAPI*)(HANDLE, int, void*, ULONG, ULONG*);
    static constexpr int kStartAddress = 9;  // ThreadQuerySetWin32StartAddress
    static constexpr std::chrono::milliseconds kEvery{5};
    struct Range {
        const std::byte* start = nullptr;
        std::size_t bytes = 0u;
    };
    struct Lifted {
        DWORD id = 0u;  // held by the handle
        HANDLE handle = nullptr;
        int priority = THREAD_PRIORITY_NORMAL;  // the last it was given by its own
        int given = THREAD_PRIORITY_NORMAL;     // the last it was given here
    };

    ThreadLifter() {
        lifted_.reserve(1024u);  // a pass asks for no memory: a starved thread may hold the heap
        const HMODULE system = GetModuleHandleW(L"ntdll.dll");
        if (system == nullptr) {
            return;
        }
        next_ = reinterpret_cast<Next>(reinterpret_cast<void*>(GetProcAddress(system, "NtGetNextThread")));
        query_ = reinterpret_cast<Query>(reinterpret_cast<void*>(GetProcAddress(system, "NtQueryInformationThread")));
        if (next_ == nullptr || query_ == nullptr) {
            return;
        }
        try {
            std::thread([this] { run(); }).detach();
        } catch (...) {  // no thread to be had: a restore has its first pass
        }
    }

    // Again and again while a restore lasts and for a while after: such a thread may be started, or lowered, at any time.
    void run() {
        (void)SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        std::unique_lock guard(lock_);
        for (;;) {
            wake_.wait(guard, [this] { return users_ != 0u || watched_; });
            const auto now = std::chrono::steady_clock::now();
            if (const std::uint64_t frames = frames_.load(std::memory_order_relaxed); frames != seen_) {
                seen_ = frames;
                moved_ = now;
            }
            const bool calm = now - ended_ >= kAfter;
            if (users_ != 0u) {
                pass(kLifted);
            } else if (now - ended_ >= kWatched) {
                settle(false);
                watched_ = false;
            } else if (now - moved_ >= kStuck) {
                pass(kLifted);
                stuck_ = true;
            } else {
                if (std::exchange(stuck_, false) || (calm && !lifted_.empty())) {
                    settle(!calm);
                }
                if (!calm) {
                    pass(THREAD_PRIORITY_NORMAL);
                }
            }
            guard.unlock();
            std::this_thread::sleep_for(kEvery);
            guard.lock();
        }
    }

    // Every thread lifted has its priority back, but for the driver's own low ones when they are kept: these are left at the
    // normal priority.
    void settle(bool drivers_kept) noexcept {
        for (Lifted& thread : lifted_) {
            if (drivers_kept && thread.priority < THREAD_PRIORITY_NORMAL && drivers_own(thread.handle) &&
                GetThreadPriority(thread.handle) == thread.given) {
                give(thread, THREAD_PRIORITY_NORMAL);
            } else {
                give_back(thread);
            }
        }
        std::erase_if(lifted_, [](const Lifted& thread) { return thread.handle == nullptr; });
    }

    // The modules whose threads a restore waits for: each graphics driver this process has loaded, known by the function its
    // runtime or loader asks every such driver for, and Direct3D itself.
    static std::vector<Range> find_drivers(HMODULE also) {
        std::vector<Range> drivers;
        const auto add = [&drivers](HMODULE module) {
            MODULEINFO info{};
            if (module != nullptr && K32GetModuleInformation(GetCurrentProcess(), module, &info, sizeof(info))) {
                drivers.push_back({static_cast<const std::byte*>(info.lpBaseOfDll), info.SizeOfImage});
            }
        };
        add(also);
        HMODULE modules[1024];
        DWORD bytes = 0u;
        if (K32EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &bytes)) {
            for (std::size_t i = 0u; i < std::min<std::size_t>(bytes / sizeof(HMODULE), std::size(modules)); ++i) {
                for (const char* const asked : {"OpenAdapter12", "OpenAdapter10_2", "vk_icdGetInstanceProcAddr"}) {
                    if (GetProcAddress(modules[i], asked) != nullptr) {
                        add(modules[i]);
                        break;
                    }
                }
            }
        }
        for (const wchar_t* const name : {L"D3D12Core.dll", L"d3d12.dll", L"d3d11.dll"}) {
            add(GetModuleHandleW(name));
        }
        return drivers;
    }
    [[nodiscard]] bool drivers_own(HANDLE thread) const noexcept {
        const std::byte* start = nullptr;
        return query_(thread, kStartAddress, &start, sizeof(start), nullptr) >= 0 &&
               std::any_of(drivers_.begin(), drivers_.end(), [start](const Range& driver) {
                   return start >= driver.start && start < driver.start + driver.bytes;
               });
    }

    // Every thread that may hold a restore up, to `to`: in a restore those below the normal priority and the driver's at it,
    // after one the driver's below it.
    void pass(int to) noexcept {
        if (next_ == nullptr || query_ == nullptr) {
            return;
        }
        constexpr ACCESS_MASK kAccess = THREAD_QUERY_INFORMATION | THREAD_SET_INFORMATION;
        HANDLE at = nullptr;
        for (HANDLE next = nullptr; next_(GetCurrentProcess(), at, kAccess, 0u, 0u, &next) >= 0; next = nullptr) {
            if (at != nullptr) {
                CloseHandle(at);
            }
            at = next;
            const int priority = GetThreadPriority(at);
            if (to == kLifted ? priority < THREAD_PRIORITY_NORMAL || (priority == THREAD_PRIORITY_NORMAL && drivers_own(at))
                              : priority < THREAD_PRIORITY_NORMAL && drivers_own(at)) {
                lift(at, priority, to);
            }
        }
        if (at != nullptr) {
            CloseHandle(at);
        }
    }
    void lift(HANDLE thread, int priority, int to) noexcept {
        const DWORD id = GetThreadId(thread);
        auto kept = std::find_if(lifted_.begin(), lifted_.end(), [id](const Lifted& had) { return had.id == id; });
        if (kept == lifted_.end()) {
            Lifted fresh{id, nullptr, priority, priority};
            if (!DuplicateHandle(GetCurrentProcess(), thread, GetCurrentProcess(), &fresh.handle, 0u, FALSE, DUPLICATE_SAME_ACCESS)) {
                return;
            }
            try {
                lifted_.push_back(fresh);
            } catch (...) {  // no memory for its place: it stays as it is
                CloseHandle(fresh.handle);
                return;
            }
            kept = std::prev(lifted_.end());
            ++count_;
        } else if (priority != kept->given) {
            kept->priority = priority;  // set anew by its own
        }
        give(*kept, to);
    }
    static void give(Lifted& thread, int priority) noexcept {
        if (SetThreadPriority(thread.handle, priority)) {
            thread.given = priority;
        }
    }
    static void give_back(Lifted& thread) noexcept {
        if (GetThreadPriority(thread.handle) == thread.given) {  // else it was set anew
            (void)SetThreadPriority(thread.handle, thread.priority);
        }
        CloseHandle(thread.handle);
        thread.handle = nullptr;
    }

    Next next_ = nullptr;
    Query query_ = nullptr;
    std::mutex lock_;
    std::condition_variable wake_;
    std::vector<Range> drivers_;
    std::vector<Lifted> lifted_;
    std::size_t users_ = 0u;  // restores under way
    std::size_t count_ = 0u;
    std::atomic<std::uint64_t> frames_{0u};
    std::uint64_t seen_ = 0u;
    std::chrono::steady_clock::time_point ended_{};  // the last restore
    std::chrono::steady_clock::time_point moved_{};  // the last frame seen through since
    bool watched_ = false;
    bool stuck_ = false;
};

class RestoreThreads {
public:
    static constexpr int kLifted = ThreadLifter::kLifted;

    // Once the renderer starts, long before any loss.
    static void prepare() { (void)ThreadLifter::one(); }

    // A frame is through (the render thread): for a while after a restore, none for 0.1 s has the threads lifted again.
    static void frame_done() noexcept { ThreadLifter::one().frame_done(); }

    explicit RestoreThreads(HMODULE also = nullptr) { ThreadLifter::one().begin(also); }
    RestoreThreads(const RestoreThreads&) = delete;
    RestoreThreads& operator=(const RestoreThreads&) = delete;
    ~RestoreThreads() { end(); }

    // How many threads there were.
    std::size_t end() noexcept { return std::exchange(over_, true) ? 0u : ThreadLifter::one().end(); }

private:
    bool over_ = false;
};
#else
class RestoreThreads {
public:
    static void prepare() {}
    static void frame_done() noexcept {}
    RestoreThreads() {}
    std::size_t end() noexcept { return 0u; }
};
#endif

}  // namespace galaxy::render::core
