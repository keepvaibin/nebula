// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Writers started off the game thread (the settings menu's save import, save export and mod import) counted while they
// write, so the game's end and its restart wait for them, with a limit, and a quit right after an import never cuts its
// write midway (INST-05). begin() is called on the starting thread, before the writer's thread exists; the run it gives
// ends at end() or when its last copy goes (the thread's end, an exception).

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>

namespace galaxy::ui {

class BackgroundWriters {
public:
    class Run {
    public:
        explicit Run(BackgroundWriters& owner) : owner_(owner) {
            const std::lock_guard<std::mutex> lock(owner_.mutex_);
            ++owner_.running_;
        }
        Run(const Run&) = delete;
        Run& operator=(const Run&) = delete;
        ~Run() { end(); }
        // The writer's files are written (before it asks for a restart, which waits for it).
        void end() noexcept {
            {
                const std::lock_guard<std::mutex> lock(owner_.mutex_);
                if (ended_) return;
                ended_ = true;
                --owner_.running_;
            }
            owner_.done_.notify_all();
        }

    private:
        BackgroundWriters& owner_;
        bool ended_ = false;  // under owner_.mutex_
    };

    [[nodiscard]] std::shared_ptr<Run> begin() { return std::make_shared<Run>(*this); }

    // Waits until no writer runs, at most `limit`; false when one still runs then.
    [[nodiscard]] bool finish(std::chrono::milliseconds limit) {
        std::unique_lock<std::mutex> lock(mutex_);
        return done_.wait_for(lock, limit, [this] { return running_ == 0u; });
    }

    [[nodiscard]] unsigned running() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return running_;
    }

private:
    std::mutex mutex_;
    std::condition_variable done_;
    unsigned running_ = 0u;  // under mutex_
};

}  // namespace galaxy::ui
