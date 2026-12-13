// The output's true-peak limiter (audio_limiter.h, AD2/AU7): nothing out above -1 dBTP, nothing clipped, a quiet sound
// out exactly as it went in (later by latency()).
#include "galaxy/audio_limiter.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <vector>

namespace {

int g_failures = 0;

void expect(bool condition, const char* what, double actual = 0.0) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s (%.9g)\n", what, actual);
        ++g_failures;
    }
}

constexpr double kPi = 3.14159265358979323846;
using galaxy::audio::TruePeakLimiter;

// An independent meter: the true peak of one channel of `samples` (interleaved, `channels`) by `factor` x oversampling
// with a 64-tap-a-phase Kaiser-windowed sinc (twice the limiter's 32), from frame `from` on.
double true_peak(const std::vector<float>& samples, std::size_t channels, std::size_t channel, std::size_t from,
                 std::uint32_t factor) {
    constexpr int kTaps = 64;
    constexpr double kBeta = 10.0;
    const auto bessel_i0 = [](double x) {
        double sum = 1.0;
        double term = 1.0;
        for (int k = 1; k < 50; ++k) {
            term *= (x / (2.0 * k)) * (x / (2.0 * k));
            sum += term;
        }
        return sum;
    };
    const std::size_t frames = samples.size() / channels;
    std::vector<std::vector<double>> phases(factor, std::vector<double>(kTaps));
    for (std::uint32_t p = 0; p < factor; ++p) {
        for (int k = 0; k < kTaps; ++k) {
            const double t = k - (kTaps / 2 - 1) - static_cast<double>(p) / factor;
            const double sinc = std::abs(t) < 1e-12 ? 1.0 : std::sin(kPi * t) / (kPi * t);
            const double edge = t / (kTaps / 2.0);
            phases[p][static_cast<std::size_t>(k)] =
                std::abs(edge) < 1.0 ? sinc * bessel_i0(kBeta * std::sqrt(1.0 - edge * edge)) / bessel_i0(kBeta) : 0.0;
        }
    }
    double most = 0.0;
    for (std::size_t c = from + kTaps; c + kTaps < frames; ++c) {
        for (std::uint32_t p = 0; p < factor; ++p) {
            double sum = 0.0;
            for (int k = 0; k < kTaps; ++k) {
                sum += phases[p][static_cast<std::size_t>(k)] *
                       samples[(c - (kTaps / 2 - 1) + static_cast<std::size_t>(k)) * channels + channel];
            }
            most = std::max(most, std::abs(sum));
        }
    }
    return most;
}

double dbtp(double peak) {
    return 20.0 * std::log10(std::max(peak, 1e-30));
}

// Stereo frames of `left(i)` and `right(i)`.
template <class Left, class Right>
std::vector<float> stereo(std::size_t frames, Left&& left, Right&& right) {
    std::vector<float> out(frames * 2u);
    for (std::size_t i = 0; i < frames; ++i) {
        out[i * 2u] = static_cast<float>(left(i));
        out[i * 2u + 1u] = static_cast<float>(right(i));
    }
    return out;
}

// `x` through a linear-phase low-pass of 255 taps at `cutoff` of the Nyquist frequency (Kaiser, beta 9): sound in the
// audible band, as the game's (its 32 kHz sounds stop at 16 kHz) and a mod's at 48 kHz (20 kHz) are.
std::vector<double> low_pass(const std::vector<double>& x, double cutoff) {
    constexpr int kTaps = 255;
    const auto bessel_i0 = [](double v) {
        double sum = 1.0;
        double term = 1.0;
        for (int k = 1; k < 50; ++k) {
            term *= (v / (2.0 * k)) * (v / (2.0 * k));
            sum += term;
        }
        return sum;
    };
    std::vector<double> h(kTaps);
    for (int k = 0; k < kTaps; ++k) {
        const double t = k - (kTaps - 1) / 2.0;
        const double sinc = std::abs(t) < 1e-12 ? cutoff : std::sin(kPi * cutoff * t) / (kPi * t);
        const double edge = t / ((kTaps - 1) / 2.0);
        h[static_cast<std::size_t>(k)] = sinc * bessel_i0(9.0 * std::sqrt(std::max(0.0, 1.0 - edge * edge))) / bessel_i0(9.0);
    }
    std::vector<double> y(x.size(), 0.0);
    for (std::size_t i = 0; i < x.size(); ++i) {
        double sum = 0.0;
        for (int k = 0; k < kTaps; ++k) {
            const std::ptrdiff_t j = static_cast<std::ptrdiff_t>(i) - k + (kTaps - 1) / 2;
            if (j >= 0 && j < static_cast<std::ptrdiff_t>(x.size())) {
                sum += h[static_cast<std::size_t>(k)] * x[static_cast<std::size_t>(j)];
            }
        }
        y[i] = sum;
    }
    return y;
}

