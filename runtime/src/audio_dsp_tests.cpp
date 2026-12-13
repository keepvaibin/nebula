// SPDX-License-Identifier: GPL-3.0-only
// Tests of the native sound path's signal processing (audio_dsp.h, AD1/AD4/AD5/AD6/AD7): impulse stability, frequency
// response, ramps with no click, NaN and denormal immunity, and the whole chain under -1 dBTP through the output's
// true-peak limiter.
#include "galaxy/audio_dsp.h"
#include "galaxy/audio_limiter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <numeric>
#include <random>
#include <tuple>
#include <vector>

using namespace galaxy::audio;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr std::uint32_t kRate = 48000u;
int failures = 0;

void expect(bool condition, const char* what, double value = 0.0) {
    if (!condition) {
        std::printf("FAIL: %s (%g)\n", what, value);
        ++failures;
    }
}

double db(double ratio) { return 20.0 * std::log10(std::max(ratio, 1e-30)); }

bool subnormal(float v) { return std::fpclassify(v) == FP_SUBNORMAL; }

double rms(const std::vector<float>& x, std::size_t from, std::size_t to) {
    double s = 0.0;
    for (std::size_t i = from; i < to; ++i) s += static_cast<double>(x[i]) * x[i];
    return std::sqrt(s / static_cast<double>(std::max<std::size_t>(to - from, 1u)));
}

std::vector<float> sine(double hz, std::size_t n, double amplitude = 1.0, std::uint32_t rate = kRate) {
    std::vector<float> x(n);
    for (std::size_t i = 0; i < n; ++i) x[i] = static_cast<float>(amplitude * std::sin(2.0 * kPi * hz * static_cast<double>(i) / rate));
    return x;
}

// The steady RMS of a biquad's output for a sine of `hz`, over its input's.
double measured_gain(RampedBiquad filter, double hz) {
    const std::vector<float> in = sine(hz, kRate);
    std::vector<float> out = in;
    filter.process(out.data(), out.size());
    return rms(out, kRate / 2u, kRate) / rms(in, kRate / 2u, kRate);
}

// The largest second difference from `from` on: a click (a jump in level or slope) stands far above a tone's own curve.
float most_curve(const std::vector<float>& x, std::size_t from) {
    float most = 0.0f;
    for (std::size_t i = std::max<std::size_t>(from, 2u); i < x.size(); ++i) {
        most = std::max(most, std::fabs(x[i] - 2.0f * x[i - 1u] + x[i - 2u]));
    }
    return most;
}

// The largest step between neighbouring samples from `from` on.
float most_step(const std::vector<float>& x, std::size_t from) {
    float most = 0.0f;
    for (std::size_t i = std::max<std::size_t>(from, 1u); i < x.size(); ++i) most = std::max(most, std::fabs(x[i] - x[i - 1u]));
    return most;
}

// An independent true-peak meter: 4x by a 64-tap-a-phase Kaiser-windowed sinc (twice the limiter's taps).
double true_peak(const std::vector<float>& samples, std::size_t channels, std::size_t channel, std::size_t from) {
    constexpr int kTaps = 64;
    constexpr std::uint32_t kFactor = 4u;
    const auto bessel_i0 = [](double x) {
        double sum = 1.0, term = 1.0;
        for (int k = 1; k < 50; ++k) {
            term *= (x / (2.0 * k)) * (x / (2.0 * k));
            sum += term;
        }
        return sum;
    };
    std::array<std::array<double, kTaps>, kFactor> phases{};
    for (std::uint32_t p = 0; p < kFactor; ++p) {
        for (int k = 0; k < kTaps; ++k) {
            const double t = k - (kTaps / 2 - 1) - static_cast<double>(p) / kFactor;
            const double s = std::abs(t) < 1e-12 ? 1.0 : std::sin(kPi * t) / (kPi * t);
            const double edge = t / (kTaps / 2.0);
            phases[p][static_cast<std::size_t>(k)] =
                std::abs(edge) < 1.0 ? s * bessel_i0(10.0 * std::sqrt(1.0 - edge * edge)) / bessel_i0(10.0) : 0.0;
        }
    }
    const std::size_t frames = samples.size() / channels;
    double most = 0.0;
    for (std::size_t c = from + kTaps; c + kTaps < frames; ++c) {
        for (std::uint32_t p = 0; p < kFactor; ++p) {
            double sum = 0.0;
            for (int k = 0; k < kTaps; ++k) {
                sum += phases[p][static_cast<std::size_t>(k)] * samples[(c - (kTaps / 2 - 1) + static_cast<std::size_t>(k)) * channels + channel];
            }
            most = std::max(most, std::abs(sum));
        }
    }
    return most;
}

// ---- AD5 ----

