// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The GPU time of each frame that drew the scene, kept for the pacing window it falls in ([pace] gpu_* fields): with it a
// window's misses read apart, a picture late because the GPU's frame ran past the refresh from one the system held
// (pacing.h missed_system counts both: it judges by the present call's time alone). FrameGpuTime::add (render thread, all
// four renderers) adds; the pacing recorder takes the window's at each [pace] line. Bounded: past kMost frames in a
// window the rest are counted in the most only (a 10 s window at 240 pictures a second is 2400).
#include <algorithm>
#include <cstddef>
#include <mutex>
#include <utility>
#include <vector>

namespace galaxy::gpu_window {

inline constexpr std::size_t kMost = 4096u;

struct Store {
    std::mutex lock;
    std::vector<float> ms;
    float most = 0.0f;
};
inline Store& store() noexcept {
    static Store s;
    return s;
}

inline void add(double gpu_ms) noexcept {
    if (!(gpu_ms > 0.0) || !(gpu_ms < 1.0e6)) return;
    Store& s = store();
    const std::lock_guard held(s.lock);
    if (s.ms.size() < kMost) {
        try {
            s.ms.push_back(static_cast<float>(gpu_ms));
        } catch (...) {
        }
    }
    s.most = std::max(s.most, static_cast<float>(gpu_ms));
}

struct Taken {
    std::vector<float> ms;  // the window's frames, up to kMost
    float most = 0.0f;      // the longest, of every frame
};
inline Taken take() noexcept {
    Store& s = store();
    const std::lock_guard held(s.lock);
    Taken out;
    out.ms.swap(s.ms);
    out.most = std::exchange(s.most, 0.0f);
    return out;
}

}  // namespace galaxy::gpu_window
