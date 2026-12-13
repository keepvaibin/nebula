// SPDX-License-Identifier: GPL-3.0-only
// The native sound path's signal processing, in the mixer's float chain ahead of the output's true-peak limiter
// (audio_limiter.h):
// - AD5: biquads in transposed direct form II whose coefficients move to a new set one step per sample (RampedBiquad);
//   a change of design (SmoothBiquad) ramps the design itself, its frequency on a log scale, a new set every 16 samples
//   with the coefficients interpolated per sample between them, so a filter that changes never clicks or swells; the
//   RBJ designs; a 4th-order Linkwitz-Riley low-pass.
// - AD1: an 8-line feedback delay network (FeedbackDelayNetwork): a Hadamard feedback matrix, mutually prime delays
//   scaled to the rate and the space's size, a first-order shelf in each line so highs die faster than lows, every
//   parameter ramped. Four spaces (Observatory, Underwater, Cave, Open Space) and one made from the game's own echo lines.
// - AD4: headphones: a spherical head (Woodworth's interaural time difference by a fractional delay, Brown and Duda's
//   head-shadow shelf for the interaural level difference) placing the five mix buses as five virtual speakers; on
//   speakers, constant-power pairwise panning (VBAP) for stereo, 5.1 and 7.1.
// - AD6: the fold-down of 5.1 or 7.1 to two channels with ITU-R BS.775 coefficients, the low-frequency channel through
//   its 120 Hz low-pass.
// Every state is flushed below 1e-30, so no tail ever runs in denormals; NaN or infinite input never reaches a state.
#ifndef GALAXY_AUDIO_DSP_H
#define GALAXY_AUDIO_DSP_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace galaxy::audio {

// Which response the game's sound has. Authored: the console's echo lines, filters and two-channel matrix, sample for
// sample (the default: the owner's decision, audit 01 section 8.4). Native: the mix placed on five buses inside the
// mixer, the echo lines' sends into the feedback delay network, rendered to the device's form (headphones, two
// speakers, or speakers of their own).
enum class DspProfile : std::uint8_t { Authored, Native };

// The space the native profile's reverb takes: Auto from the game's echo lines, or one fixed.
enum class SpaceChoice : std::uint8_t { Auto, Observatory, Underwater, Cave, OpenSpace };

struct DspSettings {
    DspProfile profile = DspProfile::Authored;
    SpaceChoice space = SpaceChoice::Auto;
    bool headphones = false;  // two channels on headphones: the binaural render in place of the speaker fold-down
    friend bool operator==(const DspSettings&, const DspSettings&) = default;
};

// Values below this are flushed to 0 in every state (far above the smallest normal float, 1.2e-38).
inline constexpr float kDenormalFloor = 1e-30f;

// ---- AD5: biquads ----

// y = (b0 + b1 z^-1 + b2 z^-2) / (1 + a1 z^-1 + a2 z^-2) x.
struct BiquadCoefficients {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    friend bool operator==(const BiquadCoefficients&, const BiquadCoefficients&) = default;
};

// Every coefficient finite and both poles inside the unit circle: |a2| < 1 and |a1| < 1 + a2 (the stability triangle).
// The triangle is convex, so every straight-line step between two stable sets is stable too: a ramp never leaves it.
[[nodiscard]] bool biquad_stable(const BiquadCoefficients& c) noexcept;
// The RBJ cookbook designs at `rate` Hz (frequencies clamped below Nyquist, Q above 0.05).
[[nodiscard]] BiquadCoefficients biquad_lowpass(double rate, double hz, double q) noexcept;
[[nodiscard]] BiquadCoefficients biquad_highpass(double rate, double hz, double q) noexcept;
[[nodiscard]] BiquadCoefficients biquad_peaking(double rate, double hz, double q, double gain_db) noexcept;
[[nodiscard]] BiquadCoefficients biquad_low_shelf(double rate, double hz, double gain_db) noexcept;
[[nodiscard]] BiquadCoefficients biquad_high_shelf(double rate, double hz, double gain_db) noexcept;
// |H| at `hz`.
[[nodiscard]] double biquad_magnitude(const BiquadCoefficients& c, double rate, double hz) noexcept;