void test_biquad_designs() {
    RampedBiquad lp;
    expect(lp.reset(biquad_lowpass(kRate, 1000.0, 0.70710678)), "a low-pass is stable");
    expect(std::fabs(db(measured_gain(lp, 100.0))) < 0.1, "AD5: a 1 kHz low-pass passes 100 Hz", db(measured_gain(lp, 100.0)));
    expect(std::fabs(db(measured_gain(lp, 1000.0)) + 3.01) < 0.1, "AD5: -3 dB at its corner (Butterworth Q)", db(measured_gain(lp, 1000.0)));
    expect(db(measured_gain(lp, 10000.0)) < -38.0, "AD5: and -40 dB a decade above", db(measured_gain(lp, 10000.0)));
    RampedBiquad hp;
    (void)hp.reset(biquad_highpass(kRate, 1000.0, 0.70710678));
    expect(db(measured_gain(hp, 100.0)) < -38.0 && std::fabs(db(measured_gain(hp, 10000.0))) < 0.2, "AD5: the high-pass mirrors it");
    const BiquadCoefficients peak = biquad_peaking(kRate, 2000.0, 1.0, 6.0);
    expect(std::fabs(db(biquad_magnitude(peak, kRate, 2000.0)) - 6.0) < 0.01, "AD5: a +6 dB peak is +6 dB at its centre");
    expect(std::fabs(db(biquad_magnitude(peak, kRate, 50.0))) < 0.1, "AD5: and flat far from it");
    const BiquadCoefficients high = biquad_high_shelf(kRate, 4000.0, 6.0);
    expect(std::fabs(db(biquad_magnitude(high, kRate, 20000.0)) - 6.0) < 0.3, "AD5: a high shelf lifts the top",
           db(biquad_magnitude(high, kRate, 20000.0)));
    const BiquadCoefficients low = biquad_low_shelf(kRate, 200.0, -12.0);
    expect(std::fabs(db(biquad_magnitude(low, kRate, 20.0)) + 12.0) < 0.3, "AD5: a low shelf cuts the bottom",
           db(biquad_magnitude(low, kRate, 20.0)));
    expect(std::fabs(db(biquad_magnitude(low, kRate, 10000.0))) < 0.1, "AD5: and leaves the top");
    BiquadCoefficients unstable = biquad_lowpass(kRate, 1000.0, 0.7);
    unstable.a2 = 1.0f;
    expect(!biquad_stable(unstable), "AD5: a pole on the unit circle is not stable");
    RampedBiquad keep;
    (void)keep.reset(biquad_lowpass(kRate, 500.0, 0.7));
    expect(!keep.set_target(unstable, 64u) && keep.target() == biquad_lowpass(kRate, 500.0, 0.7),
           "AD5: an unstable target is refused, the filter kept");
}

// The coefficients move a step a sample, each step a set inside the stability triangle; a sweep of the corner glides.
void test_coefficient_ramp() {
    const BiquadCoefficients from = biquad_lowpass(kRate, 200.0, 0.7071);
    const BiquadCoefficients to = biquad_lowpass(kRate, 8000.0, 0.7071);
    RampedBiquad f;
    (void)f.reset(from);
    expect(f.set_target(to, 480u), "a stable target is taken");
    for (int i = 0; i < 240; ++i) (void)f.process_sample(0.0f);
    const BiquadCoefficients mid = f.current();
    expect(f.ramp_left() == 240u, "AD5: halfway through the ramp, 240 samples remain", f.ramp_left());
    expect(std::fabs(mid.a1 - 0.5f * (from.a1 + to.a1)) < 1e-4f && std::fabs(mid.b0 - 0.5f * (from.b0 + to.b0)) < 1e-4f,
           "AD5: halfway, every coefficient halfway (a straight line, a step a sample)", mid.a1);
    expect(biquad_stable(mid), "AD5: every set on the way is stable (the triangle is convex)");
    for (int i = 0; i < 240; ++i) (void)f.process_sample(0.0f);
    expect(f.current() == to && f.ramp_left() == 0u, "AD5: the ramp ends on the target exactly");

    // A 1 kHz sine through a low-pass whose corner moves 200 Hz -> 8 kHz over 50 ms. The straight line of
    // coefficients passes through filters of neither end and swells the tone; the design ramp moves the gain from
    // one end's to the other's and never past.
    const std::vector<float> in = sine(1000.0, kRate / 2u, 0.5);
    const auto peak_after = [](const std::vector<float>& o, std::size_t from) {
        float m = 0.0f;
        for (std::size_t i = from; i < o.size(); ++i) m = std::max(m, std::fabs(o[i]));
        return m;
    };
    std::vector<float> straight(in.size()), smooth(in.size());
    RampedBiquad line;
    (void)line.reset(from);
    SmoothBiquad design;
    design.configure(kRate, BiquadDesign{BiquadType::Lowpass, 200.0f, 0.7071f, 0.0f});
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (i == 12000u) {
            (void)line.set_target(to, 2400u);
            design.set_design(BiquadDesign{BiquadType::Lowpass, 8000.0f, 0.7071f, 0.0f}, 2400u);
        }
        straight[i] = line.process_sample(in[i]);
        smooth[i] = design.process_sample(in[i]);
        if (i == 12000u + 1200u) {
            expect(std::fabs(design.design().hz - 1264.9f) < 40.0f, "AD5: halfway through a design ramp the corner is at the geometric mean",
                   design.design().hz);
            expect(design.ramp_left() == 1199u, "AD5: and half the ramp is left", design.ramp_left());
        }
    }
    expect(peak_after(straight, 11000u) > 0.75f, "the straight line between far designs swells the tone (why designs ramp)",
           peak_after(straight, 11000u));
    expect(peak_after(smooth, 11000u) <= 0.5f * 1.01f, "AD5: a design ramp never swells past the louder end", peak_after(smooth, 11000u));
    expect(design.design() == design.target() && design.ramp_left() == 0u, "AD5: the design ramp ends on its target");

    // A peaking filter at the tone's frequency taken from +12 dB to -12 dB: ramped, no step between samples beyond the
    // louder steady tone's; at once, the tone's level jumps between two samples (a click).
    const std::vector<float> tone = sine(1000.0, kRate / 2u, 0.25);
    const auto run = [&](std::uint32_t ramp) {
        SmoothBiquad g;
        g.configure(kRate, BiquadDesign{BiquadType::Peaking, 1000.0f, 1.0f, 12.0f});
        std::vector<float> out(tone.size());
        for (std::size_t i = 0; i < tone.size(); ++i) {
            if (i == 12011u) g.set_design(BiquadDesign{BiquadType::Peaking, 1000.0f, 1.0f, -12.0f}, ramp);
            out[i] = g.process_sample(tone[i]);
        }
        return out;
    };
    const std::vector<float> ramped = run(480u);
    const float loud = most_curve(std::vector<float>(ramped.begin() + 6000, ramped.begin() + 12000), 0u);
    const float during = most_curve(std::vector<float>(ramped.begin() + 12000, ramped.begin() + 13000), 0u);
    // A level falling 24 dB in 10 ms bends the tone a few percent more than a steady one (the envelope's slope times the
    // tone's); a click is several times it.
    expect(during <= loud * 1.1f, "AD5: a ramped change of gain adds no click", during / loud);
    const std::vector<float> sudden = run(0u);
    const float jump = most_curve(std::vector<float>(sudden.begin() + 12000, sudden.begin() + 12100), 0u);
    expect(jump > loud * 3.0f, "the same change at once jumps (the click the ramp prevents)", jump / loud);
}

