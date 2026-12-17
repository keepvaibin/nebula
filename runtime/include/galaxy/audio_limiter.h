// The output's true-peak limiter (AD2/AU7): the last stage before the device, on every speaker at once.
//
// The mix is float from the voices to here (the voices' IIR no longer saturates at 16 bits); sounds stacked on one
// another, a loud master or a center folded onto the front can sum past full scale. Clipping them at -1..1 (what the
// output did) is heard as a crackle and folds harmonics back; this limiter lowers the gain smoothly instead, ahead of the
// peak, so the output never exceeds -1 dBTP and is never clipped.
//
// - The peak is the true peak: each sample and three points between it and the next (4x oversampling, a 32-tap
//   Kaiser-windowed sinc per phase, ITU-R BS.1770's way of finding the peaks a converter makes between samples), the
//   loudest of all channels (one gain for all, so the picture does not move). 32 taps keep the interpolator flat to
//   0.8 of the Nyquist frequency (16 taps under-read a wide-band sound's peaks by more than 1 dB). As with any 4x
//   meter, a peak between two of the four points of a tone near Nyquist reads up to 0.4 dB low at 48 kHz.
// - Lookahead 1.5 ms: the sound waits that long, and the gain reaches what a peak needs before the peak comes out: the
//   least gain needed over the window ahead (a running minimum), then averaged over the window (a straight ramp down, no
//   step), then released over 80 ms (exponential, never above the averaged gain). The minimum reaches 32 samples
//   further, so the gain is at or under a peak's need over the 16 samples either side of it too: the samples a point
//   between two samples is made from (a gain still ramping across them would lift that point over the ceiling).
// - Below the ceiling the gain is exactly 1: the sound comes out as it went in, only later.
//
// No allocation: every buffer is sized for the most channels and the highest rate, so configure() may run on the device's
// thread.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace galaxy::audio {

class TruePeakLimiter {
public:
    static constexpr float kCeiling = 0.89125093813f;  // -1 dBTP: 10^(-1/20)
    static constexpr double kLookaheadSeconds = 0.0015;
    static constexpr double kReleaseSeconds = 0.080;
    static constexpr std::uint32_t kOversample = 4u;
    static constexpr std::uint32_t kPhaseTaps = 32u;  // per phase between two samples
    static constexpr std::uint32_t kMostChannels = 32u;  // past any endpoint's speaker positions (18)
    static constexpr std::uint32_t kLeastRate = 8000u;
    static constexpr std::uint32_t kMostRate = 192000u;
    // 1.5 ms at the highest rate, in frames.
    static constexpr std::uint32_t kMostLookahead = 288u;

    TruePeakLimiter() noexcept {
        // The points a quarter, a half and three quarters between sample c and c + 1, from samples c - 15 .. c + 16.
        constexpr double kPi = 3.14159265358979323846;
        constexpr double kBeta = 8.0;
        const double half = kPhaseTaps / 2.0;
        const auto bessel_i0 = [](double x) {
            double sum = 1.0;
            double term = 1.0;
            for (int k = 1; k < 40; ++k) {
                term *= (x / (2.0 * k)) * (x / (2.0 * k));
                sum += term;
            }
            return sum;
        };
        const double i0_beta = bessel_i0(kBeta);
        for (std::uint32_t p = 1; p < kOversample; ++p) {
            const double fraction = static_cast<double>(p) / kOversample;
            double sum = 0.0;
            std::array<double, kPhaseTaps> w{};
            for (std::uint32_t k = 0; k < kPhaseTaps; ++k) {
                const double t = static_cast<double>(k) - (half - 1.0) - fraction;
                const double x = kPi * t;
                const double sinc = std::sin(x) / x;  // t is never whole: never 0 / 0
                const double edge = t / half;
                const double window = std::abs(edge) < 1.0 ? bessel_i0(kBeta * std::sqrt(1.0 - edge * edge)) / i0_beta : 0.0;
                w[k] = sinc * window;
                sum += w[k];
            }
            double most = 0.0;
            for (std::uint32_t k = 0; k < kPhaseTaps; ++k) {
                phases_[p - 1u][k] = static_cast<float>(w[k] / sum);
                most += std::abs(w[k] / sum);
            }
            loudest_phase_ = std::max(loudest_phase_, static_cast<float>(most * 1.0001));  // past any rounding of the sums
        }
        configure(2u, 48000u);
    }

