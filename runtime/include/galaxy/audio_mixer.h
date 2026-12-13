// The game's sound mixed natively (nebula_game_api.h audio_*): the game's voices and four effect lines, mixed in
// float at the output device's rate. Each voices_mix call is one tick (1/400 s); voices_frame ends a frame and
// hands it to the output.
//
// Per voice: the source (PCM16 or an oscillator) is read at its own rate with the record's
// position bookkeeping (the stream player reads and moves it), resampled to the output rate with a 4-tap
// Kaiser-windowed sinc (cutoff 0.753 of the source's Nyquist, beta 7.05: the response the game's sound was made
// with), through its FIR and IIR filters (their 32 kHz responses carried to the output rate), then into the buses with
// ramped volumes or through the surround panner (quarter-sine pan law). The effect lines are feedback delays with an
// 8-tap FIR. On two channels the surround buses are matrix-encoded into left and right one subframe later and center
// and the inverted right join at the output, as made; on speakers of their own (set_layout, speaker_law.h) every note
// with a rear amount is placed by the panner's law, the surround buses are the rear with no delay, and the panner's rear
// effect sends feed two rear echo lines unmatrixed. Volume categories (music, voices, effects, ambience, cutscenes) scale each voice. The
// movie player's sound (movie_audio.h) joins each frame from its own rate through a 128-tap windowed sinc.
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "galaxy/movie_audio.h"
#include "galaxy/native_audio_bus.h"

#include <nebula_game_api.h>

namespace galaxy::audio {

struct AudioMixerStats {
    std::uint64_t setups{};
    std::uint64_t frames{};
    std::uint64_t subframes{};
    std::uint64_t voice_renders{};
    std::uint64_t pcm_renders{};
    std::uint64_t oscillator_renders{};
    std::uint64_t noise_renders{};
    std::uint64_t fir_renders{};
    std::uint64_t iir_renders{};
    std::uint64_t panner_renders{};
    std::uint64_t effect_subframes{};
    std::uint64_t stream_frames{};
    std::uint64_t unresolved_reads{};
    std::uint64_t mix_ns{};
    // AU5: the movie's kernels made, at the output's open and at each change of its rate (never at a movie's start).
    std::uint64_t stream_kernels_made{};
};

// A first-in first-out delay of whole samples (the surround fold and the panner's effect sends).
class SampleDelay {
public:
    void reset(std::size_t delay);
    // Writes `count` samples and reads the `count` samples `delay` behind them.
    void process(const float* in, float* out, std::size_t count);

private:
    std::vector<float> ring_;
    std::size_t delay_{};
    std::size_t read_{};
};

// Polyphase windowed-sinc interpolation: `taps` weights per phase, each phase normalised to unity gain.
class InterpolationKernel {
public:
    InterpolationKernel(std::uint32_t taps, double cutoff, double beta, std::uint32_t phases);
    // The weights for an output at fraction `fraction` (0..1) past tap taps/2 - 1.
    [[nodiscard]] const float* weights(double fraction) const noexcept;
    [[nodiscard]] std::uint32_t taps() const noexcept { return taps_; }

private:
    std::uint32_t taps_;
    std::uint32_t phases_;
    std::vector<float> table_;
};

// The voices' 16-tap kernels, one set for the whole host (AU6: the game's voices and the mods' sounds and streams read
// through the same): the one for a step of `step` source samples an output. Above one source sample an output the cutoff
// comes down with the step, so a raised pitch does not fold back. Made at the first call: make_voice_kernels() makes
// them on a thread that is not the device's.
inline constexpr std::uint32_t kVoiceKernelTaps = 16u;
[[nodiscard]] const InterpolationKernel& voice_kernel(double step);
void make_voice_kernels();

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

class AudioMixer {
public:
    static constexpr std::uint32_t kSubframesPerSecond = 400u;
    // The rate the sound data's waves, filters and effect delays were made at.
    static constexpr std::uint32_t kAuthoredRate = 32000u;
    static constexpr std::uint32_t kAuthoredTickSamples = kAuthoredRate / kSubframesPerSecond;