// ---- AD1 ----

void test_fdn_delays_mutually_prime() {
    bool coprime = true, scaled = true;
    for (std::uint32_t rate : {8000u, 32000u, 44100u, 48000u, 96000u, 192000u}) {
        for (float size : {0.5f, 1.0f, 1.37f, 2.0f}) {
            const auto d = FeedbackDelayNetwork::line_delays(rate, size);
            for (std::size_t a = 0; a < d.size(); ++a) {
                for (std::size_t b = a + 1u; b < d.size(); ++b) coprime = coprime && std::gcd(d[a], d[b]) == 1u;
                const double want = FeedbackDelayNetwork::kBaseMs[a] * rate / 1000.0 * size;
                scaled = scaled && d[a] >= want && d[a] < want * 1.02 + 60.0;
            }
        }
    }
    expect(coprime, "AD1: every pair of line delays is mutually prime, at every rate and size");
    expect(scaled, "AD1: each delay is its base length scaled to the rate and size (the next free prime)");
}

// The broadband impulse response's energy, summed over the lines, in blocks of `block` samples.
std::vector<double> fdn_energy(FeedbackDelayNetwork& fdn, std::size_t seconds_x10, std::size_t block, float* most_abs = nullptr,
                               bool* any_subnormal = nullptr) {
    const std::size_t n = kRate * seconds_x10 / 10u;
    std::vector<float> in(n, 0.0f);
    in[0] = 1.0f;
    std::array<std::vector<float>, 8> lines;
    std::array<float*, 8> out{};
    for (std::size_t k = 0; k < 8u; ++k) {
        lines[k].assign(n, 0.0f);
        out[k] = lines[k].data();
    }
    fdn.process(in.data(), out.data(), n);
    std::vector<double> energy(n / block, 0.0);
    for (std::size_t k = 0; k < 8u; ++k) {
        for (std::size_t i = 0; i < energy.size() * block; ++i) {
            energy[i / block] += static_cast<double>(lines[k][i]) * lines[k][i];
            if (most_abs != nullptr) *most_abs = std::max(*most_abs, std::fabs(lines[k][i]));
            if (any_subnormal != nullptr && subnormal(lines[k][i])) *any_subnormal = true;
        }
    }
    return energy;
}

// T60 from Schroeder's backward integral: the -5 to -35 dB slope, times two.
double schroeder_t60(const std::vector<double>& energy, double block_seconds) {
    std::vector<double> tail(energy.size());
    double sum = 0.0;
    for (std::size_t i = energy.size(); i-- > 0;) tail[i] = sum += energy[i];
    const double top = tail[0];
    double t5 = -1.0, t35 = -1.0;
    for (std::size_t i = 0; i < tail.size(); ++i) {
        const double level = 10.0 * std::log10(tail[i] / top);
        if (t5 < 0.0 && level <= -5.0) t5 = static_cast<double>(i) * block_seconds;
        if (t35 < 0.0 && level <= -35.0) t35 = static_cast<double>(i) * block_seconds;
    }
    return (t35 - t5) * 2.0;
}