    // `channels` interleaved at `rate`; starts silent at full gain.
    void configure(std::uint32_t channels, std::uint32_t rate) noexcept {
        channels_ = std::clamp(channels, 1u, kMostChannels);
        rate_ = std::clamp(rate, kLeastRate, kMostRate);
        lookahead_ = std::min(static_cast<std::uint32_t>(std::ceil(kLookaheadSeconds * rate_)), kMostLookahead);
        release_ = static_cast<float>(1.0 - std::exp(-1.0 / (kReleaseSeconds * rate_)));
        reset();
    }

    // The same sound on other channels (the device's speakers changed, the rate kept): new channel j takes what waits
    // for old channel from[j] (from[j] < 0 or past the old channels: silence). The gain and the needs found go on, so
    // nothing steps; a speaker that went is dropped with what waited for it.
    void remap(const int* from, std::uint32_t channels) noexcept {
        const std::uint32_t old_channels = channels_;
        channels_ = std::clamp(channels, 1u, kMostChannels);
        std::array<float, kMostChannels> was{};
        const auto pick = [&](std::uint32_t j) {
            const int k = j < channels ? from[j] : -1;
            return k >= 0 && static_cast<std::uint32_t>(k) < old_channels ? was[static_cast<std::size_t>(k)] : 0.0f;
        };
        for (std::size_t f = 0; f < kDelayFrames; ++f) {
            std::copy_n(delay_.begin() + static_cast<std::ptrdiff_t>(f * kMostChannels), kMostChannels, was.begin());
            for (std::uint32_t j = 0; j < kMostChannels; ++j) {
                delay_[f * kMostChannels + j] = j < channels_ ? pick(j) : 0.0f;
            }
        }
        std::array<std::array<float, kPhaseTaps>, kMostChannels> history = history_;
        for (std::uint32_t j = 0; j < kMostChannels; ++j) {
            const int k = j < channels_ ? from[j] : -1;
            if (k >= 0 && static_cast<std::uint32_t>(k) < old_channels) {
                history_[j] = history[static_cast<std::size_t>(k)];
            } else {
                history_[j] = {};
            }
        }
    }

    // Silence waiting, the gain back at 1.
    void reset() noexcept {
        history_ = {};
        delay_ = {};
        needs_.fill(1.0f);
        box_.fill(1.0f);
        box_sum_ = static_cast<double>(lookahead_);
        min_head_ = min_size_ = 0u;
        step_ = 0u;
        loud_until_ = 0u;
        gain_ = 1.0f;
        interval_last_ = 0.0f;
    }

    [[nodiscard]] std::uint32_t channels() const noexcept { return channels_; }
    [[nodiscard]] std::uint32_t rate() const noexcept { return rate_; }
    // Frames from a sample going in to its coming out: the lookahead, the peak finder's half reach and the half reach the
    // need is held over on either side.
    [[nodiscard]] std::uint32_t latency() const noexcept { return lookahead_ + kPhaseTaps; }
    // The gain on the last frame out.
    [[nodiscard]] float gain() const noexcept { return gain_; }
    // Frames that came out below full gain, since the start.
    [[nodiscard]] std::uint64_t limited_frames() const noexcept { return limited_frames_; }