// A biquad in transposed direct form II whose coefficients ramp: set_target moves every coefficient in a straight line
// to the new set over `ramp` samples, one step per sample, the state kept. A target outside the stability triangle is
// refused. The straight line is for sets near each other: between two designs far apart it passes through filters of
// neither (a low-pass's corner taken from 200 Hz to 8 kHz in one line swells a 1 kHz tone to 2.3 times either end's
// gain on the way), so a change of design goes through SmoothBiquad.
class RampedBiquad {
public:
    // Jumps to `c` (when stable) and clears the state.
    bool reset(const BiquadCoefficients& c) noexcept;
    // Ramps to `c` over `ramp` samples (0: at once, the state kept). False, nothing changed: `c` is not stable.
    bool set_target(const BiquadCoefficients& c, std::uint32_t ramp) noexcept;
    [[nodiscard]] float process_sample(float x) noexcept;
    void process(float* samples, std::size_t n) noexcept;
    [[nodiscard]] const BiquadCoefficients& current() const noexcept { return current_; }
    [[nodiscard]] const BiquadCoefficients& target() const noexcept { return target_; }
    [[nodiscard]] std::uint32_t ramp_left() const noexcept { return left_; }
    void clear() noexcept { s1_ = s2_ = 0.0f; }

private:
    BiquadCoefficients current_{}, target_{}, step_{};
    std::uint32_t left_ = 0;
    float s1_ = 0.0f, s2_ = 0.0f;
};

enum class BiquadType : std::uint8_t { Lowpass, Highpass, Peaking, LowShelf, HighShelf };
struct BiquadDesign {
    BiquadType type = BiquadType::Lowpass;
    float hz = 1000.0f;
    float q = 0.70710678f;  // low- and high-pass, peaking
    float gain_db = 0.0f;   // peaking and the shelves
    friend bool operator==(const BiquadDesign&, const BiquadDesign&) = default;
};
[[nodiscard]] BiquadCoefficients design_biquad(double rate, const BiquadDesign& design) noexcept;

// A biquad whose design ramps: set_design moves the frequency on a log scale and Q and gain in straight lines over
// `ramp` samples; every kSegment samples the design reached is made and the coefficients move to it a step a sample
// (RampedBiquad). Every set on the way is a real design between the two ends, so the gain at any frequency moves
// between the ends' gains. A change of type has no way between: it is taken at once, the state kept.
class SmoothBiquad {
public:
    static constexpr std::uint32_t kSegment = 16u;
    void configure(double rate, const BiquadDesign& design) noexcept;
    void set_design(const BiquadDesign& design, std::uint32_t ramp) noexcept;
    [[nodiscard]] float process_sample(float x) noexcept;
    void process(float* samples, std::size_t n) noexcept;
    // The design the coefficients are moving to now, and the one the ramp ends on.
    [[nodiscard]] const BiquadDesign& design() const noexcept { return now_; }
    [[nodiscard]] const BiquadDesign& target() const noexcept { return to_; }
    [[nodiscard]] std::uint32_t ramp_left() const noexcept { return total_ - done_ + segment_left_; }
    [[nodiscard]] const RampedBiquad& filter() const noexcept { return filter_; }
    void clear() noexcept { filter_.clear(); }

private:
    double rate_ = 48000.0;
    BiquadDesign from_{}, to_{}, now_{};
    std::uint32_t total_ = 0, done_ = 0, segment_left_ = 0;
    RampedBiquad filter_;
};

// The 4th-order Linkwitz-Riley low-pass: two Butterworth biquads (Q = 1/sqrt 2) in a row, -6 dB at the crossover.
class LinkwitzRileyLowpass {
public:
    void configure(double rate, double hz) noexcept;
    [[nodiscard]] float process_sample(float x) noexcept;
    void process(float* samples, std::size_t n) noexcept;
    void clear() noexcept;

private:
    RampedBiquad first_, second_;
};

// ---- A fractional delay ----

// A delay of a fractional number of samples read by 4-point Lagrange (3rd-order) interpolation; set_delay ramps the
// delay in a straight line over `ramp` samples, so a moving source glides without a click.
class FractionalDelay {
public:
    // Room for delays up to `most` samples.
    void configure(std::size_t most);
    void set_delay(float samples, std::uint32_t ramp) noexcept;
    [[nodiscard]] float process_sample(float x) noexcept;
    [[nodiscard]] float delay() const noexcept { return delay_; }
    void clear() noexcept;

private:
    std::vector<float> buffer_;
    std::size_t mask_ = 0, write_ = 0;
    float delay_ = 0.0f, target_ = 0.0f, step_ = 0.0f;
    std::uint32_t left_ = 0;
};

// ---- AD1: the feedback delay network ----

// What a space sounds like. rt60: the time a sound takes to fall 60 dB, at low frequencies and at high (the two sides of
// each line's shelf, `crossover_hz` between). size: the delays' scale (1 = 30..63 ms). tone_hz: a low-pass on the
// return (low: muffled, as under water). wet: the return's level.
struct SpaceParams {
    float rt60_low = 1.2f;
    float rt60_high = 0.7f;
    float crossover_hz = 2500.0f;
    float size = 1.0f;
    float predelay_ms = 12.0f;
    float tone_hz = 12000.0f;
    float wet = 0.15f;
};

