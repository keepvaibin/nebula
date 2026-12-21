// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/ui/settings_save_model.h"

namespace galaxy::ui {

bool SettingsSaveModel::write() {
    if (!dirty.exchange(false, std::memory_order_acq_rel)) return true;
    bool runtime_saved = false;
    bool render_saved = false;
    try { runtime_saved = runtime_(); } catch (...) {}
    try { render_saved = render_(); } catch (...) {}
    if (!runtime_saved || !render_saved) {
        dirty.store(true, std::memory_order_release);
        if (!error.exchange(true, std::memory_order_acq_rel) && failed_) failed_();
        return false;
    }
    error.store(false, std::memory_order_release);
    return true;
}

// Holds mutex_. False once stopped, or when no thread can be made.
bool SettingsSaveModel::start_worker_locked() {
    if (worker_.joinable()) return true;
    if (stop_) return false;
    try {
        worker_ = std::thread([this] { run(); });
    } catch (...) {
        return false;
    }
    return true;
}

bool SettingsSaveModel::queue() {
    if (!dirty.load(std::memory_order_acquire)) return true;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (!start_worker_locked()) return false;
        requested_ = true;
        ++asked_;
    }
    changed_.notify_all();
    return true;
}

void SettingsSaveModel::watch(Notify look, std::chrono::milliseconds period) {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (look_ != nullptr || look == nullptr) return;
        look_ = look;
        look_every_ = period;
        if (!start_worker_locked()) return;
    }
    changed_.notify_all();
}

void SettingsSaveModel::run() {
    if (started_) started_();
    auto next_look = std::chrono::steady_clock::now();
    for (;;) {
        Notify look = nullptr;
        std::uint64_t taking = 0u;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (look_ == nullptr) {
                changed_.wait(lock, [this] { return requested_ || stop_ || look_ != nullptr; });
            } else {
                changed_.wait_until(lock, next_look, [this] { return requested_ || stop_; });
            }
            if (requested_) {
                requested_ = false;
                running_ = true;
                taking = asked_;
            } else if (stop_) {
                return;
            } else if (look_ != nullptr && std::chrono::steady_clock::now() >= next_look) {
                look = look_;
                next_look = std::chrono::steady_clock::now() + look_every_;
            }
        }
        if (look != nullptr) {
            try { look(); } catch (...) {}
            continue;
        }
        if (taking == 0u) continue;
        (void)write();
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            running_ = false;
            done_ = taking;
        }
        changed_.notify_all();
    }
}

bool SettingsSaveModel::pending() {
    const std::lock_guard<std::mutex> lock(mutex_);
    return requested_ || running_;
}

SettingsSaveModel::SaveNow SettingsSaveModel::save_now(std::chrono::milliseconds limit) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (dirty.load(std::memory_order_acquire)) {
        if (!start_worker_locked()) {
            // No thread of the model's (stopped, or none could be made): nothing else writes.
            lock.unlock();
            return write() ? SaveNow::Saved : SaveNow::Failed;
        }
        requested_ = true;
        ++asked_;
        changed_.notify_all();
    } else if (!requested_ && !running_) {
        return error.load(std::memory_order_acquire) ? SaveNow::Failed : SaveNow::Saved;
    }
    const std::uint64_t ticket = asked_;
    if (!changed_.wait_for(lock, limit, [&] { return done_ >= ticket; })) return SaveNow::Late;
    return error.load(std::memory_order_acquire) ? SaveNow::Failed : SaveNow::Saved;
}

void SettingsSaveModel::stop() noexcept {
    std::thread worker;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
        worker = std::move(worker_);
    }
    changed_.notify_all();
    if (worker.joinable() && worker.get_id() != std::this_thread::get_id()) worker.join();
}

}  // namespace galaxy::ui
