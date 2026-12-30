// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A mod's program compiled within a time (M-152, M-162): no compiler takes a time limit or can be stopped from outside,
// so the compile runs on a thread of its own and the caller waits at most `limit`. A compile not done by then refuses
// the program; its thread ends on its own and writes only into what it shares with no one else by then. The loops' turns
// are counted before any compile (cook/shader_loops.rs), so a compile the limit stops is a compiler's fault or a device
// too slow, not a program's loop.
#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <pthread.h>
#endif
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace galaxy::render {

// Phones and tablets: cores of unlike speed, heat, and little memory for each.
#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IPHONE)
inline constexpr bool kModCompilePhone = true;
#else
inline constexpr bool kModCompilePhone = false;
#endif
inline constexpr int kModCompileSeconds = kModCompilePhone ? 90 : 30;
// The compile thread's stack where the system lets it be chosen (POSIX). A thread's own default is 1 MB with Android's
// C library and 512 KB on Apple's, and the front end recurses with the depth of an expression.
inline constexpr std::size_t kModCompileStack = std::size_t{8} << 20u;
// What one compile is allowed for when the workers are counted by the memory that is free.
inline constexpr std::uint64_t kModCompileMemory = std::uint64_t{384} << 20u;

// How many programs are compiled side by side: one a processor, four at most on a phone, and no more than the free memory
// holds (`available` 0: not known). Never 0.
[[nodiscard]] constexpr unsigned mod_compile_workers(unsigned cores, std::uint64_t available, bool phone) noexcept {
    unsigned workers = phone ? std::min(cores, 4u) : cores;
    if (available != 0u) {
        workers = static_cast<unsigned>(std::min<std::uint64_t>(workers, available / kModCompileMemory));
    }
    return workers != 0u ? workers : 1u;
}

// `run` on a detached thread of `stack` bytes (POSIX; elsewhere the program's own). False: no thread could be started.
template <class Run>
[[nodiscard]] bool start_compile_thread(Run run, [[maybe_unused]] std::size_t stack = kModCompileStack) {
#if defined(_WIN32)
    try {
        std::thread(std::move(run)).detach();
    } catch (const std::exception&) {
        return false;
    }
    return true;
#else
    auto boxed = std::make_unique<Run>(std::move(run));
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) != 0) {
        return false;
    }
    pthread_t thread{};
    const bool started = pthread_attr_setstacksize(&attributes, stack) == 0 &&
                         pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED) == 0 &&
                         pthread_create(
                             &thread, &attributes,
                             [](void* given) -> void* {
                                 const std::unique_ptr<Run> owned(static_cast<Run*>(given));
                                 (*owned)();
                                 return nullptr;
                             },
                             boxed.get()) == 0;
    pthread_attr_destroy(&attributes);
    if (started) {
        (void)boxed.release();  // the thread's now
    }
    return started;
#endif
}

// `compile()` gives the stage's bytes (empty on a failure, with the compiler's words in `problem`); copied into the
// thread, with everything it captures. `timed_out`, when given, says whether the limit stopped it.
template <class Compile>
std::vector<std::uint8_t> compile_within(Compile compile, std::string& problem,
                                         std::chrono::seconds limit = std::chrono::seconds(kModCompileSeconds),
                                         bool* timed_out = nullptr) {
    struct Shared {
        std::mutex mutex;
        std::condition_variable done_signal;
        bool done = false;
        std::vector<std::uint8_t> bytes;
        std::string problem;
    };
    if (timed_out != nullptr) {
        *timed_out = false;
    }
    const auto shared = std::make_shared<Shared>();
    const bool started = start_compile_thread([shared, compile = std::move(compile)]() mutable {
        std::string words;
        std::vector<std::uint8_t> bytes;
        try {
            bytes = compile(words);
        } catch (const std::exception& failure) {  // out of memory above all: the program is refused, the game goes on
            bytes.clear();
            words = std::string("the compiler failed: ") + failure.what();
        }
        const std::lock_guard<std::mutex> lock(shared->mutex);
        shared->bytes = std::move(bytes);
        shared->problem = std::move(words);
        shared->done = true;
        shared->done_signal.notify_all();
    });
    if (!started) {
        problem = "no thread could be started for the compiler";
        return {};
    }
    std::unique_lock<std::mutex> lock(shared->mutex);
    if (!shared->done_signal.wait_for(lock, limit, [&] { return shared->done; })) {
        problem = "the compiler took more than " + std::to_string(limit.count()) + " seconds";
        if (timed_out != nullptr) {
            *timed_out = true;
        }
        return {};
    }
    problem = std::move(shared->problem);
    return std::move(shared->bytes);
}

}  // namespace galaxy::render