void test_fdn_stability_and_decay() {
    for (SpaceChoice space : {SpaceChoice::Observatory, SpaceChoice::Underwater, SpaceChoice::Cave, SpaceChoice::OpenSpace}) {
        FeedbackDelayNetwork fdn;
        fdn.configure(kRate, space_preset(space));
        expect(fdn.most_loop_gain() < 1.0f, "AD1: every line's loop gain is under 1 at every frequency", fdn.most_loop_gain());
        float most = 0.0f;
        bool sub = false;
        const SpaceParams p = space_preset(space);
        const auto seconds_x10 = static_cast<std::size_t>(std::ceil(p.rt60_low * 1.5f * 10.0f)) + 3u;
        const std::vector<double> e = fdn_energy(fdn, seconds_x10, 480u, &most, &sub);
        const double first = *std::max_element(e.begin(), e.begin() + 20);
        const double last = e.back();
        expect(last < first * 1e-6, "AD1: an impulse dies away (60 dB down by 1.5 low-frequency rt60s)", 10.0 * std::log10(last / first));
        expect(most < 1.0f, "AD1: no line ever exceeds the impulse", most);
        expect(!sub, "AD7: the tail never runs in denormals");
    }
    // A flat space (the same rt60 at low and high): the measured T60 is the one asked.
    FeedbackDelayNetwork flat;
    SpaceParams p;
    p.rt60_low = p.rt60_high = 1.5f;
    p.predelay_ms = 0.0f;
    p.tone_hz = 20000.0f;
    p.wet = 1.0f;
    flat.configure(kRate, p);
    const double t60 = schroeder_t60(fdn_energy(flat, 30u, 240u), 240.0 / kRate);
    expect(std::fabs(t60 - 1.5) < 0.15, "AD1: the measured T60 is the one asked (1.5 s)", t60);
}

// Frequency-dependent damping: with lows ringing 3 s and highs 0.4 s, a second in the highs are far quieter than the lows.
void test_fdn_frequency_damping() {
    FeedbackDelayNetwork fdn;
    SpaceParams p;
    p.rt60_low = 3.0f;
    p.rt60_high = 0.4f;
    p.crossover_hz = 1500.0f;
    p.predelay_ms = 0.0f;
    p.tone_hz = 20000.0f;
    p.wet = 1.0f;
    fdn.configure(kRate, p);
    const std::size_t n = kRate * 2u;
    std::vector<float> in(n, 0.0f);
    in[0] = 1.0f;
    std::array<std::vector<float>, 8> lines;
    std::array<float*, 8> out{};
    for (std::size_t k = 0; k < 8u; ++k) {
        lines[k].assign(n, 0.0f);
        out[k] = lines[k].data();
    }
    fdn.process(in.data(), out.data(), n);
    std::vector<float> sum(n, 0.0f);
    for (std::size_t k = 0; k < 8u; ++k) {
        for (std::size_t i = 0; i < n; ++i) sum[i] += lines[k][i];
    }
    std::vector<float> lows = sum, highs = sum;
    LinkwitzRileyLowpass lp;
    lp.configure(kRate, 300.0);
    lp.process(lows.data(), n);
    RampedBiquad hp1, hp2;
    (void)hp1.reset(biquad_highpass(kRate, 6000.0, 0.7071));
    (void)hp2.reset(biquad_highpass(kRate, 6000.0, 0.7071));
    hp1.process(highs.data(), n);
    hp2.process(highs.data(), n);
    const double low_fall = db(rms(lows, kRate, kRate + 4800u) / rms(lows, 2400u, 7200u));
    const double high_fall = db(rms(highs, kRate, kRate + 4800u) / rms(highs, 2400u, 7200u));
    expect(low_fall > -30.0, "AD1: lows ringing 3 s have fallen ~20 dB a second on", low_fall);
    expect(high_fall < -80.0, "AD1: highs ringing 0.4 s have fallen far further", high_fall);
}

