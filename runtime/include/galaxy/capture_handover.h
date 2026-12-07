// SPDX-License-Identifier: GPL-3.0-only
// A capture device one opener holds at a time (luma_capture.cpp's camera on Linux: V4L2 refuses a second open while the first
// streams, and SDL3's PipeWire camera the same). A close only marks its item: the item's thread lets the device go at its next
// look (SDL_CloseCamera), some milliseconds later. A mod that closed its camera and opened it again in the next frame (another
// size) had its new thread open the device before the old one let go, and got ENDED with LUMA_E_ABSENT, "no camera", on a
// machine with one (M-012, the Linux laptop's USB2.0 FHD UVC WebCam: every second open of a close-and-open loop). The new
// thread waits first for the holders that were closed and still hold it, never for one that is still open (another mod's,
// whose device is busy: its own open answers ABSENT at once), and no longer than a bound, or than its own item stays open.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <vector>

namespace galaxy::capture {

class DeviceHandover {
public:
    // The device is held by `who` from its successful open; `stopped` is its item's stop (set when it is closed).
    void hold(const void* who, const std::atomic<bool>* stopped) {
        const std::lock_guard<std::mutex> lock(lock_);
        holders_.push_back({who, stopped});
    }

    // After `who` closed the device (SDL_CloseCamera returned).
    void let_go(const void* who) {
        {
            const std::lock_guard<std::mutex> lock(lock_);
            holders_.erase(std::remove_if(holders_.begin(), holders_.end(), [who](const Holder& h) { return h.who == who; }),
                           holders_.end());
        }
        changed_.notify_all();
    }

    // A holder was closed and has not let go yet.
    [[nodiscard]] bool closing() const {
        const std::lock_guard<std::mutex> lock(lock_);
        return closing_locked();
    }

    // Waits until no closed holder holds the device: true then; false at `until`, or when `mine` is set (the waiter's own
    // item closed meanwhile), whichever comes first. Looks again every `step` (a close sets an item's stop without telling).
    bool wait_for_closing(const std::atomic<bool>& mine, std::chrono::steady_clock::time_point until,
                          std::chrono::milliseconds step = std::chrono::milliseconds(5)) {
        std::unique_lock<std::mutex> lock(lock_);
        for (;;) {
            if (!closing_locked()) return true;
            if (mine.load(std::memory_order_acquire)) return false;
            const auto now = std::chrono::steady_clock::now();
            if (now >= until) return false;
            changed_.wait_until(lock, std::min(until, now + step));
        }
    }

private:
    struct Holder {
        const void* who;
        const std::atomic<bool>* stopped;
    };

    [[nodiscard]] bool closing_locked() const {
        return std::any_of(holders_.begin(), holders_.end(),
                           [](const Holder& h) { return h.stopped != nullptr && h.stopped->load(std::memory_order_acquire); });
    }

    mutable std::mutex lock_;
    std::condition_variable changed_;
    std::vector<Holder> holders_;
};

}  // namespace galaxy::capture
