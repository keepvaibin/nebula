// The sound output of a platform whose system can refuse one (no device, or one that goes while the system changes over):
// while there is none the host's clock pulls the sound, so the game's music and timing go on, and the output is tried again
// until it opens. The Windows device does the same in its own thread (audio_device_wasapi.cpp).
#pragma once

#include "galaxy/audio_device.h"
#include "galaxy/lost_streams.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

namespace galaxy::host {

class KeptOutput {
public:
    struct Output {
        // Opens the system's output, ready but silent; nothing the sound is being made with now may change. False: none.
        std::function<bool()> prepare;
        // The clock has stopped: the prepared output plays (or waits, `paused`). False: it did not start.
        std::function<bool(bool paused)> begin;
        // The clock is about to pull: the front pair.
        std::function<void()> rest;
    };
    using Clock = std::function<std::unique_ptr<AudioDevice>(std::uint32_t rate)>;

    explicit KeptOutput(Output output, Clock clock = &open_null_audio_device, std::chrono::milliseconds again = std::chrono::seconds(1))
        : output_(std::move(output)), make_clock_(std::move(clock)), again_(again) {}
    ~KeptOutput() { stop(); }
    KeptOutput(const KeptOutput&) = delete;
    KeptOutput& operator=(const KeptOutput&) = delete;

    // True when the output plays from the start.
    bool start(std::uint32_t rate, AudioDevice::Render render) {
        const std::lock_guard<std::mutex> lock(mutex_);
        rate_ = rate;
        render_ = std::move(render);
        started_ = true;
        if (!open()) {
            keep_time();
        }
        return playing_;
    }

    // The output went, or did not open again (never from its own render call, nor with a lock its calls above take).
    void lost() {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (started_ && !stopping_) {
            playing_ = false;
            keep_time();
        }
    }

    // An output that plays but is no good: `close` ends it, with no try beside it, and the clock pulls until the output opens
    // again, `after` from now at the earliest (never from its own render call, nor with a lock its calls above take).
    void renew(const std::function<void()>& close, std::chrono::milliseconds after) {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (started_ && !stopping_) {
            close();
            playing_ = false;
            now_ = false;
            next_ = after;
            keep_time();
        }
    }

    // Something changed in the system: a lost output is tried now, or, tried too often already (OpenPace), after `again` or the
    // renewal's own pause.
    void try_now() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            now_ = true;
        }
        wake_.notify_one();
    }

    // While paused nothing pulls and nothing is tried.
    void set_paused(bool paused) {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            paused_ = paused;
            if (clock_ != nullptr) {
                clock_->set_paused(paused);
            }
        }
        wake_.notify_one();
    }

    [[nodiscard]] bool playing() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return playing_;
    }

    // No render call of the clock's and no try is under way or comes after this. The output is its owner's to close.
    void stop() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_one();
        if (thread_.joinable()) {
            thread_.join();
        }
        clock_.reset();
    }

private:
    [[nodiscard]] static std::int64_t now_ms() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    bool open() {
        pace_.opened(now_ms());
        if (!output_.prepare()) {
            return false;
        }
        const bool kept = clock_ != nullptr;
        clock_.reset();  // its last render call has ended
        playing_ = output_.begin(paused_);
        if (!playing_ && kept) {
            keep_time();
        }
        return playing_;
    }

    void keep_time() {
        if (clock_ == nullptr) {
            output_.rest();
            clock_ = make_clock_(rate_);
            clock_->set_paused(paused_);
            clock_->start(render_);
        }
        if (!thread_.joinable()) {
            thread_ = std::thread([this] { try_again(); });
        }
        wake_.notify_one();
    }

    void try_again() {
        std::unique_lock<std::mutex> lock(mutex_);
        while (!stopping_) {
            if (playing_ || paused_) {
                now_ = false;
                wake_.wait(lock);
                continue;
            }
            const std::chrono::milliseconds pause = std::exchange(next_, again_);
            (void)wake_.wait_for(lock, pace_.hurried(now_ms()) ? std::max(pause, again_) : pause, [this] {
                return stopping_ || playing_ || paused_ || (now_ && !pace_.hurried(now_ms()));
            });
            if (!stopping_ && !playing_ && !paused_) {
                now_ = false;
                (void)open();
            }
        }
    }

    const Output output_;
    const Clock make_clock_;
    const std::chrono::milliseconds again_;
    std::mutex mutex_;  // everything below, but the thread, which start() and lost() make
    std::condition_variable wake_;
    std::thread thread_;
    std::unique_ptr<AudioDevice> clock_;
    AudioDevice::Render render_;
    std::uint32_t rate_ = 0u;
    std::chrono::milliseconds next_{again_};  // before the next try
    OpenPace pace_;
    bool started_ = false;
    bool playing_ = false;
    bool paused_ = false;
    bool stopping_ = false;
    bool now_ = false;
};

}  // namespace galaxy::host