// A change of space ramps: a 300 Hz tone in, Open Space to Cave after 1 s. The delays glide (a Doppler bend, no jump),
// the shelves, tone and wet ramp: no step between samples past the steadier stretches either side; the target reached.
void test_fdn_ramped_parameters() {
    const std::size_t n = kRate * 4u, change = kRate;
    const std::vector<float> in = sine(300.0, n, 0.5);
    const auto run = [&](bool instant) {
        FeedbackDelayNetwork fdn;
        fdn.configure(kRate, space_preset(SpaceChoice::OpenSpace));
        std::array<std::vector<float>, 8> lines;
        std::array<float*, 8> out{};
        for (std::size_t k = 0; k < 8u; ++k) {
            lines[k].assign(n, 0.0f);
            out[k] = lines[k].data();
        }
        fdn.process(in.data(), out.data(), change);
        if (instant) {
            fdn.configure(kRate, space_preset(SpaceChoice::Cave));  // every delay and gain jumps, the lines emptied
        } else {
            fdn.set_params(space_preset(SpaceChoice::Cave));
        }
        std::array<float*, 8> rest{};
        for (std::size_t k = 0; k < 8u; ++k) rest[k] = out[k] + change;
        fdn.process(in.data() + change, rest.data(), n - change);
        expect(fdn.params().rt60_low == space_preset(SpaceChoice::Cave).rt60_low, "AD1: the new space is the target");
        return lines[0];
    };
    const auto window = [](const std::vector<float>& x, std::size_t from, std::size_t to) {
        return most_step(std::vector<float>(x.begin() + static_cast<std::ptrdiff_t>(from), x.begin() + static_cast<std::ptrdiff_t>(to)), 0u);
    };
    const std::vector<float> glide = run(false);
    const float steady = std::max(window(glide, change / 2u, change), window(glide, n - kRate, n));
    const float during = window(glide, change, change + kRate / 10u);
    expect(during <= steady * 1.2f, "AD1: a change of space glides, no click", during / steady);
    const std::vector<float> jump = run(true);
    expect(window(jump, change, change + kRate / 10u) > 0.0f, "the jumped network still sounds");
}

void test_fdn_nan_and_space_from_echoes() {
    FeedbackDelayNetwork fdn;
    fdn.configure(kRate, space_preset(SpaceChoice::Cave));
    std::vector<float> in(4800u, 0.25f);
    in[100] = std::nanf("");
    in[200] = std::numeric_limits<float>::infinity();
    std::array<std::vector<float>, 8> lines;
    std::array<float*, 8> out{};
    for (std::size_t k = 0; k < 8u; ++k) {
        lines[k].assign(in.size(), 0.0f);
        out[k] = lines[k].data();
    }
    fdn.process(in.data(), out.data(), in.size());
    bool finite = true;
    for (const auto& l : lines) finite = finite && std::all_of(l.begin(), l.end(), [](float v) { return std::isfinite(v); });
    expect(finite, "AD7: NaN or infinity in the send never reaches the network");

    const AuthoredEcho echo{0.1f, 0.5f, 1.0f, 1.0f};
    const SpaceParams p = space_from_echoes(std::span<const AuthoredEcho>(&echo, 1u));
    expect(std::fabs(p.rt60_low - 0.3f / std::log10(2.0f)) < 0.01f, "AD1: an echo line of 100 ms at gain 0.5 rings 1 s", p.rt60_low);
    expect(p.rt60_high == p.rt60_low, "AD1: a bright line keeps its highs");
    const AuthoredEcho dark{0.1f, 0.5f, 0.0f, 1.0f};
    expect(space_from_echoes(std::span<const AuthoredEcho>(&dark, 1u)).rt60_high < 0.4f, "AD1: a dark line's highs die sooner");
    const AuthoredEcho silent{0.1f, 0.5f, 1.0f, 0.0f};
    expect(space_from_echoes(std::span<const AuthoredEcho>(&silent, 1u)).rt60_low == space_preset(SpaceChoice::OpenSpace).rt60_low,
           "AD1: no line with a level: Open Space");
}

// ---- AD4 ----

void test_head_model() {
    expect(woodworth_itd_seconds(0.0f) == 0.0f, "AD4: no time difference ahead");
    const float side = woodworth_itd_seconds(90.0f);
    expect(std::fabs(side - 0.0875f / 343.0f * (static_cast<float>(kPi) / 2.0f + 1.0f)) < 1e-7f, "AD4: Woodworth's 656 us at the side", side);
    expect(woodworth_itd_seconds(-90.0f) == -side, "AD4: the left side mirrors it");
    expect(std::fabs(woodworth_itd_seconds(30.0f) - woodworth_itd_seconds(150.0f)) < 1e-7f, "AD4: front and back alike");
    const BiquadCoefficients facing = head_shadow(kRate, 0.0f);
    const BiquadCoefficients shadowed = head_shadow(kRate, 150.0f);
    expect(std::fabs(db(biquad_magnitude(facing, kRate, 1.0))) < 0.01 && std::fabs(db(biquad_magnitude(shadowed, kRate, 1.0))) < 0.01,
           "AD4: the head shadow passes the lows");
    expect(std::fabs(db(biquad_magnitude(facing, kRate, 16000.0)) - 6.0) < 1.0, "AD4: the ear facing the source +6 dB up high",
           db(biquad_magnitude(facing, kRate, 16000.0)));
    expect(db(biquad_magnitude(shadowed, kRate, 16000.0)) < -17.0, "AD4: the ear behind the head about -20 dB up high",
           db(biquad_magnitude(shadowed, kRate, 16000.0)));
    expect(ear_incidence_degrees(90.0f, true) == 0.0f && ear_incidence_degrees(90.0f, false) == 180.0f,
           "AD4: a source at the right faces the right ear, the left sees it across the head");
}

