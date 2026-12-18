// The sound output's pacing (audio_device.h), kept apart from the devices so its rules are tested on their own: the
// clock that pulls the game's sound when no device does, the fill a Windows stream keeps ahead of its device, and the
// pulling of a device's request in pieces no larger than a buffer made before it.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace galaxy::host {

// The rate the game's sound is made at for a device that runs at `device`: its own, when the mixer takes it (8 to 192 kHz);
// else a whole division of it (192 kHz for 384, 176.4 for 352.8) or 48 kHz, which the system converts.
[[nodiscard]] constexpr std::uint32_t stream_rate(std::uint32_t device) noexcept {
    if (device < 8000u) {
        return 48000u;
    }
    while (device > 192000u) {
        device /= 2u;
    }
    return device;
}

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
// A wake later than one and a half periods, or a render longer than three quarters of one, raises it a step (up to its
// most). An under-run (a wake that finds the device holding nothing) shows the fill it happened at was too small: the
// floor rises above it, so the level that was needed is kept. AU3: the floor comes down a step after each kFloorQuietNs
// with no trouble (no under-run, late wake or slow render), so one hitch costs its latency for minutes, not for the rest
// of the session. A raise past the floor comes down a step after kQuietNs with no trouble.
//
// GH/84, 89, 93: the start, the most and the step are times as well as periods (kStartNs, kMostNs, kStepNs), whichever is
// more. A low-latency stream opens at the engine's least period, 128 frames (2.7 ms) on many drivers, and four periods
// of that, the most there was, are 10.7 ms: a slow machine's stage entry, or a game thread held behind other windows,
// that made one sound frame late by more starved the device at every such frame, its sound falling to silence and
// fading in again (GainRamp) 100 times a second, and the buffer was never made larger (eight periods fit in it). Now such
// a stream may fill 40 ms as a 10 ms one may, and asks for the larger buffer when that is more than it holds. With 10 ms
// periods nothing changes: two, at most four, a period a step.
//
// The fill is always whole periods, never a part of one: a low-latency stream's buffer is often not a whole number of
// periods (1056 frames for 480-frame periods), and a fill counted down from it in periods once reached 96 frames, a
// fifth of what each wake drains, so the device starved for as long as the session ran (80 game sound blocks a second
// instead of 400). When the periods wanted are more than the buffer holds, wants_bigger_buffer() asks the device to
// open the endpoint again with a larger buffer; a new endpoint forgets the last one's floor (forget()). The floor is
// kept as a time, so a stream opened again at another period keeps the same cover.
class FillPolicy {
public:
    static constexpr std::uint32_t kStartPeriods = 2u;
    static constexpr std::uint32_t kMostPeriods = 4u;
    static constexpr std::int64_t kStartNs = 10'000'000;   // 10 ms
    static constexpr std::int64_t kMostNs = 40'000'000;    // 40 ms
    static constexpr std::int64_t kStepNs = 5'000'000;     // 5 ms
    static constexpr std::int64_t kQuietNs = 120'000'000'000;  // two minutes
    static constexpr std::int64_t kFloorQuietNs = 600'000'000'000;  // ten minutes

    enum class Change : std::uint8_t { None, Raised, Lowered };

    // A stream opened (again): `period` and `buffer` in frames at `rate`; the floor of an earlier stream stays.
    void open(std::uint32_t period, std::uint32_t buffer, std::uint32_t rate) noexcept {
        period_ = std::max(period, 1u);
        buffer_ = std::max(buffer, period_);
        period_ns_ = std::max<std::int64_t>(static_cast<std::int64_t>(period_) * 1'000'000'000 / std::max(rate, 1u), 1);
        periods_ = floor_periods();
        started_ = false;
    }

    // The stream started at `now_ns` (its first fill written).
    void started(std::int64_t now_ns) noexcept {
        started_ = true;
        last_wake_ns_ = now_ns;
        last_trouble_ns_ = now_ns;
        floor_quiet_since_ns_ = now_ns;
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
            floor_ns_ = std::max(floor_ns_, static_cast<std::int64_t>(std::min(periods_ + step(), most_periods())) * period_ns_);
        }
        if (padding == 0u || late) {
            return raise(now_ns);
        }
        if (floor_periods() > start_periods() && now_ns - floor_quiet_since_ns_ > kFloorQuietNs) {
            floor_ns_ = static_cast<std::int64_t>(std::max(floor_periods() - step(), start_periods())) * period_ns_;
            floor_quiet_since_ns_ = now_ns;
        }
        if (periods_ > floor_periods() && now_ns - last_trouble_ns_ > kQuietNs) {
            periods_ = std::max(periods_ - std::min(step(), periods_), floor_periods());
            last_trouble_ns_ = now_ns;
            return Change::Lowered;
        }
        return Change::None;
    }

    // A render from `from_ns` to `to_ns`.
    [[nodiscard]] Change rendered(std::int64_t from_ns, std::int64_t to_ns) noexcept {
        return to_ns - from_ns > period_ns_ * 3 / 4 ? raise(to_ns) : Change::None;
    }