// Through a limiter in calls of `block` frames.
std::vector<float> limit(TruePeakLimiter& limiter, std::vector<float> samples, std::size_t block = 480u) {
    const std::size_t channels = limiter.channels();
    const std::size_t frames = samples.size() / channels;
    for (std::size_t at = 0; at < frames; at += block) {
        limiter.process(samples.data() + at * channels, std::min(block, frames - at));
    }
    return samples;
}

// The part of `samples` (one channel) from `from` to `to` that is not a sine of `hertz` at `rate`, as a share of the
// sine's level: a least-squares fit of the sine and cosine, the rest's RMS over the fit's.
double residual_share(const std::vector<float>& samples, std::size_t channels, std::size_t from, std::size_t to,
                      double hertz, double rate) {
    double ss = 0.0, cc = 0.0, sc = 0.0, sy = 0.0, cy = 0.0;
    for (std::size_t i = from; i < to; ++i) {
        const double s = std::sin(2.0 * kPi * hertz * static_cast<double>(i) / rate);
        const double c = std::cos(2.0 * kPi * hertz * static_cast<double>(i) / rate);
        const double y = samples[i * channels];
        ss += s * s;
        cc += c * c;
        sc += s * c;
        sy += s * y;
        cy += c * y;
    }
    const double det = ss * cc - sc * sc;
    const double a = (sy * cc - cy * sc) / det;
    const double b = (cy * ss - sy * sc) / det;
    double rest = 0.0;
    double fit = 0.0;
    for (std::size_t i = from; i < to; ++i) {
        const double f = a * std::sin(2.0 * kPi * hertz * static_cast<double>(i) / rate) +
                         b * std::cos(2.0 * kPi * hertz * static_cast<double>(i) / rate);
        const double r = samples[i * channels] - f;
        rest += r * r;
        fit += f * f;
    }
    return std::sqrt(rest / fit);
}

// Below the ceiling: every frame out is the frame in, latency() frames later, bit for bit; never limited.
void test_quiet_passes_exactly() {
    TruePeakLimiter limiter;
    limiter.configure(2u, 48000u);
    expect(limiter.latency() == 72u + 32u, "1.5 ms of lookahead and the peak finder's 32 frames at 48 kHz",
           limiter.latency());
    const std::vector<float> in = stereo(
        48000u, [](std::size_t i) { return 0.7 * std::sin(2.0 * kPi * 997.0 * static_cast<double>(i) / 48000.0); },
        [](std::size_t i) { return -0.5 * std::sin(2.0 * kPi * 3001.0 * static_cast<double>(i) / 48000.0); });
    const std::vector<float> out = limit(limiter, in, 333u);
    std::size_t differ = 0u;
    for (std::size_t i = 0; i < out.size(); ++i) {
        const std::size_t shift = limiter.latency() * 2u;
        const float expected = i < shift ? 0.0f : in[i - shift];
        differ += out[i] != expected ? 1u : 0u;
    }
    expect(differ == 0u, "a sound under the ceiling comes out as it went in, later", static_cast<double>(differ));
    expect(limiter.limited_frames() == 0u, "and is never limited", static_cast<double>(limiter.limited_frames()));
}

// A 1 kHz sine at +6 dBFS (twice full scale): out at -1 dBTP, a clean sine (no clip's harmonics: under -60 dB),
// where clipping it at the ceiling (the planted fault: what the output did) leaves more than -25 dB of harmonics.
void test_loud_sine_not_clipped() {
    TruePeakLimiter limiter;
    limiter.configure(2u, 48000u);
    const auto loud = [](std::size_t i) { return 2.0 * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / 48000.0); };
    const std::vector<float> in = stereo(96000u, loud, loud);
    const std::vector<float> out = limit(limiter, in);
    const double peak = true_peak(out, 2u, 0u, 4800u, 4u);
    const double peak16 = true_peak(out, 2u, 0u, 4800u, 16u);
    expect(dbtp(peak) <= -1.0 + 1e-4, "AD2: a +6 dBFS sine comes out at or under -1 dBTP (4x)", dbtp(peak));
    expect(dbtp(peak16) <= -1.0 + 1e-3, "AD2: and under it on a 16x meter", dbtp(peak16));
    expect(dbtp(peak) > -1.2, "AD2: and not far under it (the gain only what is needed)", dbtp(peak));
    float sample_peak = 0.0f;
    for (const float v : out) {
        sample_peak = std::max(sample_peak, std::fabs(v));
    }
    expect(sample_peak <= TruePeakLimiter::kCeiling, "AD2: no sample above the ceiling", sample_peak);
    const double share = residual_share(out, 2u, 4800u, 90000u, 1000.0, 48000.0);
    expect(share < 0.001, "AD2: limited, the sine stays a sine (no hard clipping: rest under -60 dB)", share);
    // The planted fault: the old clip (here at the ceiling) on the same sound.
    std::vector<float> clipped = in;
    for (float& v : clipped) {
        v = std::clamp(v, -TruePeakLimiter::kCeiling, TruePeakLimiter::kCeiling);
    }
    const double clip_share = residual_share(clipped, 2u, 4800u, 90000u, 1000.0, 48000.0);
    expect(clip_share > 0.05, "planted: a hard clip of the same sine is caught by the same measure", clip_share);
}

