// A sound stream the system takes back again and again. Android's AAudio ends a stream when its route changes
// (AAUDIO_ERROR_DISCONNECTED), and SDL opens the next one at once, without a pause or a limit (SDL_aaudio.c
// RecoverAAudioDevice). For headphones that is right: one loss, one new stream. On a phone that takes every new stream back
// it went on for the whole play: 5698 streams in 269 seconds, 43 ms each (a Motorola with Android 11, 12-26).
//
// So the losses are counted. A stream lost too often is closed, the clock keeps the game's time for a pause that grows
// (kept_output.h), and the next one is opened in a plainer way. Never back to the quicker way in one run: what the phone
// does to one of its streams it does to the next.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace galaxy::host {

// Whatever asks for it (a stream that fails as it starts, a default output that changes to and fro, a system that tells of a
// change because of the open itself), an output is opened no more than eight times in two seconds: then the next open waits
// and the clock pulls the sound. Every platform's output holds to it (kept_output.h, audio_device_wasapi.cpp).
class OpenPace {
public:
    static constexpr std::size_t kMost = 8u;
    static constexpr std::int64_t kSpanMs = 2'000;

    void opened(std::int64_t now_ms) noexcept { at_[count_++ % kMost] = now_ms; }
    [[nodiscard]] bool hurried(std::int64_t now_ms) const noexcept { return count_ >= kMost && now_ms - at_[count_ % kMost] < kSpanMs; }

private:
    std::array<std::int64_t, kMost> at_{};
    std::size_t count_ = 0u;
};

// How a stream is opened: with the system's low latency path and a small buffer; with neither; with the system's other
// sound interface (Android's OpenSL ES, whose stream follows a route change by itself).
enum class StreamWay : std::uint8_t { Quick, Plain, Other };

class LostStreams {
public:
    // Headphones, a car or a call change the route once to three times at a time. More within two seconds, or a loss every
    // few seconds for a minute, is the phone's answer to the stream itself.
    static constexpr std::size_t kBurst = 4u;
    static constexpr std::int64_t kBurstMs = 2'000;
    static constexpr std::size_t kMany = 12u;
    static constexpr std::int64_t kManyMs = 60'000;
    static constexpr std::int64_t kFirstPauseMs = 1'000;
    static constexpr std::int64_t kLongestPauseMs = 8'000;

    // The device's thread: a stream was lost at `now_ms`. True once for each stream that is lost too often: it is to be closed
    // and the next opened after pause_ms() in way(). False: whoever opened it may open the next at once.
    [[nodiscard]] bool lost(std::int64_t now_ms) noexcept {
        if (failing_.load(std::memory_order_acquire)) {
            return false;  // told already
        }
        at_[count_ % at_.size()] = now_ms;
        ++count_;
        if (!within(now_ms, kBurst, kBurstMs) && !within(now_ms, kMany, kManyMs)) {
            return false;
        }
        const std::int64_t pause = pause_ms();
        pause_.store(pause == 0 ? kFirstPauseMs : std::min(pause * 2, kLongestPauseMs), std::memory_order_relaxed);
        way_.store(way() == StreamWay::Quick ? StreamWay::Plain : StreamWay::Other, std::memory_order_relaxed);
        failing_.store(true, std::memory_order_release);
        return true;
    }

    // From lost()'s true until opened(): the stream is being closed, and what it still loses counts for nothing.
    [[nodiscard]] bool failing() const noexcept { return failing_.load(std::memory_order_acquire); }
    [[nodiscard]] StreamWay way() const noexcept { return way_.load(std::memory_order_relaxed); }
    [[nodiscard]] std::int64_t pause_ms() const noexcept { return pause_.load(std::memory_order_relaxed); }

    // With no stream open: the next one is about to be, and its losses are counted from none.
    void opened() noexcept {
        count_ = 0u;
        failing_.store(false, std::memory_order_release);
    }

private:
    [[nodiscard]] bool within(std::int64_t now_ms, std::size_t losses, std::int64_t span) const noexcept {
        return count_ >= losses && now_ms - at_[(count_ - losses) % at_.size()] <= span;
    }

    std::array<std::int64_t, kMany> at_{};  // the device's thread's; opened()'s while there is none
    std::size_t count_ = 0u;
    std::atomic<bool> failing_{false};
    std::atomic<StreamWay> way_{StreamWay::Quick};
    std::atomic<std::int64_t> pause_{0};
};

}  // namespace galaxy::host
