// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// pipeline_crew.h: a stop goes on without a worker the driver holds, and only then. The "driver" here is a gate a test opens.
#include "pipeline_crew.h"
#include "restore_threads.h"

#include <atomic>
#include <cstdio>
#include <memory>
#include <thread>

using galaxy::render::core::PipelineCrew;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {

bool expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAILED: %s\n", what);
    }
    return ok;
}

// A call that returns when the test says so.
struct Gate {
    std::atomic<bool> inside{false}, open{false};
    void call() {
        inside.store(true);
        while (!open.load()) {
            std::this_thread::sleep_for(1ms);
        }
    }
    void wait_inside() const {
        while (!inside.load()) {
            std::this_thread::yield();
        }
    }
};

std::chrono::milliseconds since(Clock::time_point began) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - began);
}

// What F-003 was: one call that does not come back. The stop returns after its patience, names that worker alone, and the
// worker learns of it at the call's end; what it made is kept for the lost device.
bool a_held_worker_is_left() {
    const auto crew = std::make_shared<PipelineCrew>(3u);
    Gate gate;
    std::atomic<int> touched{0};  // stands for Pipelines: written by a worker only while it is its own
    std::atomic<bool> told{false};
    std::thread held([&, crew] {
        if (crew->enter(1u)) {
            gate.call();
            if (!crew->leave(1u, 0xABCu)) {
                told.store(true);
                crew->ended(1u);
                return;
            }
        }
        touched.fetch_add(1);
        crew->ended(1u);
    });
    std::thread idle0([crew] { crew->ended(0u); });
    std::thread idle2([crew] { crew->ended(2u); });
    gate.wait_inside();
    const auto began = Clock::now();
    const std::vector<std::size_t> left = crew->stop(50ms);
    const auto took = since(began);
    bool ok = expect(left.size() == 1u && left[0] == 1u, "the worker in the driver alone is left behind");
    ok &= expect(took >= 45ms && took < 2000ms, "the stop gave the call its moment and no more");
    ok &= expect(!told.load(), "the call had not come back when the stop returned");
    gate.open.store(true);
    held.join();
    idle0.join();
    idle2.join();
    ok &= expect(told.load() && touched.load() == 0, "the worker left behind touched nothing after its call");
    ok &= expect(crew->strays().size() == 1u && crew->strays()[0] == 0xABCu, "what it made is kept for the device's end");
    return ok;
}

// The twin: a call that ends within the patience leaves nobody behind, and the worker goes on to its end as its own.
bool a_quick_call_is_waited_for() {
    const auto crew = std::make_shared<PipelineCrew>(1u);
    Gate gate;
    std::atomic<int> touched{0};
    std::thread worker([&, crew] {
        if (crew->enter(0u)) {
            gate.call();
            if (crew->leave(0u, 1u)) {
                touched.fetch_add(1);
            }
        }
        crew->ended(0u);
    });
    gate.wait_inside();
    std::thread opener([&] {
        std::this_thread::sleep_for(20ms);
        gate.open.store(true);
    });
    const bool none = crew->stop(10000ms).empty();
    const int seen = touched.load();
    opener.join();
    worker.join();
    return expect(none && seen == 1 && crew->strays().empty(), "a call that ends in time: its worker finished, then the stop returned");
}

// A worker outside the driver holds what the stop is about to free: waited for past any patience.
bool a_worker_at_its_own_work_is_never_left() {
    const auto crew = std::make_shared<PipelineCrew>(1u);
    std::atomic<bool> finished{false};
    std::thread worker([&, crew] {
        std::this_thread::sleep_for(150ms);
        finished.store(true);
        crew->ended(0u);
    });
    const bool none = crew->stop(1ms).empty();
    const bool first = finished.load();
    worker.join();
    return expect(none && first, "the stop waited past its patience for a worker outside the driver");
}