    // `rate`: the output rate in Hz (8000..192000).
    explicit AudioMixer(std::uint32_t rate);

    void setup(NebulaVoice* voices, std::uint32_t count, const NebulaEffectLine* effects);
    // A larger voice array (the old one's voices copied to its start): each voice keeps its mixing state.
    void set_voices(NebulaVoice* voices, std::uint32_t count);
    // The output's rate changed (another device): filters and delays start over at it, the voices play on.
    void set_rate(std::uint32_t rate);
    // One subframe of the first `used` voices at `gain` into the frame being built.
    void mix(float gain, std::uint32_t used = 0xFFFFFFFFu);
    // Ends the frame: the movie's sound for the subframes mixed since the last call is added; returns that output,
    // interleaved (left, right), valid until the next call.
    std::span<const float> end_frame();
    // The output's form (speaker_law.h PlayedLayout): `placed` speakers of their own instead of the two-channel matrix,
    // `rear` with rear speakers among them (else the panner folds the rear into the front). A change starts the frame
    // being built over.
    void set_layout(bool placed, bool rear) noexcept;
    [[nodiscard]] bool placed() const noexcept { return placed_; }
    [[nodiscard]] bool rear() const noexcept { return rear_; }
    // Placed: the frame end_frame returned, its center, rear left and rear right, interleaved.
    [[nodiscard]] std::span<const float> surround() const noexcept { return surround_out_; }
    [[nodiscard]] MovieAudio& movie() noexcept { return movie_; }

    // Volume categories: `master` unused (the output applies it). A voice's category follows the sound the game names
    // on it (sound_route, sound_id), else its source's format; a changed gain ramps over 10 ms.
    void set_category_gains(const NativeAudioBusGains& gains) noexcept;

    [[nodiscard]] std::uint32_t rate() const noexcept { return rate_; }
    [[nodiscard]] bool configured() const noexcept { return voices_ != nullptr; }
    [[nodiscard]] const AudioMixerStats& stats() const noexcept { return stats_; }

private:
    static constexpr std::size_t kMaxSubframe = 512u;  // output samples of one subframe at 192 kHz, rounded up
    static constexpr std::uint32_t kVoiceTaps = kVoiceKernelTaps;
    // A voice's FIR reaches at most this many 32 kHz samples back (the filter's five bits; fir_taps above it is cut).
    static constexpr std::uint32_t kMostFirTaps = 31u;
    // The movie's interpolation (stream_kernel_ and stream_kernels_above_).
    static constexpr std::uint32_t kStreamTaps = 128u;
    static constexpr double kStreamBeta = 7.0;
    static constexpr std::uint32_t kStreamPhases = 512u;
    // At most 16 source samples per 32 kHz sample, the history before them and the last taps' reach.
    static constexpr std::uint32_t kMaxSourceSpan = 1280u;
    static constexpr std::uint32_t kMaxSourceSamples = kVoiceTaps + kMaxSourceSpan + kVoiceTaps;

    // A voice's IIR at the output rate; `through` passes the signal as it is (the filter off, or {1, 0, 0, 0}) and still
    // keeps x1/x2/y1/y2, so a filter switched on starts from where the sound is.
    struct Biquad {
        float b0{1.0f}, b1{}, b2{}, a1{}, a2{};
        float x1{}, x2{}, y1{}, y2{};
        bool through{true};
    };
    // AD3: a change of a voice's IIR (on, off, or new coefficients: the underwater filter coming in) runs the old filter
    // and the new side by side for this many output samples, the output moving from one to the other in a straight line.
    static constexpr std::uint32_t kIirFade = 64u;

