// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Ray tracing turned on in play (F-025). The first traced frame made everything the later ones find made: the structures of
// every mesh (73 to 95 ms), the stage's water (23 to 66 ms), the tracer's images (14 to 75 ms). The picture stood still for it.
// RtWarming spreads that work over the frames before, under the raster's complete picture: so many milliseconds a frame, then
// the tracer draws from one frame's start. It owns the order, the time and the restarts; the work is the caller's (RtWarmWork:
// RtWalk's), so the rules are tested without a device (rt_warming_tests.cpp).
//
// A warming belongs to one key (the device, the stage, the size, the parts). Another key starts it over: the work finds what it
// may keep. It ends by finishing, by cancel() (the setting off, the device lost), or after kRtWarmFramesMost frames.
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>

namespace galaxy::render::core {

using RtWarmClock = std::chrono::steady_clock;

// What is made ahead, in this order: what the later steps need first (the water's programs before its stage).
enum class RtWarmStep : std::uint8_t { Programs, Images, Denoiser, Water, Structures, Count };
enum class RtWarmResult : std::uint8_t {
    More,     // some was made, some is left
    Done,     // nothing is left
    Refused,  // it cannot be made: the first traced frame tries it again and says why
};

// Until when a step may work. Each call makes one thing at least, so a frame without spare time still gets on.
struct RtWarmUntil {
    RtWarmClock::time_point at{};
    RtWarmClock::time_point (*now)() = [] { return RtWarmClock::now(); };
    [[nodiscard]] bool over() const { return now() >= at; }
};

// What one warming is for.
struct RtWarmKey {
    std::uint64_t device = 0u;  // the device's generation
    std::uint64_t stage = 0u;   // the stage's water (rt_fluid_stage.h)
    std::uint32_t width = 0u, height = 0u;
    std::uint32_t parts = 0u;  // the parts the settings ask for
    bool guides = false;       // an outside denoiser's guides
    friend bool operator==(const RtWarmKey&, const RtWarmKey&) = default;
};

class RtWarmWork {
public:
    virtual RtWarmResult warm(RtWarmStep step, const RtWarmUntil& until) = 0;

protected:
    ~RtWarmWork() = default;
};

inline constexpr double kRtWarmMsCeiling = 4.0;  // no frame gives more (F-025)
inline constexpr double kRtWarmMsBegun = 0.5;  // a frame that has spent more begins no other step
inline constexpr double kRtWarmMsMost = 2.0;   // a frame's share at most: what was begun within it is finished, up to 1.8 ms past it
inline constexpr double kRtWarmMsLeast = 0.5;  // and at least, where the frame has no time to spare
inline constexpr std::uint32_t kRtWarmFramesMost = 900u;

// A frame's share: what its interval leaves beside the work it already does, half of it kept back for a longer frame.
[[nodiscard]] constexpr double rt_warm_share(double interval_ms, double work_ms) noexcept {
    return std::clamp((interval_ms - work_ms) * 0.5, kRtWarmMsLeast, kRtWarmMsMost);
}

class RtWarming {
public:
    enum class State : std::uint8_t { Off, Running, Finished };

    void begin() noexcept {
        *this = RtWarming{};
        state_ = State::Running;
    }
    void cancel() noexcept { *this = RtWarming{}; }

    [[nodiscard]] State state() const noexcept { return state_; }
    [[nodiscard]] bool running() const noexcept { return state_ == State::Running; }
    [[nodiscard]] std::uint32_t frames() const noexcept { return frames_; }
    [[nodiscard]] std::uint32_t restarts() const noexcept { return restarts_; }
    [[nodiscard]] bool gave_up() const noexcept { return gave_up_; }  // finished by kRtWarmFramesMost, work left
    [[nodiscard]] double longest_ms() const noexcept { return longest_ms_; }
    [[nodiscard]] RtWarmStep longest_step() const noexcept { return longest_step_; }  // what took the most of that frame
    [[nodiscard]] double total_ms() const noexcept { return total_ms_; }
    [[nodiscard]] double step_ms(RtWarmStep step) const noexcept { return step_ms_[static_cast<std::size_t>(step)]; }

    // One frame's share of the work. True from the frame that ends a round in which every step, asked in order, had nothing left at
    // its first asking: the tracer draws from the next. A round that made anything is followed by another: a mesh placed since is
    // work again. A round may take several frames (one without spare time asks one step).
    bool frame(const RtWarmKey& key, double share_ms, RtWarmWork& work, RtWarmClock::time_point (*now)() = [] { return RtWarmClock::now(); }) {
        if (state_ != State::Running) {
            return state_ == State::Finished;
        }
        if (key_known_ && !(key == key_)) {
            ++restarts_;
            step_ = 0u;
            clean_ = false;
        }
        key_ = key;
        key_known_ = true;
        ++frames_;
        const auto from = now();
        const RtWarmUntil until{from + std::chrono::duration_cast<RtWarmClock::duration>(std::chrono::duration<double, std::milli>(share_ms)), now};
        clean_ = clean_ || step_ == 0u;
        bool left = false;
        double most = 0.0;
        RtWarmStep most_step = RtWarmStep::Programs;
        while (step_ < kSteps) {
            const auto step_from = now();
            const RtWarmResult result = work.warm(static_cast<RtWarmStep>(step_), until);
            const double took = std::chrono::duration<double, std::milli>(now() - step_from).count();
            step_ms_[step_] += took;
            if (took > most) {
                most = took;
                most_step = static_cast<RtWarmStep>(step_);
            }
            if (result == RtWarmResult::More) {
                clean_ = false;
                left = true;
                break;
            }
            ++step_;
            // The next step begins with most of the share or in the next frame: the one thing it makes whatever the time, a ring of
            // up to 3 ms, begun at the share's end went on to 5.4.
            const double used = std::chrono::duration<double, std::milli>(now() - from).count();
            if (step_ < kSteps && (until.over() || used > kRtWarmMsBegun)) {
                left = true;
                break;
            }
        }
        const double spent = std::chrono::duration<double, std::milli>(now() - from).count();
        if (spent > longest_ms_) {
            longest_ms_ = spent;
            longest_step_ = most_step;
        }
        total_ms_ += spent;
        if (!left) {
            step_ = 0u;  // all asked: from the first again, and done once one frame finds nothing left
            if (clean_) {
                state_ = State::Finished;
            }
            clean_ = false;
        }
        if (state_ == State::Running && frames_ >= kRtWarmFramesMost) {
            gave_up_ = true;
            state_ = State::Finished;
        }
        return state_ == State::Finished;
    }

private:
    static constexpr std::size_t kSteps = static_cast<std::size_t>(RtWarmStep::Count);

    State state_ = State::Off;
    RtWarmKey key_{};
    bool key_known_ = false;
    bool gave_up_ = false;
    bool clean_ = false;  // this round has made nothing
    std::size_t step_ = 0u;
    std::uint32_t frames_ = 0u, restarts_ = 0u;
    double longest_ms_ = 0.0, total_ms_ = 0.0;
    RtWarmStep longest_step_ = RtWarmStep::Programs;
    std::array<double, kSteps> step_ms_{};
};

}  // namespace galaxy::render::core