void test_fractional_delay() {
    FractionalDelay d;
    d.configure(64u);
    d.set_delay(10.25f, 0u);
    const std::vector<float> in = sine(500.0, 4800u);
    double worst = 0.0;
    for (std::size_t i = 0; i < in.size(); ++i) {
        const float y = d.process_sample(in[i]);
        if (i > 32u) {
            const double want = std::sin(2.0 * kPi * 500.0 * (static_cast<double>(i) - 10.25) / kRate);
            worst = std::max(worst, std::fabs(y - want));
        }
    }
    expect(worst < 1e-4, "AD4: a fractional delay of 10.25 samples is 10.25 samples (Lagrange)", worst);
}

// The first sample of `x` over a hundredth of its peak.
std::size_t onset(const std::vector<float>& x) {
    float peak = 0.0f;
    for (float v : x) peak = std::max(peak, std::fabs(v));
    for (std::size_t i = 0; i < x.size(); ++i) {
        if (std::fabs(x[i]) > 0.01f * peak) return i;
    }
    return x.size();
}

void test_binaural_itd_and_ild() {
    // ITD: a click from the right reaches the right ear first, Woodworth's 31.5 samples sooner at 48 kHz.
    BinauralPanner right;
    right.configure(kRate, 90.0f);
    std::vector<float> click(512u, 0.0f);
    click[16] = 1.0f;
    std::vector<float> l(512u, 0.0f), r(512u, 0.0f);
    right.process(click.data(), l.data(), r.data(), click.size());
    const double lead = static_cast<double>(onset(l)) - static_cast<double>(onset(r));
    expect(std::fabs(lead - woodworth_itd_seconds(90.0f) * kRate) < 1.5, "AD4: the far ear hears a side click the ITD later", lead);
    // Ahead: both ears the same.
    BinauralPanner ahead;
    ahead.configure(kRate, 0.0f);
    std::fill(l.begin(), l.end(), 0.0f);
    std::fill(r.begin(), r.end(), 0.0f);
    ahead.process(click.data(), l.data(), r.data(), click.size());
    expect(l == r, "AD4: a source ahead reaches both ears alike");
    // ILD: an 8 kHz tone from the right is far louder in the right ear; at 200 Hz the head hardly shadows.
    for (const auto& [hz, least, most] : {std::tuple{8000.0, 12.0, 30.0}, std::tuple{200.0, 0.0, 1.5}}) {
        BinauralPanner p;
        p.configure(kRate, 90.0f);
        const std::vector<float> tone = sine(hz, kRate / 2u, 0.5);
        std::vector<float> tl(tone.size(), 0.0f), tr(tone.size(), 0.0f);
        p.process(tone.data(), tl.data(), tr.data(), tone.size());
        const double ild = db(rms(tr, 4800u, tone.size()) / rms(tl, 4800u, tone.size()));
        expect(ild >= least && ild <= most, hz > 1000.0 ? "AD4: the head shadows the far ear up high (ILD)" : "AD4: and hardly at all down low", ild);
    }
}

void test_binaural_glides() {
    BinauralPanner p;
    p.configure(kRate, -90.0f);
    const std::vector<float> tone = sine(500.0, kRate, 0.5);
    std::vector<float> l(tone.size(), 0.0f), r(tone.size(), 0.0f);
    p.process(tone.data(), l.data(), r.data(), 24000u);
    p.set_azimuth(90.0f);
    p.process(tone.data() + 24000, l.data() + 24000, r.data() + 24000, 24000u);
    const float steady = std::max(most_step(std::vector<float>(l.begin() + 4800, l.begin() + 24000), 0u),
                                  most_step(std::vector<float>(l.end() - 9600, l.end()), 0u));
    const float during = most_step(std::vector<float>(l.begin() + 23990, l.begin() + 26000), 0u);
    expect(during <= steady * 1.1f, "AD4: a source crossing the head glides (delay and shadow ramped)", during / steady);
}

void test_vbap() {
    bool power = true, pairs = true;
    for (SpeakerSet set : {SpeakerSet::Stereo, SpeakerSet::Surround51, SpeakerSet::Surround71}) {
        const std::size_t count = speaker_azimuths(set).size();
        for (int az = -180; az <= 180; ++az) {
            std::array<float, 7> g{};
            vbap_gains(set, static_cast<float>(az), g.data());
            double sum = 0.0;
            int on = 0;
            for (std::size_t k = 0; k < count; ++k) {
                sum += static_cast<double>(g[k]) * g[k];
                on += g[k] > 0.0f ? 1 : 0;
            }
            power = power && std::fabs(sum - 1.0) < 1e-5;
            pairs = pairs && on >= 1 && on <= 2;
        }
    }
    expect(power, "AD4: VBAP keeps the power constant (squares sum to 1) all round, every set");
    expect(pairs, "AD4: at most the two speakers either side sound");
    std::array<float, 7> g{};
    vbap_gains(SpeakerSet::Surround51, -15.0f, g.data());
    expect(std::fabs(g[0] - 0.70710678f) < 1e-4f && std::fabs(g[2] - 0.70710678f) < 1e-4f, "AD4: halfway from left to centre: equal power");
    vbap_gains(SpeakerSet::Surround71, 150.0f, g.data());
    expect(g[6] == 1.0f, "AD4: at a speaker, that speaker alone");
    vbap_gains(SpeakerSet::Stereo, 150.0f, g.data());
    expect(g[1] == 1.0f && g[0] == 0.0f, "AD4: on stereo a source behind on the right plays from the right");
    vbap_gains(SpeakerSet::Surround51, 180.0f, g.data());
    expect(std::fabs(g[3] - g[4]) < 1e-5f && g[3] > 0.7f, "AD4: straight behind on 5.1: both surrounds alike");
}

