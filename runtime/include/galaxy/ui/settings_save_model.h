// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace galaxy::ui {

// The host owns persistence and thread naming; the model owns retry and scheduling. Its one thread writes the
// settings and, once watch() starts it, looks at the files for changes made outside the game between saves: no other
// thread (the render thread among them) touches the settings files, and two writes never overlap (P-306). The thread
// is the model's: stop() (or the destructor) ends it and joins it.
class SettingsSaveModel {
public:
    using Writer = bool (*)();
    using Notify = void (*)();
    SettingsSaveModel(Writer runtime, Writer render, Notify failed, Notify started = nullptr)
        : runtime_(runtime), render_(render), failed_(failed), started_(started) {}
    ~SettingsSaveModel() { stop(); }
    SettingsSaveModel(const SettingsSaveModel&) = delete;
    SettingsSaveModel& operator=(const SettingsSaveModel&) = delete;

    std::atomic<bool> dirty{false};
    std::atomic<bool> error{false};
    // One write of both files: the model's thread's (a caller with no thread of the model's, a test, may make it).
    bool write();
    // A save asked of the model's thread; never waits on the disk. False when the thread could not be started.
    bool queue();
    bool pending();
    enum class SaveNow { Saved, Failed, Late };
    // A save asked of the model's thread and waited for, at most `limit`: Late when it still runs then (it finishes on
    // that thread; nothing is written beside it). Once stopped, or when no thread can be started, written here.
    SaveNow save_now(std::chrono::milliseconds limit = std::chrono::seconds(5));
    // `look` runs on the model's thread every `period` while no save is asked for or running (never during one).
    // Once; later calls do nothing.
    void watch(Notify look, std::chrono::milliseconds period);
    // The thread ends after the save it is making or was asked for, and is joined. The model writes on the caller's
    // thread after this.
    void stop() noexcept;

private:
    void run();
    bool start_worker_locked();
    Writer runtime_;
    Writer render_;
    Notify failed_;
    Notify started_;
    Notify look_ = nullptr;  // under mutex_
    std::chrono::milliseconds look_every_{0};
    std::mutex mutex_;
    std::condition_variable changed_;
    std::thread worker_;          // under mutex_
    bool stop_ = false;           // under mutex_
    bool requested_ = false;      // under mutex_
    bool running_ = false;        // under mutex_
    std::uint64_t asked_ = 0u;    // under mutex_: the saves asked for
    std::uint64_t done_ = 0u;     // under mutex_: the last asked for that a write has covered
};

}  // namespace galaxy::ui