[[nodiscard]] SpaceParams space_preset(SpaceChoice choice) noexcept;
// Each value clamped into its working range (rt60 0.1..12 s, the high side at most the low, crossover 100..16000 Hz,
// size 0.5..2, predelay 0..100 ms, tone 500..20000 Hz, wet 0..1); NaN takes the default's value.
[[nodiscard]] SpaceParams clamp_space(const SpaceParams& params) noexcept;

// One of the game's echo lines as the reverb reads it: its delay, the gain once round the loop (the FIR's sum), how
// much of the highs that gain keeps (the FIR's gain at Nyquist over its gain at DC, 0..1), and its return level.
struct AuthoredEcho {
    float delay_seconds = 0.0f;
    float loop_gain = 0.0f;
    float brightness = 1.0f;
    float level = 0.0f;
};
// The space the game's echo lines make: the level-weighted delay and loop gain give the decay (rt60 = 3 delay / -log10
// gain), the brightness the high side, the delay the size and predelay. No line with a level: Open Space.
[[nodiscard]] SpaceParams space_from_echoes(std::span<const AuthoredEcho> echoes) noexcept;

class FeedbackDelayNetwork {
public:
    static constexpr std::size_t kLines = 8u;
    // The delays at size 1, in ms, before each is moved to its own prime.
    static constexpr std::array<double, kLines> kBaseMs = {29.7, 33.1, 37.9, 41.3, 45.7, 50.3, 55.1, 62.9};
    static constexpr float kMostSize = 2.0f;
    static constexpr double kMostPredelayMs = 100.0;
    // Parameters move to new values over this long (each line's shelf recomputed every kControlSamples).
    static constexpr double kRampSeconds = 0.05;
    static constexpr std::uint32_t kControlSamples = 16u;

    // The line delays in samples at `rate` and `size`: the nearest primes at or above each base length, all distinct,
    // so every pair is mutually prime (no echo of one line lands on another's).
    [[nodiscard]] static std::array<std::uint32_t, kLines> line_delays(std::uint32_t rate, float size) noexcept;

    // `rate` Hz; starts silent at `params`.
    void configure(std::uint32_t rate, const SpaceParams& params);
    // Ramps to `params` (clamped) over kRampSeconds: decay, shelf, size (the delays glide), predelay, tone and wet.
    void set_params(const SpaceParams& params) noexcept;
    [[nodiscard]] const SpaceParams& params() const noexcept { return target_; }
    // `n` samples of the mono send `in`; each line's output, times wet / sqrt(8), into out[line][0..n) (overwritten).
    void process(const float* in, float* const* out, std::size_t n) noexcept;
    // The largest gain any line's loop has at any frequency at the current settings (< 1: the network is stable).
    [[nodiscard]] float most_loop_gain() const noexcept;
    void clear() noexcept;
    [[nodiscard]] std::uint32_t rate() const noexcept { return rate_; }

private:
    struct Shelf {
        float b0 = 1.0f, b1 = 0.0f, a1 = 0.0f, z = 0.0f;
    };
    // The ramp's values at this control point: each line's shelf, and the per-sample steps that carry the delays, the
    // predelay and the wet level in straight lines to the next control point (a delay read never jumps).
    void update_controls() noexcept;

    std::uint32_t rate_ = 0;
    SpaceParams current_{}, target_{}, from_{};
    std::uint32_t ramp_total_ = 0, ramp_done_ = 0, control_left_ = 0;
    std::array<std::vector<float>, kLines> lines_{};
    std::array<std::size_t, kLines> write_{};
    std::array<float, kLines> length_{};          // the delay read now, in samples (fractional while it glides)
    std::array<float, kLines> length_from_{}, length_to_{}, length_step_{};
    std::array<Shelf, kLines> shelf_{};
    std::vector<float> predelay_;
    std::size_t predelay_write_ = 0;
    float predelay_samples_ = 0.0f, predelay_step_ = 0.0f;
    SmoothBiquad tone_;
    float wet_ = 0.0f, wet_step_ = 0.0f;
    std::array<float, kLines> feedback_{};
};

// ---- AD4: the spherical head and the speakers' panning ----

struct HeadModel {
    float radius_m = 0.0875f;
    float speed_of_sound = 343.0f;
};

// Azimuths in degrees: 0 ahead, positive to the right, +-180 behind.
// Woodworth's interaural time difference in seconds, positive when the right ear hears first (the source on the right):
// (a / c)(phi + sin phi), phi the lateral angle (front and back alike).
[[nodiscard]] float woodworth_itd_seconds(float azimuth_degrees, const HeadModel& head = {}) noexcept;
// Brown and Duda's head-shadow shelf for an ear `incidence_degrees` from the source (0: facing it, 180: behind the head):
// H(s) = (1 + alpha s / (2 w0)) / (1 + s / (2 w0)), w0 = c / a, alpha = 1.05 + 0.95 cos(incidence / 150 * 180 degrees),
// by the bilinear transform. Unity at DC; at high frequencies +6 dB facing the source, -20 dB at 150 degrees.
[[nodiscard]] BiquadCoefficients head_shadow(double rate, float incidence_degrees, const HeadModel& head = {}) noexcept;
// Each ear's incidence for a source at `azimuth_degrees` (the left ear points at -90, the right at +90).
[[nodiscard]] float ear_incidence_degrees(float azimuth_degrees, bool right_ear) noexcept;