// ---- AD6 ----

void test_fold_down() {
    FoldDown fold;
    fold.configure(kRate);
    const std::size_t n = 4u;
    const std::vector<float> one(n, 1.0f), zero(n, 0.0f);
    std::vector<float> l(n), r(n);
    const auto run = [&](std::size_t channel, FoldDown& f) {
        std::array<const float*, 8> ch{zero.data(), zero.data(), zero.data(), nullptr, zero.data(), zero.data(), nullptr, nullptr};
        ch[channel] = one.data();
        f.process(ch.data(), l.data(), r.data(), n);
    };
    run(0u, fold);
    expect(l[0] == 1.0f && r[0] == 0.0f, "AD6: the left folds to the left as it is");
    run(2u, fold);
    expect(std::fabs(l[0] - 0.70710678f) < 1e-6f && l[0] == r[0], "AD6: the centre to both at -3 dB (BS.775)");
    run(4u, fold);
    expect(std::fabs(l[0] - 0.70710678f) < 1e-6f && r[0] == 0.0f, "AD6: the left surround to the left at -3 dB");
    run(6u, fold);
    expect(std::fabs(l[0] - 0.70710678f) < 1e-6f, "AD6: 7.1's back left to the left at -3 dB");
    run(3u, fold);
    expect(l[0] == 0.0f, "AD6: BS.775 leaves the low-frequency channel out by default");
    // With the low-frequency channel kept: its 120 Hz low-pass passes 30 Hz and stops 1 kHz.
    for (const auto& [hz, lo, hi] : {std::tuple{30.0, -0.5, 0.2}, std::tuple{1000.0, -400.0, -60.0}}) {
        FoldDown keep;
        keep.configure(kRate, 1.0f);
        const std::vector<float> tone = sine(hz, kRate);
        std::vector<float> tl(tone.size()), tr(tone.size());
        std::array<const float*, 8> ch{zero.data(), zero.data(), zero.data(), tone.data(), zero.data(), zero.data(), nullptr, nullptr};
        std::vector<float> z(tone.size(), 0.0f);
        ch = {z.data(), z.data(), z.data(), tone.data(), z.data(), z.data(), nullptr, nullptr};
        keep.process(ch.data(), tl.data(), tr.data(), tone.size());
        const double gain = db(rms(tl, kRate / 2u, kRate) / rms(tone, kRate / 2u, kRate));
        expect(gain >= lo && gain <= hi, hz < 100.0 ? "AD6: the low-frequency channel's low-pass passes 30 Hz" : "AD6: and stops 1 kHz", gain);
    }
    LowFrequencyFeed feed;
    feed.configure(kRate);
    const std::vector<float> low = sine(40.0, kRate, 0.2);
    std::array<const float*, 5> buses{low.data(), low.data(), low.data(), low.data(), low.data()};
    std::vector<float> lfe(low.size());
    feed.process(buses.data(), lfe.data(), low.size());
    expect(std::fabs(db(rms(lfe, kRate / 2u, kRate) / (5.0 * rms(low, kRate / 2u, kRate))) + 10.0) < 0.5,
           "AD6: the subwoofer feed is the buses' lows at -10 dB");
}

// ---- AD7 ----

void test_nan_and_denormals_everywhere() {
    std::vector<float> in(kRate * 4u, 0.0f);
    in[0] = 1.0f;
    in[10] = std::nanf("");
    in[11] = -std::numeric_limits<float>::infinity();
    in[12] = 1e-39f;  // a subnormal in
    RampedBiquad f;
    (void)f.reset(biquad_peaking(kRate, 100.0, 8.0, 12.0));
    LinkwitzRileyLowpass lr;
    lr.configure(kRate, 120.0);
    BinauralPanner p;
    p.configure(kRate, 40.0f);
    bool finite = true, sub = false;
    std::vector<float> l(1u), r(1u);
    for (float x : in) {
        const float a = f.process_sample(x);
        const float b = lr.process_sample(x);
        l[0] = r[0] = 0.0f;
        p.process(&x, l.data(), r.data(), 1u);
        for (float v : {a, b, l[0], r[0]}) {
            finite = finite && std::isfinite(v);
            sub = sub || subnormal(v);
        }
    }
    expect(finite, "AD7: NaN and infinity in never come out (biquad, crossover, head)");
    expect(!sub, "AD7: no output runs in denormals as a resonant tail dies over 4 s");
}

