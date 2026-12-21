// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The threads that make one device's pipelines, as a stop needs to know them (Pipelines::shutdown).
//
// A creation in the driver cannot be cut short. With the device lost and the CPU busy one took 3 to 6 s to come back, and
// the restore waited for it (DUO1/F-003). So a worker says when it is inside such a call. A stop waits for every worker
// that is not, and a moment for those that are; then it goes on without them. A worker left so finds out when its call
// returns, and from there touches nothing but its crew: what it was working for is gone or belongs to the next device.
// Each device has a crew of its own, shared by its threads, so an old one's never counts for a new one.
//
// Only a back end that hands the lost device itself to those threads (Vulkan: Context::retire_with) marks its calls. The
// others never do, and their stops wait for every worker as before.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace galaxy::render::core {

// Thrown out of a build whose worker was left behind, up to the worker's loop, which ends. Never seen by a caller's thread.
struct PipelineWorkerLeft {};

// `mutex`, for a thread that waits for workers of the lowest priority: one taken off its processor while it holds the lock
// keeps it until somebody raises it, so `raise` is called again and again until the lock is free.
template <typename Raise>
[[nodiscard]] std::unique_lock<std::mutex> lock_raising(std::mutex& mutex, Raise&& raise) {
    std::unique_lock<std::mutex> lock(mutex, std::try_to_lock);
    while (!lock.owns_lock()) {
        raise();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        (void)lock.try_lock();
    }
    return lock;
}

class PipelineCrew {
public:
    explicit PipelineCrew(std::size_t workers) : at_(workers, At::Working) {}
    PipelineCrew(const PipelineCrew&) = delete;
    PipelineCrew& operator=(const PipelineCrew&) = delete;

    // Before a driver call. False: the crew is being stopped, the call is not to be made.
    [[nodiscard]] bool enter(std::size_t worker) {
        const std::lock_guard<std::mutex> lock(lock_);
        if (stopping_) {
            return false;
        }
        at_[worker] = At::Driver;
        return true;
    }
    // After it, with what it made (a handle's bits, 0 for nothing). False: the stop went on without this worker, and the crew
    // keeps what it made for whoever ends the device (strays).
    [[nodiscard]] bool leave(std::size_t worker, std::uint64_t made) {
        const std::lock_guard<std::mutex> lock(lock_);
        if (at_[worker] == At::Left) {
            if (made != 0u) {
                strays_.push_back(made);
            }
            return false;
        }
        at_[worker] = At::Working;
        return true;
    }
    // The worker's last word: no stop waits for it any more.
    void ended(std::size_t worker) {
        const std::lock_guard<std::mutex> lock(lock_);
        if (at_[worker] != At::Left) {
            at_[worker] = At::Ended;
        }
    }
    // No driver call begins from here on. Waits for every worker outside the driver, however long, and at most `patience`
    // for those inside. The workers left behind, by index; none when all have ended.
    // `raise` is called at once and again and again while a worker is waited for, outside the crew's lock: it puts the
    // workers above the busy threads. Once is not enough: a worker that had read "no stop yet" and lowers itself after
    // that is taken off its processor at the same moment, and nothing but the stop can bring it back soon.
    template <typename Raise>
    [[nodiscard]] std::vector<std::size_t> stop(std::chrono::milliseconds patience, Raise&& raise) {
        const auto until = std::chrono::steady_clock::now() + patience;
        const auto none = [this](At what) {
            for (const At at : at_) {
                if (at == what) {
                    return false;
                }
            }
            return true;
        };
        raise();
        std::unique_lock<std::mutex> lock = lock_raising(lock_, raise);
        stopping_ = true;
        const auto wait = [&](const auto& done) {
            while (!done()) {
                lock.unlock();
                std::this_thread::sleep_for(kRaiseEvery);
                raise();
                lock = lock_raising(lock_, raise);
            }
        };
        wait([&] { return (none(At::Working) && none(At::Driver)) || std::chrono::steady_clock::now() >= until; });
        // One that came out of the driver meanwhile works again, to its end: it is waited for.
        wait([&] { return none(At::Working); });
        std::vector<std::size_t> left;
        for (std::size_t worker = 0u; worker < at_.size(); ++worker) {
            if (at_[worker] == At::Driver) {
                at_[worker] = At::Left;
                left.push_back(worker);
            }
        }
        return left;
    }

    [[nodiscard]] std::vector<std::size_t> stop(std::chrono::milliseconds patience) {
        return stop(patience, [] {});
    }

    // What the workers left behind made after all. Asked once they have ended (their threads joined).
    [[nodiscard]] const std::vector<std::uint64_t>& strays() const noexcept { return strays_; }

private:
    static constexpr std::chrono::milliseconds kRaiseEvery{2};
    enum class At : unsigned char { Working, Driver, Left, Ended };
    std::mutex lock_;
    std::vector<At> at_;
    std::vector<std::uint64_t> strays_;
    bool stopping_ = false;
};

// The calling thread's place in its crew; null on any thread that is no worker (a draw's, a load's), whose calls a stop
// never finds running: the restore is the render thread's own, between two pictures.
struct PipelineSeat {
    PipelineCrew* crew = nullptr;
    std::size_t worker = 0u;
};
[[nodiscard]] PipelineSeat& pipeline_seat() noexcept;  // pipelines.cpp, the thread's own

}  // namespace galaxy::render::core
