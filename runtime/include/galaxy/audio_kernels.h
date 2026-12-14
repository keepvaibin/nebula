// The windowed-sinc kernels the host's sound is read through (AU6): the game's voices (audio_mixer.h) and the mods'
// sounds and streams (luma_audio.cpp) take the same voice kernels, and the movie's sound its own. Whole in this
// header, so every host that reads sound links them, with or without the game's mixer (the native game's host links
// luma_audio.cpp alone).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>
#include <cstdint>
#include <vector>

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#elif defined(__ARM_NEON) || defined(_M_ARM64)
#include <arm_neon.h>
#endif

namespace galaxy::audio {

namespace kernels_detail {

inline constexpr double kPi = 3.14159265358979323846;

// The modified Bessel function of the first kind, order 0 (the Kaiser window's), by its series.
[[nodiscard]] inline double bessel_i0(double x) noexcept {
    double sum = 1.0;
    double term = 1.0;
    for (int k = 1; k < 40; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
    }
    return sum;
}

}  // namespace kernels_detail

// The sum of a[k] b[k], k < n, n a multiple of 4: four running sums, added at the end in one order on every processor.
[[nodiscard]] inline float dot4(const float* a, const float* b, std::uint32_t n) noexcept {
#if defined(__SSE2__) || defined(_M_X64)
    __m128 sum = _mm_setzero_ps();
    for (std::uint32_t k = 0; k < n; k += 4u) {
        sum = _mm_add_ps(sum, _mm_mul_ps(_mm_loadu_ps(a + k), _mm_loadu_ps(b + k)));
    }
    alignas(16) float s[4];
    _mm_store_ps(s, sum);
#elif defined(__ARM_NEON) || defined(_M_ARM64)
    float32x4_t sum = vdupq_n_f32(0.0f);
    for (std::uint32_t k = 0; k < n; k += 4u) {
        sum = vaddq_f32(sum, vmulq_f32(vld1q_f32(a + k), vld1q_f32(b + k)));
    }
    float s[4];
    vst1q_f32(s, sum);
#else
    float s[4] = {};
    for (std::uint32_t k = 0; k < n; k += 4u) {
        for (std::uint32_t j = 0; j < 4u; ++j) {
            s[j] += a[k + j] * b[k + j];
        }
    }
#endif
    return (s[0] + s[1]) + (s[2] + s[3]);
}

// Polyphase windowed-sinc interpolation: `taps` weights (a multiple of 4) per phase, each phase normalised to unity gain.
// Between two phases the sound is the straight line between what each gives: the nearest phase alone moves every output by
// up to half a phase, which is heard as noise under a pure tone (at 1024 phases and 10 kHz, 60 dB down; on the line, 120).
class InterpolationKernel {
public:
    // The two phases around a place and how far it is from the first to the second.
    struct Phase {
        const float* from;
        const float* to;
        float part;
    };
    InterpolationKernel(std::uint32_t taps, double cutoff, double beta, std::uint32_t phases)
        : taps_(taps), phases_(phases), table_(static_cast<std::size_t>(taps) * (phases + 1u)) {
        const double half = taps / 2.0;
        const double i0_beta = kernels_detail::bessel_i0(beta);
        std::vector<double> weights(taps);
        for (std::uint32_t row = 0; row <= phases; ++row) {
            const double fraction = static_cast<double>(row) / phases;
            double sum = 0.0;
            for (std::uint32_t k = 0; k < taps; ++k) {
                const double t = static_cast<double>(k) - (half - 1.0) - fraction;
                const double x = kernels_detail::kPi * cutoff * t;
                const double sinc = std::abs(x) < 1e-12 ? 1.0 : std::sin(x) / x;
                const double edge = t / half;
                const double window =
                    std::abs(edge) < 1.0 ? kernels_detail::bessel_i0(beta * std::sqrt(1.0 - edge * edge)) / i0_beta : 0.0;
                weights[k] = sinc * window;
                sum += weights[k];
            }
            for (std::uint32_t k = 0; k < taps; ++k) {
                table_[static_cast<std::size_t>(row) * taps + k] = static_cast<float>(weights[k] / sum);
            }
        }
    }
    // An output at fraction `fraction` (0..1) past tap taps/2 - 1.
    [[nodiscard]] Phase phase(double fraction) const noexcept {
        const double at = fraction * phases_;
        const auto row = std::min<std::uint32_t>(static_cast<std::uint32_t>(at), phases_ - 1u);
        const float* from = table_.data() + static_cast<std::size_t>(row) * taps_;
        return {from, from + taps_, static_cast<float>(at - row)};
    }
    // The output itself, `samples` the first tap's.
    [[nodiscard]] float read(const float* samples, double fraction) const noexcept {
        const Phase p = phase(fraction);
        const float a = dot4(samples, p.from, taps_);
        return a + (dot4(samples, p.to, taps_) - a) * p.part;
    }
    [[nodiscard]] std::uint32_t taps() const noexcept { return taps_; }

private:
    std::uint32_t taps_;
    std::uint32_t phases_;
    std::vector<float> table_;
};

// The voices' kernels, one set for the whole host (AU6: the game's voices and the mods' sounds and streams read through the
// same): the one for a step of `step` source samples an output. At a step of one or less 32 taps, flat to 0.9 of the source's
// band; above it the cutoff comes down with the step, so a raised pitch does not fold back, and 64 taps keep the edge as steep
// in what is left of the band. Made at the first call (one set in the program, as an inline function's static):
// make_voice_kernels() makes them on a thread that is not the device's.
inline constexpr std::uint32_t kVoiceKernelTaps = 64u;  // the most any of them takes
[[nodiscard]] inline const InterpolationKernel& voice_kernel(double step) {
    static const std::array<InterpolationKernel, 5> kernels = {
        InterpolationKernel(32u, 0.96, 9.0, 512u), InterpolationKernel(64u, 0.72, 9.0, 512u), InterpolationKernel(64u, 0.48, 9.0, 512u),
        InterpolationKernel(64u, 0.24, 9.0, 512u), InterpolationKernel(64u, 0.12, 9.0, 512u)};
    return kernels[step <= 1.04 ? 0u : step <= 1.39 ? 1u : step <= 2.08 ? 2u : step <= 4.16 ? 3u : 4u];
}
inline void make_voice_kernels() {
    (void)voice_kernel(1.0);
}

// One output read through `kernel` at source place `place` (in frames): `sample(j)` gives source frame j for any j the
// taps reach, from floor(place) - (taps/2 - 1) on (the caller says what lies outside the sound: silence or its loop).
template <class Sample>
[[nodiscard]] float kernel_read(const InterpolationKernel& kernel, double place, Sample&& sample) {
    const double floor_place = std::floor(place);
    const InterpolationKernel::Phase p = kernel.phase(place - floor_place);
    const std::int64_t first = static_cast<std::int64_t>(floor_place) - static_cast<std::int64_t>(kernel.taps() / 2u - 1u);
    float sum = 0.0f;
    for (std::uint32_t k = 0; k < kernel.taps(); ++k) {
        sum += (p.from[k] + (p.to[k] - p.from[k]) * p.part) * sample(first + static_cast<std::int64_t>(k));
    }
    return sum;
}

// One frame with both sides the same (MONO SOUND): `front` left and right interleaved, `apart` its center, rear left and
// rear right where the output has speakers for them (else empty). All of it goes to the front pair as ITU-R BS.775 folds
// it, each side half of the two, and nothing is left apart: one ear, or one speaker, hears everything.
inline void fold_to_mono(std::span<float> front, std::span<float> apart) noexcept {
    const std::size_t frames = front.size() / 2u;
    const bool placed = apart.size() >= frames * 3u;
    for (std::size_t i = 0; i < frames; ++i) {
        float both = 0.5f * (front[i * 2u] + front[i * 2u + 1u]);
        if (placed) {
            both += 0.70710678f * (apart[i * 3u] + 0.5f * (apart[i * 3u + 1u] + apart[i * 3u + 2u]));
            apart[i * 3u] = apart[i * 3u + 1u] = apart[i * 3u + 2u] = 0.0f;
        }
        front[i * 2u] = front[i * 2u + 1u] = both;
    }
}

}  // namespace galaxy::audio
