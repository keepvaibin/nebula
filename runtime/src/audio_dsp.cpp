// SPDX-License-Identifier: GPL-3.0-only
// The native sound path's signal processing (audio_dsp.h).
#include "galaxy/audio_dsp.h"

#include <algorithm>
#include <cmath>
#include <complex>

namespace galaxy::audio {
namespace {

constexpr double kPi = 3.14159265358979323846;

[[nodiscard]] float flush(float v) noexcept { return std::fabs(v) < kDenormalFloor ? 0.0f : v; }
[[nodiscard]] float finite_or_zero(float v) noexcept { return std::isfinite(v) ? v : 0.0f; }

[[nodiscard]] double clamp_hz(double rate, double hz) noexcept {
    if (!std::isfinite(hz)) hz = 1000.0;
    return std::clamp(hz, 1.0, 0.49 * rate);
}

[[nodiscard]] BiquadCoefficients normalised(double b0, double b1, double b2, double a0, double a1, double a2) noexcept {
    BiquadCoefficients c;
    c.b0 = static_cast<float>(b0 / a0);
    c.b1 = static_cast<float>(b1 / a0);
    c.b2 = static_cast<float>(b2 / a0);
    c.a1 = static_cast<float>(a1 / a0);
    c.a2 = static_cast<float>(a2 / a0);
    return c;
}

// Degrees wrapped into (-180, 180].
[[nodiscard]] float wrap_degrees(float a) noexcept {
    if (!std::isfinite(a)) return 0.0f;
    a = std::fmod(a, 360.0f);
    if (a > 180.0f) a -= 360.0f;
    if (a <= -180.0f) a += 360.0f;
    return a;
}

[[nodiscard]] bool is_prime(std::uint32_t n) noexcept {
    if (n < 2u) return false;
    if (n % 2u == 0u) return n == 2u;
    for (std::uint32_t d = 3u; d * d <= n; d += 2u) {
        if (n % d == 0u) return false;
    }
    return true;
}

[[nodiscard]] std::size_t power_of_two_at_least(std::size_t n) noexcept {
    std::size_t p = 1u;
    while (p < n) p <<= 1u;
    return p;
}

[[nodiscard]] float lerp(float a, float b, float t) noexcept { return a + (b - a) * t; }

}  // namespace

// ---- AD5 ----

bool biquad_stable(const BiquadCoefficients& c) noexcept {
    const float all[5] = {c.b0, c.b1, c.b2, c.a1, c.a2};
    for (float v : all) {
        if (!std::isfinite(v)) return false;
    }
    return std::fabs(c.a2) < 1.0f && std::fabs(c.a1) < 1.0f + c.a2;
}

BiquadCoefficients biquad_lowpass(double rate, double hz, double q) noexcept {
    const double w = 2.0 * kPi * clamp_hz(rate, hz) / rate;
    const double cw = std::cos(w), alpha = std::sin(w) / (2.0 * std::max(q, 0.05));
    return normalised((1.0 - cw) / 2.0, 1.0 - cw, (1.0 - cw) / 2.0, 1.0 + alpha, -2.0 * cw, 1.0 - alpha);
}

BiquadCoefficients biquad_highpass(double rate, double hz, double q) noexcept {
    const double w = 2.0 * kPi * clamp_hz(rate, hz) / rate;
    const double cw = std::cos(w), alpha = std::sin(w) / (2.0 * std::max(q, 0.05));
    return normalised((1.0 + cw) / 2.0, -(1.0 + cw), (1.0 + cw) / 2.0, 1.0 + alpha, -2.0 * cw, 1.0 - alpha);
}

BiquadCoefficients biquad_peaking(double rate, double hz, double q, double gain_db) noexcept {
    const double w = 2.0 * kPi * clamp_hz(rate, hz) / rate;
    const double a = std::pow(10.0, (std::isfinite(gain_db) ? gain_db : 0.0) / 40.0);
    const double cw = std::cos(w), alpha = std::sin(w) / (2.0 * std::max(q, 0.05));
    return normalised(1.0 + alpha * a, -2.0 * cw, 1.0 - alpha * a, 1.0 + alpha / a, -2.0 * cw, 1.0 - alpha / a);
}

BiquadCoefficients biquad_low_shelf(double rate, double hz, double gain_db) noexcept {
    const double w = 2.0 * kPi * clamp_hz(rate, hz) / rate;
    const double a = std::pow(10.0, (std::isfinite(gain_db) ? gain_db : 0.0) / 40.0);
    const double cw = std::cos(w), alpha = std::sin(w) / 2.0 * std::sqrt(2.0);  // shelf slope 1
    const double k = 2.0 * std::sqrt(a) * alpha;
    return normalised(a * ((a + 1.0) - (a - 1.0) * cw + k), 2.0 * a * ((a - 1.0) - (a + 1.0) * cw),
                      a * ((a + 1.0) - (a - 1.0) * cw - k), (a + 1.0) + (a - 1.0) * cw + k,
                      -2.0 * ((a - 1.0) + (a + 1.0) * cw), (a + 1.0) + (a - 1.0) * cw - k);
}

BiquadCoefficients biquad_high_shelf(double rate, double hz, double gain_db) noexcept {
    const double w = 2.0 * kPi * clamp_hz(rate, hz) / rate;
    const double a = std::pow(10.0, (std::isfinite(gain_db) ? gain_db : 0.0) / 40.0);
    const double cw = std::cos(w), alpha = std::sin(w) / 2.0 * std::sqrt(2.0);
    const double k = 2.0 * std::sqrt(a) * alpha;
    return normalised(a * ((a + 1.0) + (a - 1.0) * cw + k), -2.0 * a * ((a - 1.0) + (a + 1.0) * cw),
                      a * ((a + 1.0) + (a - 1.0) * cw - k), (a + 1.0) - (a - 1.0) * cw + k,
                      2.0 * ((a - 1.0) - (a + 1.0) * cw), (a + 1.0) - (a - 1.0) * cw - k);
}

double biquad_magnitude(const BiquadCoefficients& c, double rate, double hz) noexcept {
    const double w = 2.0 * kPi * hz / rate;
    const std::complex<double> z1 = std::polar(1.0, -w), z2 = std::polar(1.0, -2.0 * w);
    const std::complex<double> num = static_cast<double>(c.b0) + static_cast<double>(c.b1) * z1 + static_cast<double>(c.b2) * z2;
    const std::complex<double> den = 1.0 + static_cast<double>(c.a1) * z1 + static_cast<double>(c.a2) * z2;
    return std::abs(num / den);
}

bool RampedBiquad::reset(const BiquadCoefficients& c) noexcept {
    if (!biquad_stable(c)) return false;
    current_ = target_ = c;
    step_ = {};
    left_ = 0;
    clear();
    return true;
}

bool RampedBiquad::set_target(const BiquadCoefficients& c, std::uint32_t ramp) noexcept {
    if (!biquad_stable(c)) return false;
    target_ = c;
    if (ramp == 0u) {
        current_ = c;
        left_ = 0;
        return true;
    }
    const float inv = 1.0f / static_cast<float>(ramp);
    step_.b0 = (c.b0 - current_.b0) * inv;
    step_.b1 = (c.b1 - current_.b1) * inv;
    step_.b2 = (c.b2 - current_.b2) * inv;
    step_.a1 = (c.a1 - current_.a1) * inv;
    step_.a2 = (c.a2 - current_.a2) * inv;
    left_ = ramp;
    return true;
}

float RampedBiquad::process_sample(float x) noexcept {
    x = finite_or_zero(x);
    const BiquadCoefficients& c = current_;
    const float y = c.b0 * x + s1_;
    s1_ = flush(c.b1 * x - c.a1 * y + s2_);
    s2_ = flush(c.b2 * x - c.a2 * y);
    if (left_ != 0u) {
        if (--left_ == 0u) {
            current_ = target_;
        } else {
            current_.b0 += step_.b0;
            current_.b1 += step_.b1;
            current_.b2 += step_.b2;
            current_.a1 += step_.a1;
            current_.a2 += step_.a2;
        }
    }
    return flush(y);
}

void RampedBiquad::process(float* samples, std::size_t n) noexcept {
    for (std::size_t i = 0; i < n; ++i) samples[i] = process_sample(samples[i]);
}

BiquadCoefficients design_biquad(double rate, const BiquadDesign& d) noexcept {
    switch (d.type) {
    case BiquadType::Lowpass: return biquad_lowpass(rate, d.hz, d.q);
    case BiquadType::Highpass: return biquad_highpass(rate, d.hz, d.q);
    case BiquadType::Peaking: return biquad_peaking(rate, d.hz, d.q, d.gain_db);
    case BiquadType::LowShelf: return biquad_low_shelf(rate, d.hz, d.gain_db);
    case BiquadType::HighShelf: return biquad_high_shelf(rate, d.hz, d.gain_db);
    }
    return {};
}

void SmoothBiquad::configure(double rate, const BiquadDesign& design) noexcept {
    rate_ = rate;
    from_ = to_ = now_ = design;
    total_ = done_ = segment_left_ = 0;
    (void)filter_.reset(design_biquad(rate_, design));
}

void SmoothBiquad::set_design(const BiquadDesign& design, std::uint32_t ramp) noexcept {
    if (design.type != now_.type || ramp == 0u) {
        from_ = to_ = now_ = design;
        total_ = done_ = segment_left_ = 0;
        (void)filter_.set_target(design_biquad(rate_, design), 0u);
        return;
    }
    from_ = now_;
    to_ = design;
    total_ = ramp;
    done_ = 0;
    segment_left_ = 0;
}

float SmoothBiquad::process_sample(float x) noexcept {
    if (segment_left_ == 0u && done_ < total_) {
        const std::uint32_t step = std::min(kSegment, total_ - done_);
        done_ += step;
        const double f = static_cast<double>(done_) / static_cast<double>(total_);
        const double lo = std::max(static_cast<double>(from_.hz), 1.0), hi = std::max(static_cast<double>(to_.hz), 1.0);
        now_.hz = done_ == total_ ? to_.hz : static_cast<float>(lo * std::pow(hi / lo, f));
        now_.q = done_ == total_ ? to_.q : lerp(from_.q, to_.q, static_cast<float>(f));
        now_.gain_db = done_ == total_ ? to_.gain_db : lerp(from_.gain_db, to_.gain_db, static_cast<float>(f));
        (void)filter_.set_target(design_biquad(rate_, now_), step);
        segment_left_ = step;
    }
    if (segment_left_ != 0u) --segment_left_;
    return filter_.process_sample(x);
}

void SmoothBiquad::process(float* samples, std::size_t n) noexcept {
    for (std::size_t i = 0; i < n; ++i) samples[i] = process_sample(samples[i]);
}

void LinkwitzRileyLowpass::configure(double rate, double hz) noexcept {
    const BiquadCoefficients c = biquad_lowpass(rate, hz, 0.70710678118654752);
    (void)first_.reset(c);
    (void)second_.reset(c);
}

float LinkwitzRileyLowpass::process_sample(float x) noexcept { return second_.process_sample(first_.process_sample(x)); }

void LinkwitzRileyLowpass::process(float* samples, std::size_t n) noexcept {
    for (std::size_t i = 0; i < n; ++i) samples[i] = process_sample(samples[i]);
}

void LinkwitzRileyLowpass::clear() noexcept {
    first_.clear();
    second_.clear();
}

// ---- The fractional delay ----

void FractionalDelay::configure(std::size_t most) {
    buffer_.assign(power_of_two_at_least(most + 4u), 0.0f);
    mask_ = buffer_.size() - 1u;
    write_ = 0;
    delay_ = target_ = 1.0f;
    left_ = 0;
}

void FractionalDelay::set_delay(float samples, std::uint32_t ramp) noexcept {
    const float most = static_cast<float>(buffer_.size() >= 4u ? buffer_.size() - 4u : 1u);
    const float d = std::isfinite(samples) ? std::clamp(samples, 1.0f, most) : 1.0f;
    target_ = d;
    if (ramp == 0u) {
        delay_ = d;
        left_ = 0;
    } else {
        step_ = (d - delay_) / static_cast<float>(ramp);
        left_ = ramp;
    }
}

float FractionalDelay::process_sample(float x) noexcept {
    if (buffer_.empty()) return 0.0f;
    buffer_[write_] = flush(finite_or_zero(x));
    const float whole = std::floor(delay_);
    const float f = delay_ - whole;
    const std::size_t i = static_cast<std::size_t>(whole);
    // Lagrange through the samples i - 1, i, i + 1 and i + 2 back, at f past i.
    const float hm1 = -f * (f - 1.0f) * (f - 2.0f) / 6.0f;
    const float h0 = (f + 1.0f) * (f - 1.0f) * (f - 2.0f) / 2.0f;
    const float h1 = -(f + 1.0f) * f * (f - 2.0f) / 2.0f;
    const float h2 = (f + 1.0f) * f * (f - 1.0f) / 6.0f;
    const auto at = [this](std::size_t back) { return buffer_[(write_ - back) & mask_]; };
    const float y = hm1 * at(i - 1u) + h0 * at(i) + h1 * at(i + 1u) + h2 * at(i + 2u);
    write_ = (write_ + 1u) & mask_;
    if (left_ != 0u) {
        delay_ = --left_ == 0u ? target_ : delay_ + step_;
    }
    return flush(y);
}

void FractionalDelay::clear() noexcept { std::fill(buffer_.begin(), buffer_.end(), 0.0f); }

// ---- AD1 ----

SpaceParams space_preset(SpaceChoice choice) noexcept {
    SpaceParams p;
    switch (choice) {
    case SpaceChoice::Observatory:  // a tall dome: long, bright, wide
        p = {2.8f, 1.6f, 3000.0f, 1.3f, 22.0f, 9000.0f, 0.22f};
        break;
    case SpaceChoice::Underwater:  // dense and short in the highs, muffled
        p = {1.6f, 0.35f, 600.0f, 0.8f, 8.0f, 1400.0f, 0.30f};
        break;
    case SpaceChoice::Cave:  // large rock: the longest, a late first return
        p = {3.8f, 2.2f, 4000.0f, 1.6f, 35.0f, 7000.0f, 0.30f};
        break;
    case SpaceChoice::OpenSpace:  // little to reflect from
    case SpaceChoice::Auto:
        p = {0.9f, 0.5f, 2500.0f, 0.7f, 12.0f, 12000.0f, 0.10f};
        break;
    }
    return p;
}

SpaceParams clamp_space(const SpaceParams& in) noexcept {
    const SpaceParams d;
    const auto pick = [](float v, float fallback, float lo, float hi) {
        return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
    };
    SpaceParams p;
    p.rt60_low = pick(in.rt60_low, d.rt60_low, 0.1f, 12.0f);
    p.rt60_high = std::min(pick(in.rt60_high, d.rt60_high, 0.1f, 12.0f), p.rt60_low);
    p.crossover_hz = pick(in.crossover_hz, d.crossover_hz, 100.0f, 16000.0f);
    p.size = pick(in.size, d.size, 0.5f, FeedbackDelayNetwork::kMostSize);
    p.predelay_ms = pick(in.predelay_ms, d.predelay_ms, 0.0f, static_cast<float>(FeedbackDelayNetwork::kMostPredelayMs));
    p.tone_hz = pick(in.tone_hz, d.tone_hz, 500.0f, 20000.0f);
    p.wet = pick(in.wet, d.wet, 0.0f, 1.0f);
    return p;
}

SpaceParams space_from_echoes(std::span<const AuthoredEcho> echoes) noexcept {
    double weight = 0.0, delay = 0.0, gain = 0.0, bright = 0.0;
    for (const AuthoredEcho& e : echoes) {
        const double level = std::isfinite(e.level) ? std::fabs(static_cast<double>(e.level)) : 0.0;
        if (level <= 0.0 || !std::isfinite(e.delay_seconds) || e.delay_seconds <= 0.0f || !std::isfinite(e.loop_gain)) {
            continue;
        }
        weight += level;
        delay += level * e.delay_seconds;
        gain += level * std::min(std::fabs(static_cast<double>(e.loop_gain)), 0.98);
        bright += level * (std::isfinite(e.brightness) ? std::clamp(static_cast<double>(e.brightness), 0.0, 1.0) : 1.0);
    }
    if (weight <= 0.0) return space_preset(SpaceChoice::OpenSpace);
    delay /= weight;
    gain /= weight;
    bright /= weight;
    SpaceParams p;
    p.rt60_low = gain > 1e-3 ? static_cast<float>(3.0 * delay / -std::log10(gain)) : 0.3f;
    p.rt60_high = p.rt60_low * static_cast<float>(0.35 + 0.65 * bright);
    p.crossover_hz = 2500.0f;
    p.size = static_cast<float>(delay / 0.060);
    p.predelay_ms = static_cast<float>(std::clamp(delay * 250.0, 5.0, 60.0));
    p.tone_hz = static_cast<float>(4000.0 + 10000.0 * bright);
    p.wet = 0.25f;
    return clamp_space(p);
}

std::array<std::uint32_t, FeedbackDelayNetwork::kLines> FeedbackDelayNetwork::line_delays(std::uint32_t rate,
                                                                                           float size) noexcept {
    std::array<std::uint32_t, kLines> out{};
    const double s = std::isfinite(size) ? std::clamp(static_cast<double>(size), 0.5, static_cast<double>(kMostSize)) : 1.0;
    for (std::size_t k = 0; k < kLines; ++k) {
        auto n = static_cast<std::uint32_t>(std::ceil(kBaseMs[k] * rate / 1000.0 * s));
        n = std::max(n, 2u);
        while (!is_prime(n) || std::find(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(k), n) !=
                                   out.begin() + static_cast<std::ptrdiff_t>(k)) {
            ++n;
        }
        out[k] = n;
    }
    return out;
}

void FeedbackDelayNetwork::configure(std::uint32_t rate, const SpaceParams& params) {
    rate_ = std::max(rate, 8000u);
    current_ = target_ = from_ = clamp_space(params);
    const auto most = line_delays(rate_, kMostSize);
    const auto now = line_delays(rate_, current_.size);
    for (std::size_t k = 0; k < kLines; ++k) {
        lines_[k].assign(power_of_two_at_least(most[k] + 4u), 0.0f);
        write_[k] = 0;
        length_[k] = length_from_[k] = length_to_[k] = static_cast<float>(now[k]);
        shelf_[k] = {};
    }
    predelay_.assign(power_of_two_at_least(static_cast<std::size_t>(kMostPredelayMs * rate_ / 1000.0) + 4u), 0.0f);
    predelay_write_ = 0;
    tone_.configure(rate_, BiquadDesign{BiquadType::Lowpass, current_.tone_hz, 0.70710678f, 0.0f});
    ramp_total_ = ramp_done_ = 0;
    control_left_ = 0;
    update_controls();
}

void FeedbackDelayNetwork::set_params(const SpaceParams& params) noexcept {
    if (rate_ == 0u) return;
    from_ = current_;
    target_ = clamp_space(params);
    ramp_total_ = std::max<std::uint32_t>(1u, static_cast<std::uint32_t>(std::lround(kRampSeconds * rate_)));
    ramp_done_ = 0;
    const auto to = line_delays(rate_, target_.size);
    for (std::size_t k = 0; k < kLines; ++k) {
        length_from_[k] = length_[k];
        length_to_[k] = static_cast<float>(to[k]);
    }
    tone_.set_design(BiquadDesign{BiquadType::Lowpass, target_.tone_hz, 0.70710678f, 0.0f}, ramp_total_);
    control_left_ = 0;
}

void FeedbackDelayNetwork::update_controls() noexcept {
    const auto fraction = [this](std::uint32_t done) {
        return ramp_total_ == 0u ? 1.0f : std::min(1.0f, static_cast<float>(done) / static_cast<float>(ramp_total_));
    };
    const float r = fraction(ramp_done_);
    const float next = fraction(ramp_done_ + kControlSamples);
    constexpr float kPerSample = 1.0f / static_cast<float>(kControlSamples);
    current_.rt60_low = lerp(from_.rt60_low, target_.rt60_low, r);
    current_.rt60_high = lerp(from_.rt60_high, target_.rt60_high, r);
    current_.crossover_hz = lerp(from_.crossover_hz, target_.crossover_hz, r);
    current_.size = lerp(from_.size, target_.size, r);
    current_.predelay_ms = lerp(from_.predelay_ms, target_.predelay_ms, r);
    current_.tone_hz = lerp(from_.tone_hz, target_.tone_hz, r);
    current_.wet = lerp(from_.wet, target_.wet, r);
    const double fs = rate_;
    const double c = 1.0 / std::tan(kPi * std::min(static_cast<double>(current_.crossover_hz), 0.45 * fs) / fs);
    for (std::size_t k = 0; k < kLines; ++k) {
        length_[k] = lerp(length_from_[k], length_to_[k], r);
        length_step_[k] = (lerp(length_from_[k], length_to_[k], next) - length_[k]) * kPerSample;
        const double l = length_[k];
        const double g_dc = std::pow(10.0, -3.0 * l / (fs * current_.rt60_low));
        const double g_ny = std::pow(10.0, -3.0 * l / (fs * current_.rt60_high));
        Shelf& s = shelf_[k];
        s.b0 = static_cast<float>((g_ny * c + g_dc) / (c + 1.0));
        s.b1 = static_cast<float>((g_dc - g_ny * c) / (c + 1.0));
        s.a1 = static_cast<float>((1.0 - c) / (c + 1.0));
    }
    const auto predelay_at = [&](float t) { return static_cast<float>(lerp(from_.predelay_ms, target_.predelay_ms, t) * fs / 1000.0); };
    predelay_samples_ = predelay_at(r);
    predelay_step_ = (predelay_at(next) - predelay_samples_) * kPerSample;
    constexpr float kLineShare = 0.35355339f;  // 1 / sqrt(8)
    wet_ = current_.wet * kLineShare;
    wet_step_ = (lerp(from_.wet, target_.wet, next) * kLineShare - wet_) * kPerSample;
}

void FeedbackDelayNetwork::process(const float* in, float* const* out, std::size_t n) noexcept {
    if (rate_ == 0u) {
        for (std::size_t k = 0; k < kLines; ++k) std::fill_n(out[k], n, 0.0f);
        return;
    }
    static constexpr std::array<float, kLines> kInputSign = {1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, -1.0f, 1.0f};
    const std::size_t pmask = predelay_.size() - 1u;
    for (std::size_t i = 0; i < n; ++i) {
        if (control_left_ == 0u) {
            update_controls();
            control_left_ = kControlSamples;
        }
        --control_left_;
        if (ramp_done_ < ramp_total_) ++ramp_done_;

        // The send: muffled by the tone, then the predelay (read between samples while it glides).
        predelay_[predelay_write_] = tone_.process_sample(in[i]);
        float sent = predelay_[predelay_write_];
        if (predelay_samples_ > 0.0f) {
            const float whole = std::floor(predelay_samples_);
            const float f = predelay_samples_ - whole;
            const auto back = static_cast<std::size_t>(whole);
            sent = (1.0f - f) * predelay_[(predelay_write_ - back) & pmask] + f * predelay_[(predelay_write_ - back - 1u) & pmask];
        }
        predelay_write_ = (predelay_write_ + 1u) & pmask;

        // Each line's output: its delay read between samples, through its shelf.
        std::array<float, kLines> y{};
        for (std::size_t k = 0; k < kLines; ++k) {
            const std::vector<float>& line = lines_[k];
            const std::size_t mask = line.size() - 1u;
            const float whole = std::floor(length_[k]);
            const float f = length_[k] - whole;
            const auto back = static_cast<std::size_t>(whole);
            const float d = (1.0f - f) * line[(write_[k] - back) & mask] + f * line[(write_[k] - back - 1u) & mask];
            Shelf& s = shelf_[k];
            const float v = s.b0 * d + s.z;
            s.z = flush(s.b1 * d - s.a1 * v);
            y[k] = flush(v);
            out[k][i] = y[k] * wet_;
            length_[k] += length_step_[k];
        }
        predelay_samples_ += predelay_step_;
        wet_ += wet_step_;
        // The Hadamard matrix (orthogonal: the loop keeps the energy its shelves leave), by butterflies.
        feedback_ = y;
        for (std::size_t h = 1; h < kLines; h <<= 1u) {
            for (std::size_t a = 0; a < kLines; a += h << 1u) {
                for (std::size_t b = a; b < a + h; ++b) {
                    const float p = feedback_[b], q = feedback_[b + h];
                    feedback_[b] = p + q;
                    feedback_[b + h] = p - q;
                }
            }
        }
        for (std::size_t k = 0; k < kLines; ++k) {
            std::vector<float>& line = lines_[k];
            line[write_[k]] = flush(feedback_[k] * 0.35355339f + kInputSign[k] * sent);
            write_[k] = (write_[k] + 1u) & (line.size() - 1u);
        }
    }
}

float FeedbackDelayNetwork::most_loop_gain() const noexcept {
    float most = 0.0f;
    for (const Shelf& s : shelf_) {
        const float dc = (s.b0 + s.b1) / (1.0f + s.a1);
        const float ny = (s.b0 - s.b1) / (1.0f - s.a1);
        most = std::max({most, std::fabs(dc), std::fabs(ny)});
    }
    return most;
}

void FeedbackDelayNetwork::clear() noexcept {
    for (auto& line : lines_) std::fill(line.begin(), line.end(), 0.0f);
    for (Shelf& s : shelf_) s.z = 0.0f;
    std::fill(predelay_.begin(), predelay_.end(), 0.0f);
    tone_.clear();
}

// ---- AD4 ----

float woodworth_itd_seconds(float azimuth_degrees, const HeadModel& head) noexcept {
    const double az = wrap_degrees(azimuth_degrees) * kPi / 180.0;
    const double lateral = std::asin(std::clamp(std::sin(az), -1.0, 1.0));
    return static_cast<float>(head.radius_m / head.speed_of_sound * (lateral + std::sin(lateral)));
}

BiquadCoefficients head_shadow(double rate, float incidence_degrees, const HeadModel& head) noexcept {
    const double theta = std::isfinite(incidence_degrees) ? std::clamp(static_cast<double>(incidence_degrees), 0.0, 180.0) : 90.0;
    const double alpha = 1.05 + 0.95 * std::cos(theta / 150.0 * kPi);
    const double w0 = head.speed_of_sound / head.radius_m;
    const double fs = rate;
    BiquadCoefficients c;
    c.b0 = static_cast<float>((w0 + alpha * fs) / (w0 + fs));
    c.b1 = static_cast<float>((w0 - alpha * fs) / (w0 + fs));
    c.a1 = static_cast<float>((w0 - fs) / (w0 + fs));
    return c;
}

float ear_incidence_degrees(float azimuth_degrees, bool right_ear) noexcept {
    return std::fabs(wrap_degrees(azimuth_degrees - (right_ear ? 90.0f : -90.0f)));
}

void BinauralPanner::configure(std::uint32_t rate, float azimuth_degrees, const HeadModel& head) {
    rate_ = std::max(rate, 8000u);
    head_ = head;
    const auto most = static_cast<std::size_t>(std::ceil(0.0015 * rate_)) + 8u;
    left_delay_.configure(most);
    right_delay_.configure(most);
    azimuth_ = wrap_degrees(azimuth_degrees);
    const float itd = woodworth_itd_seconds(azimuth_, head_) * static_cast<float>(rate_);
    left_delay_.set_delay(1.0f + std::max(itd, 0.0f), 0u);
    right_delay_.set_delay(1.0f + std::max(-itd, 0.0f), 0u);
    (void)left_shadow_.reset(head_shadow(rate_, ear_incidence_degrees(azimuth_, false), head_));
    (void)right_shadow_.reset(head_shadow(rate_, ear_incidence_degrees(azimuth_, true), head_));
}

void BinauralPanner::set_azimuth(float azimuth_degrees) noexcept {
    if (rate_ == 0u) return;
    azimuth_ = wrap_degrees(azimuth_degrees);
    const auto ramp = static_cast<std::uint32_t>(std::lround(kRampSeconds * rate_));
    const float itd = woodworth_itd_seconds(azimuth_, head_) * static_cast<float>(rate_);
    left_delay_.set_delay(1.0f + std::max(itd, 0.0f), ramp);
    right_delay_.set_delay(1.0f + std::max(-itd, 0.0f), ramp);
    (void)left_shadow_.set_target(head_shadow(rate_, ear_incidence_degrees(azimuth_, false), head_), ramp);
    (void)right_shadow_.set_target(head_shadow(rate_, ear_incidence_degrees(azimuth_, true), head_), ramp);
}

void BinauralPanner::process(const float* in, float* left, float* right, std::size_t n) noexcept {
    constexpr float kHalfPower = 0.70710678f;
    for (std::size_t i = 0; i < n; ++i) {
        const float x = finite_or_zero(in[i]);
        left[i] += kHalfPower * left_shadow_.process_sample(left_delay_.process_sample(x));
        right[i] += kHalfPower * right_shadow_.process_sample(right_delay_.process_sample(x));
    }
}

void BinauralPanner::clear() noexcept {
    left_delay_.clear();
    right_delay_.clear();
    left_shadow_.clear();
    right_shadow_.clear();
}

void HeadphoneRenderer::configure(std::uint32_t rate, const HeadModel& head) {
    for (std::size_t k = 0; k < panners_.size(); ++k) panners_[k].configure(rate, kAzimuths[k], head);
}

void HeadphoneRenderer::process(const float* const* buses, float* left, float* right, std::size_t n) noexcept {
    std::fill_n(left, n, 0.0f);
    std::fill_n(right, n, 0.0f);
    for (std::size_t k = 0; k < panners_.size(); ++k) panners_[k].process(buses[k], left, right, n);
}

void HeadphoneRenderer::clear() noexcept {
    for (BinauralPanner& p : panners_) p.clear();
}

std::span<const float> speaker_azimuths(SpeakerSet set) noexcept {
    static constexpr std::array<float, 2> kStereo = {-30.0f, 30.0f};
    static constexpr std::array<float, 5> k51 = {-30.0f, 30.0f, 0.0f, -110.0f, 110.0f};
    static constexpr std::array<float, 7> k71 = {-30.0f, 30.0f, 0.0f, -90.0f, 90.0f, -150.0f, 150.0f};
    switch (set) {
    case SpeakerSet::Stereo: return kStereo;
    case SpeakerSet::Surround51: return k51;
    case SpeakerSet::Surround71: return k71;
    }
    return kStereo;
}

void vbap_gains(SpeakerSet set, float azimuth_degrees, float* out) noexcept {
    const std::span<const float> spk = speaker_azimuths(set);
    std::fill_n(out, spk.size(), 0.0f);
    float az = wrap_degrees(azimuth_degrees);
    if (set == SpeakerSet::Stereo) {
        if (std::fabs(az) > 90.0f) az = std::copysign(180.0f - std::fabs(az), az);
        az = std::clamp(az, -30.0f, 30.0f);
    }
    // The speakers in order round the circle; the pair whose arc (going right) holds the source.
    std::array<std::size_t, 8> order{};
    for (std::size_t k = 0; k < spk.size(); ++k) order[k] = k;
    std::sort(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(spk.size()),
              [&](std::size_t a, std::size_t b) { return spk[a] < spk[b]; });
    for (std::size_t j = 0; j < spk.size(); ++j) {
        const std::size_t a = order[j];
        const std::size_t b = order[(j + 1u) % spk.size()];
        const float from = spk[a];
        float arc = spk[b] - from;
        if (arc <= 0.0f) arc += 360.0f;
        float into = az - from;
        if (into < 0.0f) into += 360.0f;
        if (into > arc) continue;
        if (into == 0.0f) {
            out[a] = 1.0f;
            return;
        }
        const double p[2] = {std::sin(az * kPi / 180.0), std::cos(az * kPi / 180.0)};
        const double l1[2] = {std::sin(from * kPi / 180.0), std::cos(from * kPi / 180.0)};
        const double l2[2] = {std::sin(spk[b] * kPi / 180.0), std::cos(spk[b] * kPi / 180.0)};
        const double det = l1[0] * l2[1] - l1[1] * l2[0];
        double g1 = (p[0] * l2[1] - p[1] * l2[0]) / det;
        double g2 = (p[1] * l1[0] - p[0] * l1[1]) / det;
        g1 = std::max(g1, 0.0);
        g2 = std::max(g2, 0.0);
        const double norm = std::sqrt(g1 * g1 + g2 * g2);
        out[a] = static_cast<float>(g1 / norm);
        out[b] = static_cast<float>(g2 / norm);
        return;
    }
}

// ---- AD6 ----

void FoldDown::configure(std::uint32_t rate, float lfe_gain) noexcept {
    lfe_gain_ = std::isfinite(lfe_gain) ? std::clamp(lfe_gain, 0.0f, 4.0f) : 0.0f;
    lfe_lowpass_.configure(std::max(rate, 8000u), kLfeCrossoverHz);
}

void FoldDown::process(const float* const* ch, float* left, float* right, std::size_t n) noexcept {
    const auto at = [](const float* p, std::size_t i) { return p != nullptr ? finite_or_zero(p[i]) : 0.0f; };
    for (std::size_t i = 0; i < n; ++i) {
        const float c = kCentre * at(ch[2], i);
        float lfe = 0.0f;
        if (ch[3] != nullptr && lfe_gain_ > 0.0f) lfe = lfe_gain_ * lfe_lowpass_.process_sample(at(ch[3], i));
        left[i] = at(ch[0], i) + c + kSurround * (at(ch[4], i) + at(ch[6], i)) + lfe;
        right[i] = at(ch[1], i) + c + kSurround * (at(ch[5], i) + at(ch[7], i)) + lfe;
    }
}

void FoldDown::clear() noexcept { lfe_lowpass_.clear(); }

void LowFrequencyFeed::configure(std::uint32_t rate) noexcept { lowpass_.configure(std::max(rate, 8000u), 120.0); }

void LowFrequencyFeed::process(const float* const* buses, float* lfe, std::size_t n) noexcept {
    for (std::size_t i = 0; i < n; ++i) {
        float sum = 0.0f;
        for (std::size_t k = 0; k < 5u; ++k) sum += finite_or_zero(buses[k][i]);
        lfe[i] = kLevel * lowpass_.process_sample(sum);
    }
}

}  // namespace galaxy::audio