    // `frames` frames of channels() interleaved, in place: what comes out is what went in latency() frames earlier.
    void process(float* samples, std::size_t frames) noexcept {
        const std::uint32_t channels = channels_;
        const std::uint32_t lookahead = lookahead_;
        for (std::size_t i = 0; i < frames; ++i) {
            float* frame = samples + i * channels;
            const std::size_t hist_at = step_ % kPhaseTaps;
            const std::size_t delay_at = step_ % kDelayFrames;
            float loudest = 0.0f;
            for (std::uint32_t c = 0; c < channels; ++c) {
                const float value = std::isfinite(frame[c]) ? frame[c] : 0.0f;  // nothing non-finite reaches the device
                history_[c][hist_at] = value;
                delay_[delay_at * kMostChannels + c] = value;
                loudest = std::max(loudest, std::fabs(value));
            }
            if (loudest * loudest_phase_ > kCeiling) {
                loud_until_ = step_ + kPhaseTaps;
            }
            // The interval from sample n - 16 to n - 15 (all its taps now in): its sample and the three points in it.
            // No filter of them can pass the ceiling while none of their samples times the filters' sum does: need is 1 then.
            float interval = 0.0f;
            const std::uint32_t listened = step_ < loud_until_ ? channels : 0u;
            const std::size_t centre = (step_ + kPhaseTaps - kPhaseTaps / 2u) % kPhaseTaps;  // sample n - 16
            for (std::uint32_t c = 0; c < listened; ++c) {
                const std::array<float, kPhaseTaps>& h = history_[c];
                interval = std::max(interval, std::fabs(h[centre]));
                for (std::uint32_t p = 0; p + 1u < kOversample; ++p) {
                    const std::array<float, kPhaseTaps>& w = phases_[p];
                    // Tap k is sample n - 31 + k: the oldest in the ring sits at (step_ + 1) % taps.
                    float sum = 0.0f;
                    for (std::uint32_t k = 0; k < kPhaseTaps; ++k) {
                        sum += w[k] * h[(step_ + 1u + k) % kPhaseTaps];
                    }
                    interval = std::max(interval, std::fabs(sum));
                }
            }
            // Sample n - 16's peak is the louder of the intervals on either side of it; the gain it needs.
            const float peak = std::max(interval, interval_last_);
            interval_last_ = interval;
            // A millionth under (0.00001 dB): a sample times its need never rounds up past the ceiling.
            const float need = peak > kCeiling ? kCeiling / peak * (1.0f - 1e-6f) : 1.0f;
            const std::size_t need_at = step_ % kNeedRing;
            needs_[need_at] = need;
            // The least need over this sample, the lookahead and the 32 samples before it (a running minimum, oldest first).
            while (min_size_ != 0u && min_value_[(min_head_ + min_size_ - 1u) % kMinRing] >= need) {
                --min_size_;
            }
            const std::size_t back = (min_head_ + min_size_) % kMinRing;
            min_value_[back] = need;
            min_step_[back] = step_;
            ++min_size_;
            while (step_ - min_step_[min_head_] > lookahead + kPhaseTaps) {
                min_head_ = (min_head_ + 1u) % kMinRing;
                --min_size_;
            }
            const float least = min_value_[min_head_];
            // Averaged over the lookahead: every value in the window holds the needs of the sample coming out now and of
            // the 16 either side of it.
            const std::size_t box_at = step_ % lookahead;
            box_sum_ += static_cast<double>(least) - static_cast<double>(box_[box_at]);
            box_[box_at] = least;
            const float ramp = static_cast<float>(box_sum_ / lookahead);
            // Down at once (the ramp is already smooth), up over the release; at the ramp within a millionth, on it.
            if (ramp < gain_ || ramp - gain_ < 1e-6f) {
                gain_ = ramp;
            } else {
                gain_ += (ramp - gain_) * release_;
            }
            // The frame out: sample n - 32 - lookahead, under its own need exactly (the ramp holds it but for rounding);
            // its need was found at step n - 16 - lookahead.
            const float out_need = needs_[(step_ + kNeedRing - (lookahead + kPhaseTaps / 2u)) % kNeedRing];
            const float applied = std::min(gain_, out_need);
            if (applied < 1.0f) {
                ++limited_frames_;
            }
            const std::size_t out_at = (step_ + kDelayFrames - (kPhaseTaps + lookahead)) % kDelayFrames;
            for (std::uint32_t c = 0; c < channels; ++c) {
                const float value = delay_[out_at * kMostChannels + c];
                frame[c] = applied == 1.0f ? value : value * applied;
            }
            ++step_;
        }
    }

private:
    static constexpr std::size_t kDelayFrames = kMostLookahead + kPhaseTaps + 1u;
    static constexpr std::size_t kNeedRing = kMostLookahead + kPhaseTaps / 2u + 1u;
    static constexpr std::size_t kMinRing = kMostLookahead + kPhaseTaps + 2u;

    std::array<std::array<float, kPhaseTaps>, kOversample - 1u> phases_{};
    float loudest_phase_ = 1.0f;     // the most a filter makes of samples of 1: the largest sum of its magnitudes
    std::uint64_t loud_until_ = 0u;  // the step from which the last 32 samples cannot make a peak past the ceiling
    std::uint32_t channels_ = 2u;
    std::uint32_t rate_ = 48000u;
    std::uint32_t lookahead_ = 72u;
    float release_ = 0.0f;
    std::array<std::array<float, kPhaseTaps>, kMostChannels> history_{};  // each channel's last 32 samples, a ring
    std::array<float, kDelayFrames * kMostChannels> delay_{};               // the frames waiting, a ring
    std::array<float, kNeedRing> needs_{};                                  // each sample's own need, a ring
    std::array<float, kMinRing> min_value_{};                               // the running minimum's candidates
    std::array<std::uint64_t, kMinRing> min_step_{};
    std::size_t min_head_ = 0u;
    std::size_t min_size_ = 0u;
    std::array<float, kMostLookahead> box_{};
    double box_sum_ = 0.0;
    std::uint64_t step_ = 0u;
    float gain_ = 1.0f;
    float interval_last_ = 0.0f;
    std::uint64_t limited_frames_ = 0u;
};

}  // namespace galaxy::audio
