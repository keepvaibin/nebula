// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// One thread for the slow parts of a reload while the game runs (mod_plugins.cpp): the checks of a mod's code and luma.json,
// and the mods' cook. Its jobs run one after another in the order given, so an older cook never ends after a newer one. The
// thread starts with the first job and waits between them.
#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

namespace galaxy::mods {

class Worker {
public:
    Worker() = default;
    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;
    // Ends after the job under way; the jobs behind it are dropped.
    ~Worker() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            ending_ = true;
        }
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

    // `job` run after the ones before it. False, and nothing run: the system gave no thread or no memory. A job that throws
    // ends there; it says itself what its asker waits for.
    [[nodiscard]] bool post(std::function<void()> job) noexcept {
        try {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
            jobs_.push_back(std::move(job));
        } catch (...) {
            return false;
        }
        wake_.notify_one();
        return true;
    }

private:
    void run() noexcept {
        std::unique_lock<std::mutex> lock(mutex_);
        for (;;) {
            wake_.wait(lock, [this] { return ending_ || !jobs_.empty(); });
            if (ending_) return;
            {
                const std::function<void()> job = std::move(jobs_.front());
                jobs_.pop_front();
                lock.unlock();
                try {
                    job();
                } catch (...) {
                }
            }
            lock.lock();
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::function<void()>> jobs_;
    bool ending_ = false;
    std::thread thread_;
};

}  // namespace galaxy::mods
