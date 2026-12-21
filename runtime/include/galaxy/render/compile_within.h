// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A mod's program compiled within a time (M-152, M-162): no compiler takes a time limit or can be stopped from outside,
// so the compile runs on a thread of its own and the caller waits at most kModCompileSeconds. A compile not done by
// then refuses the program; its thread ends on its own and its result is dropped. The loops' turns are counted before
// any compile (cook/shader_loops.rs), so a compile the limit stops is a compiler's fault, not a program's loop.
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace galaxy::render {

inline constexpr int kModCompileSeconds = 30;

// `compile()` gives the stage's bytes (empty on a failure, with the compiler's words in `problem`); copied into the
// thread, with everything it captures.
template <class Compile>
std::vector<std::uint8_t> compile_within(Compile compile, std::string& problem,
                                         std::chrono::seconds limit = std::chrono::seconds(kModCompileSeconds)) {
    struct Shared {
        std::mutex mutex;
        std::condition_variable done_signal;
        bool done = false;
        std::vector<std::uint8_t> bytes;
        std::string problem;
    };
    const auto shared = std::make_shared<Shared>();
    std::thread([shared, compile = std::move(compile)]() mutable {
        std::string words;
        std::vector<std::uint8_t> bytes = compile(words);
        const std::lock_guard<std::mutex> lock(shared->mutex);
        shared->bytes = std::move(bytes);
        shared->problem = std::move(words);
        shared->done = true;
        shared->done_signal.notify_all();
    }).detach();
    std::unique_lock<std::mutex> lock(shared->mutex);
    if (!shared->done_signal.wait_for(lock, limit, [&] { return shared->done; })) {
        problem = "the compiler took more than " + std::to_string(limit.count()) + " seconds";
        return {};
    }
    problem = std::move(shared->problem);
    return std::move(shared->bytes);
}

}  // namespace galaxy::render