// One source to two ears: the far ear delayed by the ITD (fractional), each ear through its head-shadow shelf, both at
// 1 / sqrt 2 (one unit of power). set_azimuth ramps the delays and the shelves together.
class BinauralPanner {
public:
    static constexpr double kRampSeconds = 0.02;
    void configure(std::uint32_t rate, float azimuth_degrees, const HeadModel& head = {});
    void set_azimuth(float azimuth_degrees) noexcept;
    [[nodiscard]] float azimuth() const noexcept { return azimuth_; }
    // Adds the source's `n` samples into left and right.
    void process(const float* in, float* left, float* right, std::size_t n) noexcept;
    void clear() noexcept;

private:
    std::uint32_t rate_ = 0;
    HeadModel head_{};
    float azimuth_ = 0.0f;
    FractionalDelay left_delay_, right_delay_;
    RampedBiquad left_shadow_, right_shadow_;
};

// The mixer's five buses as five virtual speakers on headphones: left -30, right +30, centre 0, rear left -110, rear
// right +110 (ITU-R BS.775 positions).
class HeadphoneRenderer {
public:
    static constexpr std::array<float, 5> kAzimuths = {-30.0f, 30.0f, 0.0f, -110.0f, 110.0f};
    void configure(std::uint32_t rate, const HeadModel& head = {});
    // buses: left, right, centre, rear left, rear right, `n` samples each; left and right overwritten.
    void process(const float* const* buses, float* left, float* right, std::size_t n) noexcept;
    void clear() noexcept;

private:
    std::array<BinauralPanner, 5> panners_{};
};

enum class SpeakerSet : std::uint8_t { Stereo, Surround51, Surround71 };
// The set's main speakers (no low-frequency channel) and their azimuths, in this order:
// Stereo: left, right. 5.1: left, right, centre, side left, side right (-110 / +110).
// 7.1: left, right, centre, side left, side right (-90 / +90), back left, back right (-150 / +150).
[[nodiscard]] std::span<const float> speaker_azimuths(SpeakerSet set) noexcept;
// Constant-power pairwise panning in the plane (VBAP): the two speakers either side of the source take gains from the
// inverse of their unit vectors, normalised so the squares sum to 1. On stereo a source behind is mirrored to the front
// and one outside the pair held at its speaker. `out` takes speaker_azimuths(set).size() gains.
void vbap_gains(SpeakerSet set, float azimuth_degrees, float* out) noexcept;

// ---- AD6: the fold-down ----

// 5.1 or 7.1 to two channels, ITU-R BS.775: Lo = L + 0.7071 C + 0.7071 Ls (+ 0.7071 Lb), Ro likewise; the
// low-frequency channel, when given, through its 4th-order 120 Hz low-pass at lfe_gain (default 0: BS.775 leaves it
// out; a sound made with no low-frequency content folds the same either way).
class FoldDown {
public:
    static constexpr float kCentre = 0.70710678f;
    static constexpr float kSurround = 0.70710678f;
    static constexpr double kLfeCrossoverHz = 120.0;
    void configure(std::uint32_t rate, float lfe_gain = 0.0f) noexcept;
    // ch: left, right, centre, low frequency (may be null), side left, side right, back left and back right (both may be
    // null: 5.1); `n` samples each. left and right overwritten.
    void process(const float* const* ch, float* left, float* right, std::size_t n) noexcept;
    void clear() noexcept;

private:
    float lfe_gain_ = 0.0f;
    LinkwitzRileyLowpass lfe_lowpass_;
};

// The low-frequency feed for speakers with a subwoofer: the five buses' sum through the 120 Hz Linkwitz-Riley low-pass at
// -10 dB (the channel plays back +10 dB in band).
class LowFrequencyFeed {
public:
    static constexpr float kLevel = 0.31622777f;  // -10 dB
    void configure(std::uint32_t rate) noexcept;
    // Overwrites lfe[0..n) from the five buses (left, right, centre, rear left, rear right).
    void process(const float* const* buses, float* lfe, std::size_t n) noexcept;
    void clear() noexcept { lowpass_.clear(); }

private:
    LinkwitzRileyLowpass lowpass_;
};

}  // namespace galaxy::audio

#endif  // GALAXY_AUDIO_DSP_H
