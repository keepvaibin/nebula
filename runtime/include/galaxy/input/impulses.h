// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Inputs that happen at a moment and have no release of their own: a notch of the mouse wheel and a shake of the mouse
// or pen. Each becomes a short hold, so the game's 60 reads a second see a press and then a release. The window's thread
// leaves what it saw here; the controls' read takes it (controls::LiveControlsEngine).
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <span>

namespace galaxy::input {

// How long a notch or a shake is held: three of the game's steps. It starts at the read that takes it, so that read sees
// it however late it comes.
inline constexpr std::uint64_t kImpulseHoldUs = 50'000u;

// The wheel's turn in 120ths of a notch (Windows' WHEEL_DELTA), positive away from the player, as whole notches. A
// high-resolution wheel's and a touchpad's parts of a notch add up; a turn the other way, or half a second's rest, drops
// the part left over.
class WheelNotches {
public:
    static constexpr std::int32_t kNotch = 120;
    static constexpr std::uint64_t kRestUs = 500'000u;
    // 1 a notch or more away from the player, -1 toward, 0 none yet.
    int add(std::int32_t delta, std::uint64_t now_us) noexcept {
        if (delta == 0) return 0;
        if ((delta > 0) != (part_ > 0) || now_us - at_us_ > kRestUs) part_ = 0;
        at_us_ = now_us;
        const std::int64_t sum = std::int64_t{part_} + delta;
        part_ = static_cast<std::int32_t>(sum % kNotch);
        return sum >= kNotch ? 1 : sum <= -kNotch ? -1 : 0;
    }
    void reset() noexcept { part_ = 0; }

private:
    std::int32_t part_ = 0;
    std::uint64_t at_us_ = 0;
};

// A hold started or lengthened at a read.
class ImpulseHold {
public:
    void press(std::uint64_t now_us) noexcept { until_us_ = now_us + kImpulseHoldUs; }
    [[nodiscard]] bool held(std::uint64_t now_us) const noexcept { return now_us < until_us_; }
    void release() noexcept { until_us_ = 0; }

private:
    std::uint64_t until_us_ = 0;
};

// One place the mouse or pen was, as parts of the window's height (the same distance across and down).
struct PointerMove {
    std::uint64_t time_us = 0;
    float x = 0.0f;
    float y = 0.0f;
};

// MOUSE SHAKE (SchemeTuning::mouse_shake): 0 off, 1 low (a wide, fast shake), 2 medium, 3 high (a small, gentle one).
inline constexpr std::uint8_t kMouseShakeSteps = 4;

// A shake is a short quick stroke and then a short quick stroke back. The moves are read every 8 ms on a straight line
// between the places given, so a 125 Hz mouse, an 8000 Hz mouse and a pen give the same answer. A stroke runs until the
// pointer comes back along it or stops. It counts when it is straight, long enough, quick enough and short in time, so a
// sweep across the picture, a circle and slow aiming do not. A shake held on gives one spin: the next needs a rest.
class ShakeDetector {
public:
    static constexpr std::uint64_t kStepUs = 8'000u;
    static constexpr std::uint64_t kGapUs = 70'000u;          // no move this long: the pointer stood still
    static constexpr std::uint64_t kOutUs = 250'000u;         // the longest first stroke
    static constexpr std::uint64_t kBackUs = 160'000u;        // the stroke back covers its travel within this
    static constexpr std::uint64_t kCooldownUs = 350'000u;    // after a shake
    static constexpr float kTurnBack = 0.01f;                 // come back this far along a stroke: it has ended
    static constexpr float kStill = 0.008f;
    static constexpr float kStraight = 1.25f;                 // path over chord at most (a half circle is 1.57)
    static constexpr float kOpposite = -0.5f;                 // the two strokes' directions, at least 120 degrees apart

