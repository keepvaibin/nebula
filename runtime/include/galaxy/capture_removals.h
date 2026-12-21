// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The devices the system has taken away (luma_capture.cpp, the Linux SDL backend): SDL3 keeps an unplugged camera that is
// still open in SDL_GetCameras and makes blank frames for it until it is closed (its "zombie"), so the camera's thread cannot
// see the unplug in the list; SDL_EVENT_CAMERA_DEVICE_REMOVED, seen by an event watch on the thread that pumps SDL's events,
// is marked here and the camera's thread ends with LUMA_E_IO (docs/modding/reference/services/capture.md) at its next look.
// An id is SDL's instance id: a camera plugged in again has a new one.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace galaxy::capture {

class RemovedDevices {
public:
    void mark(std::uint32_t id) {
        if (id == 0u) return;
        const std::lock_guard<std::mutex> lock(lock_);
        if (std::find(ids_.begin(), ids_.end(), id) != ids_.end()) return;
        if (ids_.size() >= kKept) ids_.erase(ids_.begin());  // the oldest: long closed
        ids_.push_back(id);
        marks_.fetch_add(1u, std::memory_order_release);
    }

    // Whether the device was taken away; a thread looks once a frame, and without a lock while nothing was marked.
    [[nodiscard]] bool removed(std::uint32_t id) const {
        if (marks_.load(std::memory_order_acquire) == 0u) return false;
        const std::lock_guard<std::mutex> lock(lock_);
        return std::find(ids_.begin(), ids_.end(), id) != ids_.end();
    }

private:
    static constexpr std::size_t kKept = 64;
    mutable std::mutex lock_;
    std::vector<std::uint32_t> ids_;
    std::atomic<std::uint32_t> marks_{0};
};

}  // namespace galaxy::capture