// F-003's second half: a worker that lowers itself after the stop raised it once. Here it needs raising three times, each
// after it has sunk again; a stop that raised it only at its beginning would wait for ever (here: until the test's own limit).
bool a_worker_that_sinks_again_is_raised_again() {
    const auto crew = std::make_shared<PipelineCrew>(1u);
    std::atomic<bool> up{false}, gave_up{false};
    std::thread worker([&, crew] {
        const auto began = Clock::now();
        for (int sinks = 0; sinks < 3; ++sinks) {
            up.store(false);
            while (!up.load() && !gave_up.load()) {
                std::this_thread::sleep_for(1ms);
                gave_up.store(gave_up.load() || since(began) > 2000ms);
            }
        }
        crew->ended(0u);
    });
    const auto began = Clock::now();
    const bool none = crew->stop(1ms, [&] { up.store(true); }).empty();
    const auto took = since(began);
    worker.join();
    return expect(none && !gave_up.load() && took < 1000ms, "the stop raised a worker as often as it sank");
}

// The same for a worker that sank with a lock in its hands: only a raise lets it give the lock back.
bool a_lock_held_by_a_sunken_worker_comes_back() {
    std::mutex mutex;
    std::atomic<bool> held{false}, up{false}, gave_up{false};
    std::thread worker([&] {
        const std::lock_guard<std::mutex> lock(mutex);
        held.store(true);
        const auto began = Clock::now();
        while (!up.load() && !gave_up.load()) {
            std::this_thread::sleep_for(1ms);
            gave_up.store(since(began) > 2000ms);
        }
    });
    while (!held.load()) {
        std::this_thread::yield();
    }
    const bool owns = galaxy::render::core::lock_raising(mutex, [&] { up.store(true); }).owns_lock();
    worker.join();
    return expect(owns && !gave_up.load(), "the lock's holder was raised while the lock was waited for");
}

// Back from one call at the moment of the stop, a worker begins no other.
bool no_call_begins_after_a_stop() {
    const auto crew = std::make_shared<PipelineCrew>(1u);
    Gate gate;
    std::atomic<bool> second{true};
    std::thread worker([&, crew] {
        if (crew->enter(0u)) {
            gate.call();
            if (crew->leave(0u, 0u)) {
                second.store(crew->enter(0u));
            }
        }
        crew->ended(0u);
    });
    gate.wait_inside();
    std::thread opener([&] {
        std::this_thread::sleep_for(50ms);  // the stop has begun by then
        gate.open.store(true);
    });
    const bool none = crew->stop(10000ms).empty();
    opener.join();
    worker.join();
    return expect(none && !second.load(), "no driver call begins once a stop has");
}

// Many workers in and out of calls while the stop comes at any moment: each is either left or ended, never both, never lost.
bool every_worker_is_accounted_for() {
    for (int turn = 0; turn < 200; ++turn) {
        constexpr std::size_t kWorkers = 8u;
        const auto crew = std::make_shared<PipelineCrew>(kWorkers);
        std::atomic<std::size_t> ended{0u}, dropped{0u};
        std::vector<std::thread> threads;
        for (std::size_t i = 0u; i < kWorkers; ++i) {
            threads.emplace_back([&, i, crew] {
                while (crew->enter(i)) {
                    std::this_thread::sleep_for(std::chrono::microseconds(50u * (i + 1u)));
                    if (!crew->leave(i, 7u)) {
                        dropped.fetch_add(1u);
                        crew->ended(i);
                        return;
                    }
                }
                ended.fetch_add(1u);
                crew->ended(i);
            });
        }
        const std::size_t left = crew->stop(0ms).size();
        if (ended.load() != kWorkers - left) {
            for (std::thread& thread : threads) {
                thread.join();
            }
            return expect(false, "a worker not left behind had ended when the stop returned");
        }
        for (std::thread& thread : threads) {
            thread.join();
        }
        if (dropped.load() != left || crew->strays().size() != left) {
            return expect(false, "as many were told as the stop left behind");
        }
    }
    return true;
}