    // True when this move completes a shake.
    bool add(const PointerMove& move, std::uint8_t level) noexcept {
        if (level == 0u || level >= kMouseShakeSteps) {
            reset();
            return false;
        }
        if (!started_ || move.time_us < last_.time_us || move.time_us - last_.time_us > kGapUs) {
            restart(move);
            return false;
        }
        bool shaken = false;
        while (next_us_ <= move.time_us) {
            const float t = move.time_us == last_.time_us
                ? 1.0f : static_cast<float>(next_us_ - last_.time_us) / static_cast<float>(move.time_us - last_.time_us);
            shaken = step({next_us_, last_.x + (move.x - last_.x) * t, last_.y + (move.y - last_.y) * t}, level) || shaken;
            next_us_ += kStepUs;
        }
        last_ = move;
        return shaken;
    }
    void reset() noexcept {
        started_ = false;
        previous_ = {};
    }

private:
    struct Stroke {
        float x = 0.0f, y = 0.0f;  // origin to farthest point
        float chord = 0.0f, path = 0.0f;
        std::uint64_t took_us = 0;
    };
    struct Level {
        float travel;  // parts of the window's height
        float speed;   // window heights a second
    };
    static bool stroke_counts(const Stroke& s, std::uint64_t longest_us, const Level& level) noexcept {
        return s.chord >= level.travel && s.took_us != 0u && s.took_us <= longest_us && s.path <= s.chord * kStraight &&
               s.chord >= level.speed * static_cast<float>(s.took_us) * 1e-6f;
    }
    void restart(const PointerMove& at) noexcept {
        started_ = true;
        last_ = at;
        next_us_ = at.time_us + kStepUs;
        previous_ = {};
        begin(at);
    }
    void begin(const PointerMove& at) noexcept {
        origin_ = far_ = point_ = at;
        path_ = far_path_ = 0.0f;
    }
    Stroke stroke() const noexcept {
        const float x = far_.x - origin_.x, y = far_.y - origin_.y;
        return {x, y, std::hypot(x, y), far_path_, far_.time_us - origin_.time_us};
    }
    bool step(const PointerMove& p, std::uint8_t strength) noexcept {
        static constexpr Level kLevels[kMouseShakeSteps] = {{0.0f, 0.0f}, {0.10f, 1.6f}, {0.065f, 1.0f}, {0.04f, 0.6f}};
        const Level level = kLevels[strength];
        path_ += std::hypot(p.x - point_.x, p.y - point_.y);
        point_ = p;
        const float out = std::hypot(p.x - origin_.x, p.y - origin_.y);
        const float chord = std::hypot(far_.x - origin_.x, far_.y - origin_.y);
        if (out > chord) {
            far_ = p;
            far_path_ = path_;
            // Still at rest: the stroke begins where the pointer last stood.
            if (out < kStill && p.time_us - origin_.time_us > kGapUs) begin(p);
        } else if (chord >= kStill &&
                   ((far_.x - p.x) * (far_.x - origin_.x) + (far_.y - p.y) * (far_.y - origin_.y)) / chord > kTurnBack) {
            previous_ = stroke();
            const PointerMove turn = far_;
            const float back_path = path_ - far_path_;
            origin_ = turn;
            far_ = p;
            path_ = far_path_ = back_path;
        } else if (p.time_us - far_.time_us > kGapUs) {
            previous_ = {};  // stopped: what comes next is not the way back
            begin(p);
        }
        const Stroke now = stroke();
        if (!stroke_counts(previous_, kOutUs, level) || !stroke_counts(now, kBackUs, level) ||
            now.x * previous_.x + now.y * previous_.y >= kOpposite * now.chord * previous_.chord) {
            return false;
        }
        previous_ = {};  // this way back counts once
        const bool fires = p.time_us >= quiet_until_us_;
        quiet_until_us_ = p.time_us + kCooldownUs;
        return fires;
    }

    bool started_ = false;
    PointerMove last_{}, origin_{}, far_{}, point_{};
    float path_ = 0.0f, far_path_ = 0.0f;
    std::uint64_t next_us_ = 0, quiet_until_us_ = 0;
    Stroke previous_{};
};

// The mouse's and pen's moves since the controls last took them, one kept for each 4 ms; the oldest go first when nobody
// takes them. The window's thread adds, the controls' read takes.
class PointerTrail {
public:
    static constexpr std::size_t kCapacity = 256;
    static constexpr std::uint64_t kBucketUs = 4'000u;
    void add(const PointerMove& move) noexcept {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (count_ != 0u && move.time_us - bucket_us_ < kBucketUs) {
            at(count_ - 1u) = move;
            return;
        }
        bucket_us_ = move.time_us;
        if (count_ == kCapacity) {
            first_ = (first_ + 1u) % kCapacity;
            --count_;
        }
        ++count_;
        at(count_ - 1u) = move;
    }
    // The moves in order, into `out`; how many.
    std::size_t take(std::span<PointerMove> out) noexcept {
        const std::lock_guard<std::mutex> lock(mutex_);
        const std::size_t n = std::min(count_, out.size());
        for (std::size_t i = 0; i < n; ++i) out[i] = at(count_ - n + i);
        count_ = first_ = 0u;
        return n;
    }

private:
    PointerMove& at(std::size_t i) noexcept { return moves_[(first_ + i) % kCapacity]; }
    std::mutex mutex_;
    std::array<PointerMove, kCapacity> moves_{};
    std::size_t first_ = 0, count_ = 0;
    std::uint64_t bucket_us_ = 0;
};

// The window's: the wheel's turn a binding may take (not what the settings menu took) and the pointer's moves.
inline std::atomic<std::int32_t> g_binding_wheel{0};
inline PointerTrail g_pointer_trail;

// A move at `x`, `y` in the window's pixels (its height `height`) at `time_us`, on any one clock of the host's.
inline void add_pointer_move(float x, float y, int height, std::uint64_t time_us) noexcept {
    if (height <= 1) return;
    g_pointer_trail.add({time_us, x / static_cast<float>(height), y / static_cast<float>(height)});
}
// The same now, for a window whose messages are read as they come.
inline void add_pointer_move(float x, float y, int height) noexcept {
    const auto now = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch());
    add_pointer_move(x, y, height, static_cast<std::uint64_t>(now.count()));
}

}  // namespace galaxy::input