// The whole native chain, as loud as the game can drive it, through the output's limiter: under -1 dBTP.
void test_chain_through_limiter() {
    // The mix the native path gets is band-limited (the sound data is made at 32 kHz, the mixer's kernels cut at its
    // 16 kHz); the limiter's contract is the audible band (audio_limiter_tests: to 0.8 of Nyquist). The noise here is
    // band-limited the same way: twelfth-order Butterworth at 14 kHz.
    std::mt19937 rng(11u);
    std::normal_distribution<float> noise(0.0f, 0.9f);
    const std::size_t n = kRate * 3u;
    std::vector<float> shaped(n);
    for (float& v : shaped) v = noise(rng);
    for (int stage = 0; stage < 6; ++stage) {
        static constexpr std::array<double, 6> kQ = {0.50431, 0.54119, 0.63024, 0.82134, 1.3066, 3.8306};
        RampedBiquad band;
        (void)band.reset(biquad_lowpass(kRate, 14000.0, kQ[static_cast<std::size_t>(stage)]));
        band.process(shaped.data(), n);
    }
    std::array<std::vector<float>, 5> buses;
    for (auto& b : buses) b.assign(n, 0.0f);
    for (std::size_t i = 0; i < n; ++i) {
        const float shared = shaped[i];
        const float boom = 1.5f * static_cast<float>(std::sin(2.0 * kPi * 55.0 * static_cast<double>(i) / kRate));
        for (std::size_t k = 0; k < 5u; ++k) buses[k][i] = shared + boom;
    }
    // The reverb's eight lines placed by VBAP on the five buses, at full wet in the Cave.
    FeedbackDelayNetwork fdn;
    SpaceParams cave = space_preset(SpaceChoice::Cave);
    cave.wet = 1.0f;
    fdn.configure(kRate, cave);
    std::array<std::vector<float>, 8> lines;
    std::array<float*, 8> out{};
    for (std::size_t k = 0; k < 8u; ++k) {
        lines[k].assign(n, 0.0f);
        out[k] = lines[k].data();
    }
    fdn.process(buses[2].data(), out.data(), n);
    static constexpr std::array<float, 8> kLineAzimuths = {-20.0f, 20.0f, -60.0f, 60.0f, -100.0f, 100.0f, -150.0f, 150.0f};
    for (std::size_t k = 0; k < 8u; ++k) {
        std::array<float, 5> g{};
        vbap_gains(SpeakerSet::Surround51, kLineAzimuths[k], g.data());
        for (std::size_t b = 0; b < 5u; ++b) {
            for (std::size_t i = 0; i < n; ++i) buses[b][i] += g[b] * lines[k][i];
        }
    }
    const std::array<const float*, 5> bus_ptrs{buses[0].data(), buses[1].data(), buses[2].data(), buses[3].data(), buses[4].data()};
    for (int form = 0; form < 2; ++form) {
        std::vector<float> l(n), r(n);
        if (form == 0) {
            HeadphoneRenderer hp;
            hp.configure(kRate);
            hp.process(bus_ptrs.data(), l.data(), r.data(), n);
        } else {
            FoldDown fold;
            fold.configure(kRate);
            const std::array<const float*, 8> ch{bus_ptrs[0], bus_ptrs[1], bus_ptrs[2], nullptr, bus_ptrs[3], bus_ptrs[4], nullptr, nullptr};
            fold.process(ch.data(), l.data(), r.data(), n);
        }
        std::vector<float> stereo(n * 2u);
        double in_peak = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            stereo[i * 2u] = l[i];
            stereo[i * 2u + 1u] = r[i];
            in_peak = std::max({in_peak, std::fabs(static_cast<double>(l[i])), std::fabs(static_cast<double>(r[i]))});
        }
        TruePeakLimiter limiter;
        limiter.configure(2u, kRate);
        for (std::size_t at = 0; at < n; at += 480u) limiter.process(stereo.data() + at * 2u, std::min<std::size_t>(480u, n - at));
        const double peak = std::max(true_peak(stereo, 2u, 0u, 4800u), true_peak(stereo, 2u, 1u, 4800u));
        expect(in_peak > 4.0, "the chain is driven far past full scale", in_peak);
        expect(db(peak) <= -1.0 + 1e-3, form == 0 ? "AD7: headphones: DSP -> limiter under -1 dBTP" : "AD7: speakers: DSP -> limiter under -1 dBTP",
               db(peak));
        expect(std::all_of(stereo.begin(), stereo.end(), [](float v) { return std::isfinite(v); }), "AD7: and every sample finite");
    }
}

}  // namespace

int main() {
    test_biquad_designs();
    test_coefficient_ramp();
    test_fdn_delays_mutually_prime();
    test_fdn_stability_and_decay();
    test_fdn_frequency_damping();
    test_fdn_ramped_parameters();
    test_fdn_nan_and_space_from_echoes();
    test_head_model();
    test_fractional_delay();
    test_binaural_itd_and_ild();
    test_binaural_glides();
    test_vbap();
    test_fold_down();
    test_nan_and_denormals_everywhere();
    test_chain_through_limiter();
    if (failures != 0) {
        std::printf("audio dsp: %d failed\n", failures);
        return 1;
    }
    std::printf("audio dsp: all passed\n");
    return 0;
}
