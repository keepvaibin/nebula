// The sound output's pacing (audio_device.h), kept apart from the devices so its rules are tested on their own: the
// clock that pulls the game's sound when no device does, the fill a Windows stream keeps ahead of its device, and the
// pulling of a device's request in pieces no larger than a buffer made before it.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace galaxy::host {

// No device: the frames a clock owes at `rate` since it started, whole frames with nothing lost to rounding (44.1 kHz
// at 200 steps a second is 220.5 frames a step). More than kMostBehindNs behind (a debugger, a stopped process) it starts
// over from that moment rather than catching up in a burst.
class PullClock {
public:
    static constexpr std::int64_t kSecondNs = 1'000'000'000;
    static constexpr std::int64_t kMostBehindNs = 100'000'000;

    void start(std::int64_t now_ns, std::uint32_t rate) noexcept {
        origin_ns_ = now_ns;
        rate_ = rate;
        made_ = 0u;
    }

    // The most one take() gives: kMostBehindNs of frames.
    [[nodiscard]] static std::uint32_t most_frames(std::uint32_t rate) noexcept {
        return static_cast<std::uint32_t>(static_cast<std::int64_t>(rate) * kMostBehindNs / kSecondNs);
    }

    // The frames due at `now_ns` not given before.
    [[nodiscard]] std::uint32_t take(std::int64_t now_ns) noexcept {
        if (now_ns <= origin_ns_) {
            return 0u;
        }
        // Whole seconds made move the origin on, so the product below stays small however long the game runs.
        while (made_ >= rate_ && rate_ != 0u) {
            origin_ns_ += kSecondNs;
            made_ -= rate_;
        }
        const std::int64_t elapsed = now_ns - origin_ns_;
        if (elapsed > kSecondNs + kMostBehindNs) {
            start(now_ns, rate_);
            return 0u;
        }
        const auto due = static_cast<std::uint64_t>(elapsed * static_cast<std::int64_t>(rate_) / kSecondNs);
        if (due <= made_) {
            return 0u;
        }
        if (due - made_ > most_frames(rate_)) {
            start(now_ns, rate_);
            return 0u;
        }
        const auto frames = static_cast<std::uint32_t>(due - made_);
        made_ = due;
        return frames;
    }

private:
    std::int64_t origin_ns_ = 0;
    std::uint32_t rate_ = 0u;
    std::uint64_t made_ = 0u;  // frames given since origin_ns_
};

// A Windows stream's fill: the frames kept written ahead of the device, in engine periods. The game's whole sound frame
// is made inside the device's wake, so the fill must cover the slowest frame, not the average: it starts at two periods.
// A wake later than one and a half periods, or a render longer than three quarters of one, raises it a period (up to
// kMostPeriods). An under-run (a wake that finds the device holding nothing) shows the fill it happened at was too
// small: the floor rises above it and stays for the session, so a level once needed is never left again. A raise past
// the floor comes down a period after kQuietNs with no trouble.
class FillPolicy {
public:
    static constexpr std::uint32_t kStartPeriods = 2u;
    static constexpr std::uint32_t kMostPeriods = 4u;
    static constexpr std::int64_t kQuietNs = 120'000'000'000;  // two minutes

    enum class Change : std::uint8_t { None, Raised, Lowered };

    // A stream opened (again): `period` and `buffer` in frames at `rate`; the floor of an earlier stream stays.
    void open(std::uint32_t period, std::uint32_t buffer, std::uint32_t rate) noexcept {
        period_ = std::max(period, 1u);
        buffer_ = std::max(buffer, period_);
        period_ns_ = static_cast<std::int64_t>(period_) * 1'000'000'000 / std::max(rate, 1u);
        periods_ = std::max(periods_floor_, kStartPeriods);
        started_ = false;
    }

    // The stream started at `now_ns` (its first fill written).
    void started(std::int64_t now_ns) noexcept {
        started_ = true;
        last_wake_ns_ = now_ns;
        last_trouble_ns_ = now_ns;
    }

    // A wake at `now_ns`, the device still holding `padding` frames.
    [[nodiscard]] Change wake(std::int64_t now_ns, std::uint32_t padding) noexcept {
        if (!started_) {
            started(now_ns);
        }
        const bool late = now_ns - last_wake_ns_ > period_ns_ * 3 / 2;
        last_wake_ns_ = now_ns;
        if (padding == 0u) {
            ++underruns_;
            periods_floor_ = std::min(std::max(periods_floor_, periods_ + 1u), kMostPeriods);
        }
        if (padding == 0u || late) {
            return raise(now_ns);
        }
        if (periods_ > std::max(periods_floor_, kStartPeriods) && now_ns - last_trouble_ns_ > kQuietNs) {
            --periods_;
            last_trouble_ns_ = now_ns;
            return Change::Lowered;
        }
        return Change::None;
    }

    // A render from `from_ns` to `to_ns`.
    [[nodiscard]] Change rendered(std::int64_t from_ns, std::int64_t to_ns) noexcept {
        return to_ns - from_ns > period_ns_ * 3 / 4 ? raise(to_ns) : Change::None;
    }

    // The frames to keep written: whole periods, at most the buffer.
    [[nodiscard]] std::uint32_t fill() const noexcept { return std::min(periods_ * period_, buffer_); }
    [[nodiscard]] std::uint32_t periods() const noexcept { return periods_; }
    [[nodiscard]] std::uint32_t floor_periods() const noexcept { return std::max(periods_floor_, kStartPeriods); }
    [[nodiscard]] std::uint64_t underruns() const noexcept { return underruns_; }

private:
    Change raise(std::int64_t now_ns) noexcept {
        last_trouble_ns_ = now_ns;
        const std::uint32_t raised = std::min(std::max(periods_ + 1u, periods_floor_), kMostPeriods);
        if (raised == periods_) {
            return Change::None;
        }
        periods_ = raised;
        return Change::Raised;
    }

    std::uint32_t period_ = 1u;
    std::uint32_t buffer_ = 1u;
    std::int64_t period_ns_ = 1;
    std::uint32_t periods_ = kStartPeriods;
    std::uint32_t periods_floor_ = kStartPeriods;
    bool started_ = false;
    std::int64_t last_wake_ns_ = 0;
    std::int64_t last_trouble_ns_ = 0;
    std::uint64_t underruns_ = 0u;
};

// A device's request for `frames` frames of `channels` channels, made by `render` in pieces of at most `room` frames
// into `scratch` (made before, `room` x `channels` floats), each handed to `put` as it is made: the device's thread
// allocates nothing however much it asks for. `before` runs ahead of each piece (the device's queue as of that piece).
template <class Before, class Render, class Put>
void pull_in_pieces(std::uint32_t frames, std::uint32_t channels, float* scratch, std::uint32_t room, Before&& before,
                    Render&& render, Put&& put) {
    while (frames != 0u && room != 0u) {
        const std::uint32_t piece = std::min(frames, room);
        before();
        render(scratch, piece);
        put(scratch, static_cast<std::size_t>(piece) * channels);
        frames -= piece;
    }
}

}  // namespace galaxy::host