#if defined(_WIN32)
// A restore's lift: a thread below the normal priority runs at the render thread's until the end, and has its own again; one
// set anew meanwhile keeps that; one of ours at the normal priority is never touched.
bool a_low_thread_is_lifted_for_a_restore() {
    Gate gates[3];
    std::thread threads[3];
    for (std::size_t i = 0u; i < 3u; ++i) {
        threads[i] = std::thread([&gate = gates[i]] { gate.call(); });
        gates[i].wait_inside();
    }
    const auto priority = [&](std::size_t i) { return GetThreadPriority(static_cast<HANDLE>(threads[i].native_handle())); };
    const auto set = [&](std::size_t i, int to) { (void)SetThreadPriority(static_cast<HANDLE>(threads[i].native_handle()), to); };
    set(0u, THREAD_PRIORITY_LOWEST);
    set(1u, THREAD_PRIORITY_IDLE);
    galaxy::render::core::RestoreThreads lifted;
    for (const auto began = Clock::now(); since(began) < 5000ms && (priority(0u) != lifted.kLifted || priority(1u) != lifted.kLifted);) {
        std::this_thread::sleep_for(1ms);
    }
    bool ok = expect(priority(0u) == lifted.kLifted && priority(1u) == lifted.kLifted, "both low threads are lifted");
    ok &= expect(priority(2u) == THREAD_PRIORITY_NORMAL, "a normal thread of ours is left as it is");
    set(1u, THREAD_PRIORITY_NORMAL);  // waited for by a draw meanwhile (raise_waited_thread)
    ok &= expect(lifted.end() >= 2u, "the end tells how many");
    ok &= expect(priority(0u) == THREAD_PRIORITY_LOWEST, "the low thread is low again");
    ok &= expect(priority(1u) == THREAD_PRIORITY_NORMAL, "what was set meanwhile is kept");
    for (std::size_t i = 0u; i < 3u; ++i) {
        gates[i].open.store(true);
        threads[i].join();
    }
    return ok;
}

// The lift with the process's loader lock held by another thread, as a starved thread of the driver's holds it at a loss
// (DUO1/F-003: restores of 20 to 82 s): no thread begins under it, so one started at the loss lifts nobody until it is free.
bool a_lift_waits_for_no_loader_lock() {
    using galaxy::render::core::RestoreThreads;
    using Lock = LONG(NTAPI*)(ULONG flags, ULONG* state, void** cookie);
    using Unlock = LONG(NTAPI*)(ULONG flags, void* cookie);
    const HMODULE system = GetModuleHandleW(L"ntdll.dll");
    const auto take = reinterpret_cast<Lock>(reinterpret_cast<void*>(GetProcAddress(system, "LdrLockLoaderLock")));
    const auto leave = reinterpret_cast<Unlock>(reinterpret_cast<void*>(GetProcAddress(system, "LdrUnlockLoaderLock")));
    if (!expect(take != nullptr && leave != nullptr, "the loader lock can be taken")) {
        return false;
    }
    RestoreThreads::prepare();
    Gate gate;
    std::thread low([&gate] { gate.call(); });
    gate.wait_inside();
    const HANDLE thread = static_cast<HANDLE>(low.native_handle());
    (void)SetThreadPriority(thread, THREAD_PRIORITY_IDLE);

    std::atomic<bool> held{false}, go{false}, first{false}, second{false};
    const auto lifted_within = [thread](std::chrono::milliseconds time) {
        for (const auto began = Clock::now(); since(began) < time;) {
            if (GetThreadPriority(thread) == RestoreThreads::kLifted) {
                return true;
            }
            std::this_thread::sleep_for(1ms);
        }
        return false;
    };
    std::thread holder([&] {  // holds it for both looks, whatever they find, so nothing here can stand for ever
        ULONG state = 0u;
        void* cookie = nullptr;
        (void)take(0u, &state, &cookie);
        held.store(true);
        while (!go.load()) {
            std::this_thread::sleep_for(1ms);
        }
        first.store(lifted_within(1000ms));
        (void)SetThreadPriority(thread, THREAD_PRIORITY_IDLE);  // sinks again, or is another just begun
        second.store(lifted_within(1000ms));
        (void)leave(0u, cookie);
    });
    while (!held.load()) {
        std::this_thread::sleep_for(1ms);
    }
    go.store(true);
    RestoreThreads lifted;
    holder.join();
    (void)lifted.end();
    const bool ok = expect(first.load(), "a low thread is lifted while the loader lock is held") &
                    expect(second.load(), "and lifted again while it still is") &
                    expect(GetThreadPriority(thread) == THREAD_PRIORITY_IDLE, "and has its own priority back");
    gate.open.store(true);
    low.join();
    return ok;
}

