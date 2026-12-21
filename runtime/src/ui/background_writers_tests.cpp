// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// galaxy/ui/background_writers.h: the game's end waits for a save import's or a mod import's write still running, at most
// its limit, and goes on once it ended (INST-05: the writer was a detached thread nothing waited for).
#include "galaxy/ui/background_writers.h"

#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <thread>

namespace {

int failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++failures;
    }
}

}  // namespace

int main() {
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    galaxy::ui::BackgroundWriters writers;
    expect(writers.finish(0ms), "nothing running: the end goes on at once");

    {
        // A write of 150 ms: the end waits for it, and no longer.
        bool written = false;
        auto run = writers.begin();
        std::thread writer([run, &written] {
            std::this_thread::sleep_for(150ms);
            written = true;
            run->end();
        });
        run.reset();
        const auto before = Clock::now();
        const bool ended = writers.finish(5000ms);
        const auto took = Clock::now() - before;
        expect(ended && written, "the end waits until the write is done");
        expect(took >= 100ms && took < 4000ms, "it waits for the write, not its whole limit");
        writer.join();
    }
    {
        // A write longer than the limit: the end goes on, said, and the writer still counts until it ends.
        auto run = writers.begin();
        std::thread writer([run] {
            std::this_thread::sleep_for(400ms);
            run->end();
        });
        run.reset();
        expect(!writers.finish(50ms), "a write past the limit: the end goes on, false");
        expect(writers.running() == 1u, "the writer still counts");
        expect(writers.finish(5000ms), "once it ends, nothing runs");
        writer.join();
    }
    {
        // A writer that throws: its run ends with its last copy.
        auto run = writers.begin();
        std::thread writer([run]() mutable {
            try {
                throw std::runtime_error("disk full");
            } catch (...) {
            }
            run.reset();
        });
        run.reset();
        writer.join();
        expect(writers.finish(0ms) && writers.running() == 0u, "a run ends when its last copy goes");
    }
    {
        auto run = writers.begin();
        run->end();
        run->end();
        expect(writers.running() == 0u, "end() twice counts once");
    }
    if (failures == 0) std::printf("background writers: all passed\n");
    return failures == 0 ? 0 : 1;
}
