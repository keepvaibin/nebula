// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstdint>
#include <limits>
#include <mutex>

namespace galaxy::input {
struct RawMouseMotion {
    std::int64_t x = 0, y = 0;
    bool moved = false;
};

// A pointing device that reports where it is, not how far it moved (Remote Desktop, Parsec in absolute mode, a virtual
// machine, a pen tablet: Windows' MOUSE_MOVE_ABSOLUTE, 0 to 65535 across the desktop). Its motion is the difference of
// its successive positions in desktop pixels, so one sensitivity turns the look as far as a mouse's counts would (P-076).
class AbsoluteMouseTracker {
public:
    // The position `x`, `y` (0 to 65535 across a desktop `width` x `height` pixels): the motion since the last one, none
    // for the first after a clear.
    RawMouseMotion step(std::int32_t x, std::int32_t y, std::int32_t width, std::int32_t height) noexcept {
        const std::int64_t px = pixel(x, width);
        const std::int64_t py = pixel(y, height);
        RawMouseMotion motion{};
        if (known_) motion = {px - x_, py - y_, px != x_ || py != y_};
        known_ = true;
        x_ = px;
        y_ = py;
        return motion;
    }
    void clear() noexcept { known_ = false; }

private:
    static constexpr std::int64_t pixel(std::int32_t normalized, std::int32_t size) noexcept {
        const std::int64_t clamped = normalized < 0 ? 0 : normalized > 65535 ? 65535 : normalized;
        return (clamped * (size > 1 ? size - 1 : 0) + 32767) / 65535;
    }
    bool known_ = false;
    std::int64_t x_ = 0, y_ = 0;
};

// Relative device motion is activity, never an absolute pointer position.
class RawMouseAccumulator {
public:
    void relative(std::int32_t x, std::int32_t y) noexcept {
        const std::lock_guard lock(mutex_);
        motion_.x = add(motion_.x, x);
        motion_.y = add(motion_.y, y);
        motion_.moved = motion_.moved || x != 0 || y != 0;
    }
    RawMouseMotion sample() noexcept {
        const std::lock_guard lock(mutex_);
        const auto result = motion_;
        motion_ = {};
        return result;
    }
    void clear() noexcept { (void)sample(); }
    static constexpr std::int64_t add(std::int64_t a, std::int32_t b) noexcept {
        if (b > 0 && a > std::numeric_limits<std::int64_t>::max() - b)
            return std::numeric_limits<std::int64_t>::max();
        if (b < 0 && a < std::numeric_limits<std::int64_t>::min() - b)
            return std::numeric_limits<std::int64_t>::min();
        return a + b;
    }
private:
    std::mutex mutex_;
    RawMouseMotion motion_{};
};
}  // namespace galaxy::input
