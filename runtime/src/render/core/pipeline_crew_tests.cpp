// SPDX-License-Identifier: GPL-3.0-only
// pipeline_crew.h: a stop goes on without a worker the driver holds, and only then. The "driver" here is a gate a test opens.
#include "pipeline_crew.h"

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

}  // namespace

int main() {
    const bool ok = a_held_worker_is_left() & a_quick_call_is_waited_for() & a_worker_at_its_own_work_is_never_left() &
                    a_worker_that_sinks_again_is_raised_again() &
                    no_call_begins_after_a_stop() & every_worker_is_accounted_for();
    std::puts(ok ? "pipeline crew tests passed" : "pipeline crew tests FAILED");
    return ok ? 0 : 1;
}
