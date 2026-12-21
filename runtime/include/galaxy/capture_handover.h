// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A capture device one opener holds at a time (luma_capture.cpp's camera on Linux: V4L2 refuses a second open while the first
// streams, and SDL3's PipeWire camera the same). A close only marks its item: the item's thread lets the device go at its next
// look (SDL_CloseCamera), some milliseconds later. A mod that closed its camera and opened it again in the next frame (another
// size) had its new thread open the device before the old one let go, and got ENDED with LUMA_E_ABSENT, "no camera", on a
// machine with one (M-012, the Linux laptop's USB2.0 FHD UVC WebCam: every second open of a close-and-open loop). The new
// thread waits first for the holders that were closed and still hold it, never for one that is still open (another mod's,
// whose device is busy: its own open answers ABSENT at once), and no longer than a bound, or than its own item stays open.
// The wait and the claim are one step under the lock, before the device is opened: a thread still inside its open when its
// item is closed is a closed holder already, so the next one waits for it (with a claim only after the open, the next found
// nobody, opened beside it and was refused; Check's Windows runner caught it in the close-and-open test).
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
    // The device is held by `who` from its successful open; `stopped` is its item's stop (set when it is closed). For an open
    // made without a claim (claim's bound passed); a claim holds already.
    void hold(const void* who, const std::atomic<bool>* stopped) {
        const std::lock_guard<std::mutex> lock(lock_);
        holders_.push_back({who, stopped});
    }

    // After `who` closed the device (SDL_CloseCamera returned), or its open failed after a claim.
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

    // Waits until no closed holder holds the device, then holds it for `who` in the same step: true then (let_go ends it,
    // whether the open that follows works or not). False, holding nothing: when `stop` (the claimer's own item's) is set,
    // before or during the wait, or at `until`, whichever comes first. Looks again every `step` (a close sets an item's stop
    // without telling).
    bool claim(const void* who, const std::atomic<bool>& stop, std::chrono::steady_clock::time_point until,
               std::chrono::milliseconds step = std::chrono::milliseconds(5)) {
        std::unique_lock<std::mutex> lock(lock_);
        for (;;) {
            if (stop.load(std::memory_order_acquire)) return false;
            if (!closing_locked()) {
                holders_.push_back({who, &stop});
                return true;
            }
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
