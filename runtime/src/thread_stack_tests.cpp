// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Another thread's place in the code (galaxy/thread_stack.h): a thread in a loop and one in a wait are both found, both go
// on afterwards, the signal's handler is put back, and one that was there before is still called.
#include <cstdio>
#include <cstdlib>

#if defined(_WIN32)

int main() {
    std::puts("thread_stack_tests: Windows writes a dump of every thread instead");
    return 0;
}

#else

#include "galaxy/thread_stack.h"

#include <condition_variable>
#include <mutex>

// The thread sanitizer runs a signal's handler from its own code, after the interrupted place, so a place found is the
// sanitizer's and never the loop's.
#if defined(__SANITIZE_THREAD__)
#define NEBULA_THREAD_SANITIZER 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define NEBULA_THREAD_SANITIZER 1
#endif
#endif
#ifndef NEBULA_THREAD_SANITIZER
#define NEBULA_THREAD_SANITIZER 0
#endif

namespace {

std::atomic<bool> g_stop{false};
std::atomic<unsigned> g_turns{0};
std::atomic<unsigned> g_before{0};

void require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "FAILED: %s\n", message);
    std::exit(1);
}

__attribute__((noinline)) void loop_for_ever() {
    while (!g_stop.load(std::memory_order_relaxed)) g_turns.fetch_add(1, std::memory_order_relaxed);
}

void handler_before(int, siginfo_t*, void*) { g_before.fetch_add(1); }

bool in_loop(const std::vector<std::uintptr_t>& places) {
    const auto begin = reinterpret_cast<std::uintptr_t>(&loop_for_ever);
    for (const std::uintptr_t place : places) {  // an unoptimised build calls the atomics
        if (place >= begin && place < begin + 512) return true;
    }
    return false;
}

}  // namespace

int main() {
    using namespace std::chrono_literals;
    struct sigaction before = {};
    before.sa_sigaction = handler_before;
    before.sa_flags = SA_SIGINFO;
    sigemptyset(&before.sa_mask);
    require(sigaction(SIGURG, &before, nullptr) == 0, "a handler of the test's own");

    std::thread game([] { loop_for_ever(); });
    while (g_turns.load() == 0) std::this_thread::yield();
    for (int n = 0; n < 50; ++n) {
        const std::vector<std::uintptr_t> places = galaxy::thread_places(game.native_handle(), 5s);
        require(NEBULA_THREAD_SANITIZER != 0 || in_loop(places), "a thread in a loop is found in the loop");
        if (n == 0) {
            const std::string text = galaxy::places_text(places);
            std::printf("in the loop: %s\n", text.c_str());
            require(text.find("+0x") != std::string::npos, "the text names the file and the place in it");
#if defined(__aarch64__)
            require(places.size() >= 3, "the callers of the loop are found by the frame records");
#endif
        }
    }
    require(g_before.load() == 50, "the handler that was there before is called each time");
    const unsigned turns = g_turns.load();
    for (int n = 0; n < 5000 && g_turns.load() == turns; ++n) std::this_thread::sleep_for(1ms);
    require(g_turns.load() != turns, "the thread goes on");
    g_stop = true;
    game.join();

    std::mutex lock;
    std::condition_variable wake;
    bool ready = false, woken = false;
    std::thread waiter([&] {
        std::unique_lock<std::mutex> held(lock);
        ready = true;
        wake.wait(held, [&] { return woken; });
    });
    for (bool is_ready = false; !is_ready;) {
        std::lock_guard<std::mutex> held(lock);
        is_ready = ready;
    }
    require(!galaxy::thread_places(waiter.native_handle(), 5s).empty(), "a thread in a wait answers");
    {
        std::lock_guard<std::mutex> held(lock);
        woken = true;
    }
    wake.notify_all();
    waiter.join();

    struct sigaction after = {};
    sigaction(SIGURG, nullptr, &after);
    require(after.sa_sigaction == handler_before, "the handler that was there before is back");
    std::puts("thread_stack_tests: ok");
    return 0;
}

#endif