// Peaks between samples: a tone at a quarter of the rate whose samples fall 45 degrees off its crests reads 0.85 on
// the samples (under the ceiling) and 1.2 between them; it comes out at -1 dBTP. A full-scale square (its overshoots
// between samples), noise 6 dB over full scale, a 100 Hz tone and a burst out of silence, in the audible band (to 0.8
// of the Nyquist frequency, 19.2 kHz at 48 kHz), stay at or under -1 dBTP on the independent 4x meter. White noise up
// to the Nyquist frequency itself reads at most 0.7 dB over (0.62 measured): the energy past 0.8 of Nyquist the
// limiter's interpolator rolls off and the meter's longer one keeps (BS.1770's own 12-tap meter rolls it off too).
void test_true_peaks() {
    {
        TruePeakLimiter limiter;
        limiter.configure(2u, 48000u);
        const auto between = [](std::size_t i) {
            return 1.2 * std::sin(2.0 * kPi * 12000.0 * static_cast<double>(i) / 48000.0 + kPi / 4.0);
        };
        const std::vector<float> in = stereo(48000u, between, between);
        float in_samples = 0.0f;
        for (const float v : in) {
            in_samples = std::max(in_samples, std::fabs(v));
        }
        expect(in_samples < TruePeakLimiter::kCeiling, "the tone's samples are under the ceiling", in_samples);
        expect(dbtp(true_peak(in, 2u, 0u, 0u, 4u)) > 1.5, "the tone's true peak is above full scale",
               dbtp(true_peak(in, 2u, 0u, 0u, 4u)));
        const std::vector<float> out = limit(limiter, in);
        const double peak = dbtp(true_peak(out, 2u, 0u, 4800u, 4u));
        expect(peak <= -1.0 + 1e-3, "AD2: a peak between samples comes out at or under -1 dBTP", peak);
        expect(peak > -1.3, "AD2: found between the samples (limited to the true peak, not the samples')", peak);
    }
    const auto check = [](const char* what, std::uint32_t rate, auto&& left_of, auto&& right_of, double over = 0.0) {
        // Each side made, then kept to the audible band (0.8 of Nyquist) unless `over` allows a full-band sound.
        std::vector<double> left(rate * 2u);
        std::vector<double> right(rate * 2u);
        for (std::size_t i = 0; i < left.size(); ++i) {
            left[i] = left_of(i);
            right[i] = right_of(i);
        }
        if (over == 0.0) {
            left = low_pass(left, 0.8);
            right = low_pass(right, 0.8);
        }
        TruePeakLimiter limiter;
        limiter.configure(2u, rate);
        const std::vector<float> out =
            limit(limiter, stereo(left.size(), [&](std::size_t i) { return left[i]; }, [&](std::size_t i) { return right[i]; }));
        const double worst = std::max(dbtp(true_peak(out, 2u, 0u, 0u, 4u)), dbtp(true_peak(out, 2u, 1u, 0u, 4u)));
        std::printf("  %s: %.3f dBTP\n", what, worst);
        expect(worst <= -1.0 + over + 1e-3, what, worst);
        float sample_peak = 0.0f;
        for (const float v : out) {
            sample_peak = std::max(sample_peak, std::fabs(v));
        }
        expect(sample_peak <= TruePeakLimiter::kCeiling, "AD2: no sample above the ceiling", sample_peak);
    };
    check("AD2: a full-scale 997 Hz square at or under -1 dBTP", 48000u,
          [](std::size_t i) { return (i / 24u) % 2u == 0u ? 1.0 : -1.0; },
          [](std::size_t i) { return (i / 24u) % 2u == 0u ? -1.0 : 1.0; });
    std::uint32_t seed = 12345u;
    std::vector<double> noise(2u * 96000u);
    for (double& v : noise) {
        seed = seed * 1664525u + 1013904223u;
        v = 2.0 * (static_cast<double>(seed >> 8) / 16777216.0 - 0.5) * 2.0;  // +-2: 6 dB over full scale
    }
    check("AD2: noise 6 dB over full scale at or under -1 dBTP", 48000u, [&](std::size_t i) { return noise[i * 2u]; },
          [&](std::size_t i) { return noise[i * 2u + 1u]; });
    check("AD2: a 100 Hz tone at +3 dBFS at or under -1 dBTP at 44.1 kHz", 44100u,
          [](std::size_t i) { return 1.41 * std::sin(2.0 * kPi * 100.0 * static_cast<double>(i) / 44100.0); },
          [](std::size_t) { return 0.0; });
    check("AD2: a burst out of silence at or under -1 dBTP at 96 kHz", 96000u,
          [](std::size_t i) {
              return i < 50000u || i > 60000u ? 0.0 : 3.0 * std::sin(2.0 * kPi * 5000.0 * static_cast<double>(i) / 96000.0);
          },
          [](std::size_t) { return 0.0; });
    check("AD2: white noise to the Nyquist frequency at most 0.7 dB over -1 dBTP", 48000u,
          [&](std::size_t i) { return noise[i * 2u]; }, [&](std::size_t i) { return noise[i * 2u + 1u]; }, 0.7);
}