    // Another endpoint: the last one's floor says nothing about it. The under-runs counted stay (the session's report).
    void forget() noexcept {
        floor_ns_ = 0;
        periods_ = start_periods();
    }

    // The whole periods the buffer holds (at least one).
    [[nodiscard]] std::uint32_t capacity() const noexcept { return std::max(buffer_ / period_, 1u); }
    // More periods wanted than the buffer holds: the stream should be opened again with a larger buffer.
    [[nodiscard]] bool wants_bigger_buffer() const noexcept { return periods_ > capacity(); }
    // The frames to keep written: whole periods, as many as are wanted and the buffer holds.
    [[nodiscard]] std::uint32_t fill() const noexcept { return std::min(periods_, capacity()) * period_; }
    [[nodiscard]] std::uint32_t periods() const noexcept { return periods_; }
    [[nodiscard]] std::uint32_t floor_periods() const noexcept {
        return std::clamp(periods_for(floor_ns_), start_periods(), most_periods());
    }
    // The first fill, the most and a step, in periods of this stream.
    [[nodiscard]] std::uint32_t start_periods() const noexcept { return std::max(kStartPeriods, periods_for(kStartNs)); }
    [[nodiscard]] std::uint32_t most_periods() const noexcept { return std::max(kMostPeriods, periods_for(kMostNs)); }
    [[nodiscard]] std::uint32_t step() const noexcept { return std::max(1u, periods_for(kStepNs)); }
    [[nodiscard]] std::uint64_t underruns() const noexcept { return underruns_; }

private:
    // The whole periods that cover `ns` (rounded up; a period's own rounding of a microsecond or two not counted).
    [[nodiscard]] std::uint32_t periods_for(std::int64_t ns) const noexcept {
        if (ns <= 0) return 0u;
        const std::int64_t slack = 2'000;  // 2 us: 10 ms is one 480-frame period at 48 kHz, not two
        return static_cast<std::uint32_t>(std::min<std::int64_t>((ns - slack + period_ns_ - 1) / period_ns_, 1u << 16u));
    }

    Change raise(std::int64_t now_ns) noexcept {
        last_trouble_ns_ = now_ns;
        floor_quiet_since_ns_ = now_ns;
        const std::uint32_t raised = std::min(std::max(periods_ + step(), floor_periods()), most_periods());
        if (raised == periods_) {
            return Change::None;
        }
        periods_ = raised;
        return Change::Raised;
    }

    std::uint32_t period_ = 1u;
    std::uint32_t buffer_ = 1u;
    std::int64_t period_ns_ = 10'000'000;
    std::uint32_t periods_ = kStartPeriods;
    std::int64_t floor_ns_ = 0;  // the cover an under-run showed was needed (0: the start)
    bool started_ = false;
    std::int64_t last_wake_ns_ = 0;
    std::int64_t last_trouble_ns_ = 0;
    std::int64_t floor_quiet_since_ns_ = 0;  // the floor's last trouble, or its last step down
    std::uint64_t underruns_ = 0u;
};

// A gain that moves in a straight line over `length` frames instead of a step: the sound starting again after silence
// (the stream's start, an under-run, a pause ending) and the sound stopping for a pause, with no click either way.
class GainRamp {
public:
    // The frames a whole move takes: 5 ms at `rate`, at least one.
    void set_rate(std::uint32_t rate) noexcept { step_ = 1.0f / static_cast<float>(std::max(rate / 200u, 1u)); }
    // The next frames written start from nothing and rise to full.
    void from_silence() noexcept {
        gain_ = 0.0f;
        target_ = 1.0f;
    }
    // Towards full (`on`) or nothing.
    void toward(bool on) noexcept { target_ = on ? 1.0f : 0.0f; }
    // Down to nothing: what is written now would be heard as silence.
    [[nodiscard]] bool silent() const noexcept { return gain_ == 0.0f && target_ == 0.0f; }
    [[nodiscard]] float gain() const noexcept { return gain_; }

    // `frames` interleaved frames of `channels` channels scaled in place; nothing touched at full gain.
    void apply(float* samples, std::uint32_t frames, std::uint32_t channels) noexcept {
        for (std::uint32_t i = 0; i < frames; ++i) {
            if (gain_ == target_) {
                if (gain_ == 1.0f) {
                    return;
                }
                if (gain_ == 0.0f) {
                    std::fill(samples + static_cast<std::size_t>(i) * channels,
                              samples + static_cast<std::size_t>(frames) * channels, 0.0f);
                    return;
                }
            }
            gain_ = gain_ < target_ ? std::min(gain_ + step_, target_) : std::max(gain_ - step_, target_);
            for (std::uint32_t c = 0; c < channels; ++c) {
                samples[static_cast<std::size_t>(i) * channels + c] *= gain_;
            }
        }
    }

private:
    float gain_ = 1.0f;
    float target_ = 1.0f;
    float step_ = 1.0f / 240.0f;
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