    struct VoiceState {
        double phase{};                   // the position between source samples
        std::array<float, kVoiceTaps> history{};   // the previous subframe's last source samples
            bool loop_pending{};              // PCM: the end was reached exactly; loop or finish at the next read
        float last{};                     // the last resampled sample, held while paused
        double cycle{};                   // oscillators: position in the waveform's cycle
        float noise{};                    // noise oscillators: the held value and its step
        std::uint32_t noise_step{};
        std::uint32_t noise_seed{0x9E3779B9u};
        // FIR at the output rate, rebuilt when the game's taps or coefficients change.
        std::uint16_t fir_key_mode{0xFFFFu};
        std::array<float, 8> fir_key{};
        std::vector<float> fir;           // weights by delay in output samples (index 0: one sample back)
        std::vector<float> fir_history;   // newest at the back
        // IIR at the output rate, rebuilt when the coefficients change. iir_valid false: the next subframe takes the
        // filter as it is, with no fade (a voice's start, a new rate).
        std::array<float, 4> iir_key{};   // the latest asked for (iir_next's while one waits, else iir's)
        bool iir_key_through{true};
        bool iir_valid{};
        Biquad iir;
        // AD3: the filter fading out (iir_fade samples left), and the change asked for during a fade, which starts as it
        // ends.
        Biquad iir_old;
        std::uint32_t iir_fade{};
        Biquad iir_next;
        bool iir_next_set{};
        // Volume category gain.
        float category_gain{1.0f};
        float category_target{1.0f};
        std::uint32_t category_ramp{};
        std::uint8_t category_bus{NEBULA_SOUND_EFFECT};
        bool category_set{};
        // Placed: the panner's gains (front left, front right, rear left, rear right) and effect send of the last subframe,
        // the start of this one's ramp.
        std::array<float, 4> placed_gains{};
        float placed_send{};
        bool placed_set{};
    };

    struct EffectState {
        std::uint32_t generation{};
        std::uint16_t subframes{};
        std::vector<float> delay;          // the delay line
        std::size_t position{};
        std::vector<float> history_a;      // the FIR's input history (before the sends)
        std::vector<float> history_b;      // (after the sends)
        std::vector<float> fir;            // weights by delay in output samples
        std::array<float, 8> fir_key{};
        std::array<float, kMaxSubframe> input{};  // what goes into the delay at the end of the subframe
    };

    enum Bus : std::uint32_t {
        kLeft = NEBULA_AUDIO_BUS_LEFT,
        kRight = NEBULA_AUDIO_BUS_RIGHT,
        kEffect0 = NEBULA_AUDIO_BUS_EFFECT0,
        kSurroundRight = NEBULA_AUDIO_BUS_SURROUND_RIGHT,
        kSurroundLeft = NEBULA_AUDIO_BUS_SURROUND_LEFT,
        kRightInverted = NEBULA_AUDIO_BUS_RIGHT_INVERTED,
        kDiscard = NEBULA_AUDIO_BUS_DISCARD,
        kCenter = NEBULA_AUDIO_BUS_CENTER,
        kPannerSendLeft = NEBULA_AUDIO_BUSES,  // the panner's rear effect sends
        kPannerSendRight,
        kBusCount,
    };

    [[nodiscard]] float* bus(std::uint32_t index) noexcept;
    void render_voice(std::uint32_t index, NebulaVoice& voice);
    void render_source(VoiceState& state, NebulaVoice& voice, float* out);
    void read_pcm(VoiceState& state, NebulaVoice& voice, float* out, std::uint32_t count);
    void render_oscillator(VoiceState& state, const NebulaVoice& voice, float* out);
    void apply_fir(VoiceState& state, const NebulaVoice& voice, float* samples);
    void apply_iir(VoiceState& state, const NebulaVoice& voice, float* samples);
    // The coefficients for the game's IIR `key` at the output rate.
    [[nodiscard]] Biquad make_iir(const std::array<float, 4>& key) const noexcept;
    void apply_category(VoiceState& state, const NebulaVoice& voice, float* samples);
    void mix_sends(NebulaVoice& voice, const float* samples);
    void mix_panner(NebulaVoice& voice, VoiceState& state, const float* samples);
    // destination += source * (start + ramp over the first 4/5 of the subframe) / 65536
    void ramp_mix(float* destination, const float* source, float start, float delta) const;
    // ramp_'s positions for this subframe's sample count.
    void make_ramp();
    void effects_begin();
    void effects_end();
    // The lines running: the game's four, and placed with rear speakers the two rear echo lines.
    [[nodiscard]] std::size_t effect_lines() const noexcept { return placed_ && rear_ ? 6u : 4u; }
    [[nodiscard]] const std::byte* wave_bytes(const NebulaVoice& voice, std::uint32_t offset,
                                              std::uint32_t size) const;
    [[nodiscard]] std::uint32_t authored_to_output_delay(double authored_samples) const noexcept;
    void size_fir_scratch();