// After a restore a frame that does not end lifts every low thread again, ours too, and the next frame lets them sink: a game
// stood 110 s behind its own workers and the driver's. With frames going on, ours stay as low as they were.
bool a_stuck_frame_lifts_again() {
    using galaxy::render::core::RestoreThreads;
    Gate gate;
    std::thread low([&gate] { gate.call(); });
    gate.wait_inside();
    const HANDLE thread = static_cast<HANDLE>(low.native_handle());
    (void)SetThreadPriority(thread, THREAD_PRIORITY_LOWEST);
    const auto reaches = [thread](int priority, bool frames, std::chrono::milliseconds time) {
        for (const auto began = Clock::now(); since(began) < time;) {
            if (frames) {
                RestoreThreads::frame_done();
            }
            if (GetThreadPriority(thread) == priority) {
                return true;
            }
            std::this_thread::sleep_for(2ms);
        }
        return false;
    };
    RestoreThreads restore;
    (void)restore.end();
    bool ok = expect(!reaches(RestoreThreads::kLifted, true, 500ms), "no thread of ours is lifted while frames end");
    ok &= expect(reaches(RestoreThreads::kLifted, false, 2000ms), "a frame that does not end lifts it");
    ok &= expect(reaches(THREAD_PRIORITY_LOWEST, true, 2000ms), "and the next frame lets it sink");
    gate.open.store(true);
    low.join();
    return ok;
}

DWORD WINAPI wait_as_a_driver(void* done) { return WaitForSingleObject(static_cast<HANDLE>(done), INFINITE); }

// The driver's own low threads (here: those that begin in this program) keep the normal priority for a while after a restore,
// as it still ends and begins some; then they have their own back. A second restore meanwhile still knows which that was.
bool a_drivers_thread_is_low_again_only_later() {
    using galaxy::render::core::RestoreThreads;
    using galaxy::render::core::ThreadLifter;
    const HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    const HANDLE thread = CreateThread(nullptr, 0u, wait_as_a_driver, done, 0u, nullptr);
    (void)SetThreadPriority(thread, THREAD_PRIORITY_IDLE);
    const HMODULE self = GetModuleHandleW(nullptr);
    bool ok = true;
    for (int restore = 0; restore < 2; ++restore) {
        RestoreThreads lifted(self);
        std::this_thread::sleep_for(50ms);
        ok &= expect(GetThreadPriority(thread) == RestoreThreads::kLifted, "a driver's thread is lifted");
        (void)lifted.end();
        RestoreThreads::frame_done();
        ok &= expect(GetThreadPriority(thread) == THREAD_PRIORITY_NORMAL, "and stays at the normal priority after the end");
    }
    (void)SetThreadPriority(thread, THREAD_PRIORITY_LOWEST);  // as a thread begun now would be
    for (const auto began = Clock::now(); since(began) < 200ms;) {
        RestoreThreads::frame_done();
        std::this_thread::sleep_for(2ms);
    }
    ok &= expect(GetThreadPriority(thread) == THREAD_PRIORITY_NORMAL, "one lowered after the end is raised too");
    const auto began = Clock::now();
    while (GetThreadPriority(thread) == THREAD_PRIORITY_NORMAL && since(began) < ThreadLifter::kAfter + 5000ms) {
        RestoreThreads::frame_done();
        std::this_thread::sleep_for(10ms);
    }
    ok &= expect(GetThreadPriority(thread) == THREAD_PRIORITY_LOWEST, "and has its own priority back later");
    SetEvent(done);
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    CloseHandle(done);
    return ok;
}
#endif

}  // namespace

int main() {
    bool ok = true;
#if defined(_WIN32)
    ok &= a_lift_waits_for_no_loader_lock();  // first: once a lift has been, its thread has begun whenever that was
#endif
    ok &= a_held_worker_is_left() & a_quick_call_is_waited_for() & a_worker_at_its_own_work_is_never_left() &
                    a_worker_that_sinks_again_is_raised_again() & a_lock_held_by_a_sunken_worker_comes_back() &
                    no_call_begins_after_a_stop() & every_worker_is_accounted_for();
#if defined(_WIN32)
    ok &= a_low_thread_is_lifted_for_a_restore();
    ok &= a_stuck_frame_lifts_again();
    ok &= a_drivers_thread_is_low_again_only_later();
#endif
    std::puts(ok ? "pipeline crew tests passed" : "pipeline crew tests FAILED");
    return ok ? 0 : 1;
}