// The gain moves without a step: down in a ramp over the lookahead ahead of a burst, back over the release; one gain
// for every channel (a loud left lowers the quiet right with it, so the picture stays).
void test_gain_moves_smoothly() {
    TruePeakLimiter limiter;
    limiter.configure(2u, 48000u);
    std::vector<float> frame(2u);
    float last = 1.0f;
    float most_step = 0.0f;
    float least = 1.0f;
    float right_ratio_worst = 0.0f;
    for (std::size_t i = 0; i < 48000u; ++i) {
        const double left = i >= 10000u && i < 20000u ? 4.0 * std::sin(2.0 * kPi * 440.0 * static_cast<double>(i) / 48000.0) : 0.1;
        frame[0] = static_cast<float>(left);
        frame[1] = 0.1f;
        limiter.process(frame.data(), 1u);
        most_step = std::max(most_step, std::fabs(limiter.gain() - last));
        last = limiter.gain();
        least = std::min(least, limiter.gain());
        if (i > limiter.latency()) {
            right_ratio_worst = std::max(right_ratio_worst, std::fabs(frame[1] - 0.1f * limiter.gain()));
        }
    }
    expect(least < 0.25, "a burst at 4x full scale lowers the gain", least);
    expect(most_step <= 1.0f / 72.0f + 1e-6f, "the gain never steps more than a lookahead's ramp a frame", most_step);
    expect(right_ratio_worst < 1e-6f, "one gain for both channels", right_ratio_worst);
    expect(last > 0.999f, "the gain comes back after the release", last);
}

// Nothing non-finite reaches the device and nothing after it is poisoned; 8 channels at 192 kHz; a reset is silence.
void test_edges() {
    TruePeakLimiter limiter;
    limiter.configure(8u, 192000u);
    expect(limiter.latency() == 288u + 32u, "1.5 ms at 192 kHz", limiter.latency());
    std::vector<float> block(8u * 1000u, 0.25f);
    block[8u * 10u + 3u] = std::numeric_limits<float>::quiet_NaN();
    block[8u * 11u + 4u] = std::numeric_limits<float>::infinity();
    limiter.process(block.data(), 1000u);
    std::vector<float> after(8u * 1000u, 0.25f);
    limiter.process(after.data(), 1000u);
    bool finite = true;
    for (const float v : block) finite = finite && std::isfinite(v);
    for (const float v : after) finite = finite && std::isfinite(v);
    expect(finite, "a NaN or infinity in comes out as silence, nothing after poisoned");
    expect(after.back() == 0.25f, "and the sound after plays at full gain", after.back());
    limiter.reset();
    std::vector<float> silent(8u * 400u, 0.0f);
    limiter.process(silent.data(), 400u);
    expect(std::all_of(silent.begin(), silent.end(), [](float v) { return v == 0.0f; }), "a reset drops what waited");
}

}  // namespace

int main() {
    test_quiet_passes_exactly();
    test_loud_sine_not_clipped();
    test_true_peaks();
    test_gain_moves_smoothly();
    test_edges();
    if (g_failures != 0) {
        std::fprintf(stderr, "audio limiter: %d failed\n", g_failures);
        return 1;
    }
    std::printf("audio limiter: all passed\n");
    return 0;
}
