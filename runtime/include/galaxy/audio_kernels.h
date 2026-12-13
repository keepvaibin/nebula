// The windowed-sinc kernels the host's sound is read through (AU6): the game's voices (audio_mixer.h) and the mods'
// sounds and streams (luma_audio.cpp) take the same 16-tap voice kernels, and the movie's sound its own. Whole in this
// header, so every host that reads sound links them, with or without the game's mixer (the native game's host links
// luma_audio.cpp alone).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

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

// Polyphase windowed-sinc interpolation: `taps` weights per phase, each phase normalised to unity gain.
class InterpolationKernel {
public:
    InterpolationKernel(std::uint32_t taps, double cutoff, double beta, std::uint32_t phases)
        : taps_(taps), phases_(phases), table_(static_cast<std::size_t>(taps) * phases) {
        const double half = taps / 2.0;
        const double i0_beta = kernels_detail::bessel_i0(beta);
        std::vector<double> weights(taps);
        for (std::uint32_t row = 0; row < phases; ++row) {
            const double fraction = (row + 0.5) / phases;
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
    // The weights for an output at fraction `fraction` (0..1) past tap taps/2 - 1.
    [[nodiscard]] const float* weights(double fraction) const noexcept {
        const auto row = std::min<std::uint32_t>(static_cast<std::uint32_t>(fraction * phases_), phases_ - 1u);
        return table_.data() + static_cast<std::size_t>(row) * taps_;
    }
    [[nodiscard]] std::uint32_t taps() const noexcept { return taps_; }

private:
    std::uint32_t taps_;
    std::uint32_t phases_;
    std::vector<float> table_;
};

// The voices' 16-tap kernels, one set for the whole host (AU6: the game's voices and the mods' sounds and streams read
// through the same): the one for a step of `step` source samples an output. Above one source sample an output the cutoff
// comes down with the step, so a raised pitch does not fold back. Made at the first call (one set in the program, as an
// inline function's static): make_voice_kernels() makes them on a thread that is not the device's.
inline constexpr std::uint32_t kVoiceKernelTaps = 16u;
[[nodiscard]] inline const InterpolationKernel& voice_kernel(double step) {
    static const std::array<InterpolationKernel, 4> kernels = {
        InterpolationKernel(kVoiceKernelTaps, 0.96, 8.0, 1024u), InterpolationKernel(kVoiceKernelTaps, 0.72, 8.0, 1024u),
        InterpolationKernel(kVoiceKernelTaps, 0.48, 8.0, 1024u), InterpolationKernel(kVoiceKernelTaps, 0.24, 8.0, 1024u)};
    return kernels[step <= 1.04 ? 0u : step <= 1.39 ? 1u : step <= 2.08 ? 2u : 3u];
}
inline void make_voice_kernels() {
    (void)voice_kernel(1.0);
}

// One output read through `kernel` at source place `place` (in frames): `sample(j)` gives source frame j for any j the
// taps reach, from floor(place) - (taps/2 - 1) on (the caller says what lies outside the sound: silence or its loop).
template <class Sample>
[[nodiscard]] float kernel_read(const InterpolationKernel& kernel, double place, Sample&& sample) {
    const double floor_place = std::floor(place);
    const float* w = kernel.weights(place - floor_place);
    const std::int64_t first = static_cast<std::int64_t>(floor_place) - static_cast<std::int64_t>(kernel.taps() / 2u - 1u);
    float sum = 0.0f;
    for (std::uint32_t k = 0; k < kernel.taps(); ++k) {
        sum += w[k] * sample(first + static_cast<std::int64_t>(k));
    }
    return sum;
}

}  // namespace galaxy::audio