    std::uint32_t rate_;
    double authored_ratio_;  // output samples per 32 kHz sample
    // The movie's: cut off at the lower of its Nyquist and the output's. A movie at or under the output's rate takes the
    // whole band (stream_kernel_). AU5: for a movie above it, one kernel per standard rate above the output's
    // (kStreamRates), made with the output's rate on the thread that sets it, never the device's at a movie's start; a
    // movie between two standard rates takes the higher one's (a lower cutoff: nothing folds back).
    static constexpr std::array<std::uint32_t, 14> kStreamRates = {8000u,  11025u, 16000u,  22050u,  24000u,  32000u,  44100u,
                                                                   48000u, 64000u, 88200u, 96000u, 128000u, 176400u, 192000u};
    void make_stream_kernels();
    // The kernel for a movie's rate: -1 for stream_kernel_, else its index in stream_kernels_above_.
    [[nodiscard]] int stream_kernel_for(std::uint32_t movie_rate) const noexcept;
    InterpolationKernel stream_kernel_;
    struct RateKernel {
        std::uint32_t rate;
        InterpolationKernel kernel;
    };
    std::vector<RateKernel> stream_kernels_above_;   // kStreamRates above the output's, in order
    int stream_kernel_in_use_{-1};  // stream_kernel_for of the movie playing

    NebulaVoice* voices_{};
    std::uint32_t voice_count_{};
    const NebulaEffectLine* effects_{};

    std::uint64_t subframe_counter_{};
    std::uint32_t samples_{};  // this subframe's output samples
    // The volume ramp's position (0..1) at each output sample, the same for every send of a subframe of ramp_samples_.
    std::array<float, kMaxSubframe> ramp_{};
    std::uint32_t ramp_samples_{};
    std::array<std::array<float, kMaxSubframe>, kBusCount> buses_{};
    std::array<float, kMaxSubframe> voice_out_{};
    // The FIRs' history and samples (run_fir): the longest reach at this rate and a subframe, made with the rate.
    std::vector<float> fir_scratch_;
    std::vector<float> source_;
    std::vector<VoiceState> voice_states_;
    // The game's four lines, then the rear echo lines: line 2's and line 3's settings, returning to rear left and right.
    std::array<EffectState, 6> effect_states_{};
    SampleDelay fold_left_, fold_right_;           // the surround buses, one subframe late
    SampleDelay panner_send_left_, panner_send_right_;  // the panner's rear sends: one subframe, half a subframe
    std::vector<float> frame_;                     // the frame's output so far, interleaved (left, right)
    std::vector<float> frame_surround_, surround_out_;
    double stream_place_ = 0.0;
    bool placed_ = false;
    bool rear_ = false;

    // The movie player's sound, the rate it plays at, and its last samples, interleaved (left, right).
    MovieAudio movie_;
    std::uint32_t stream_rate_{};
    // The part of a movie sample a frame's subframes made beyond its whole ones, in 1/kSubframesPerSecond of a sample.
    std::uint64_t stream_carry_{};
    std::vector<float> stream_history_;
    std::vector<float> stream_input_;  // a frame's history then its new samples; kept for its capacity
    bool stream_running_{};
    std::uint32_t frame_subframes_{};

    std::array<float, 5> category_gains_{1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    bool category_gains_set_{};
    AudioMixerStats stats_{};
};

}  // namespace galaxy::audio
