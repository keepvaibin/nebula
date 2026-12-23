// The game's sound mixed natively (nebula_game_api.h audio_*): the game's voices and four effect lines, mixed in
// float at the output device's rate. Each voices_mix call is one tick (1/400 s); voices_frame ends a frame and
// hands it to the output.
//
// Per voice: the source (PCM16 or an oscillator) is read at its own rate with the record's
// position bookkeeping (the stream player reads and moves it), resampled to the output rate with a 32-tap (64 when its
// pitch is raised) Kaiser-windowed sinc (audio_kernels.h), through its FIR and IIR filters (their 32 kHz responses carried
// to the output rate), then into the buses with ramped volumes or through the surround panner (quarter-sine pan law). The effect lines are feedback delays with an
// 8-tap FIR. On two channels the surround buses are matrix-encoded into left and right one subframe later and center
// and the inverted right join at the output, as made; on speakers of their own (set_layout, speaker_law.h) every note
// with a rear amount is placed by the panner's law, the surround buses are the rear with no delay, and the panner's rear
// effect sends feed two rear echo lines unmatrixed. Volume categories (music, voices, effects, ambience, cutscenes) scale each voice. The
// movie player's sound (movie_audio.h) joins each frame from its own rate through a 128-tap windowed sinc.
//
// set_dsp (audio_dsp.h): the Authored profile is all of the above, sample for sample. The Native profile (the default)
// makes the waveforms without folded images (band_limited_wave), carries the filters by matched z and a windowed sinc
// (matched_biquad, carried_fir), moves every volume in one line over its subframe, and takes off a placed sound what the
// air and a wall between take (path_lowpass); on headphones a sound with a place is heard from there, above and below too
// (SpatialVoice). It mixes placed with rear buses whatever the device: the voices' and the panner's sends to the echo lines go, each at its
// line's return level, into an 8-line feedback delay network in the space the lines describe (or one chosen), whose lines
// are placed round the listener by VBAP on the five buses; the five buses are then made into the device's form, still in
// float before the output's limiter: speakers of their own take them as they are and a subwoofer feed, headphones a
// binaural render of five virtual speakers, two speakers the ITU-R BS.775 fold-down.
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "galaxy/audio_dsp.h"
#include "galaxy/audio_kernels.h"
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
    // GH/84, 89, 93: the longest one subframe's mix took, and the subframes whose mix took longer than the 2.5 ms of sound
    // it made (a device fed by them starves unless its fill covers the gap: a slow machine's stage entry).
    std::uint64_t mix_most_ns{};
    std::uint64_t late_mixes{};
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

// InterpolationKernel, voice_kernel, make_voice_kernels and kernel_read: audio_kernels.h.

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
    [[nodiscard]] bool placed() const noexcept { return device_placed_; }
    [[nodiscard]] bool rear() const noexcept { return device_rear_; }
    // Placed: the frame end_frame returned, its center, rear left and rear right, interleaved.
    [[nodiscard]] std::span<const float> surround() const noexcept { return surround_out_; }
    // Placed in the Native profile: the frame's subwoofer feed, one sample a frame (empty otherwise).
    [[nodiscard]] std::span<const float> low_frequency() const noexcept { return lfe_out_; }
    // The profile, space and headphones (audio_dsp.h). A change of profile starts the echo lines and the network silent
    // and the frame being built over; a change of space ramps.
    void set_dsp(const DspSettings& settings);
    [[nodiscard]] const DspSettings& dsp() const noexcept { return dsp_; }
    [[nodiscard]] MovieAudio& movie() noexcept { return movie_; }

    // Volume categories: `master` unused (the output applies it). A voice's category follows the sound the game names
    // on it (sound_route, sound_id), else its source's format; a changed gain ramps over 10 ms.
    void set_category_gains(const NativeAudioBusGains& gains) noexcept;

    [[nodiscard]] std::uint32_t rate() const noexcept { return rate_; }
    [[nodiscard]] bool configured() const noexcept { return voices_ != nullptr; }
    [[nodiscard]] const AudioMixerStats& stats() const noexcept { return stats_; }
    // The times a voice's filter gave a value that was not finite and started again from silence; read by any thread.
    [[nodiscard]] std::uint64_t filter_restarts() const noexcept { return filter_restarts_.load(std::memory_order_relaxed); }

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
        // Native, a voice with a place: where it is heard from now (right, up, behind, metres; it glides to the game's), what
        // the way to the listener takes off it, and the two ears.
        std::array<float, 3> place{};
        bool place_set{};
        RampedBiquad way;
        float way_gain{1.0f};
        SpatialVoice ears;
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
    // Native: the voice's place, and what the air and a wall on the way take.
    void apply_way(VoiceState& state, const NebulaVoice& voice, float* samples);
    // Native on headphones: a voice with a place is heard from there, not from the buses.
    [[nodiscard]] bool heard_in_place(const NebulaVoice& voice) const noexcept {
        return native() && dsp_.headphones && !device_placed_ && voice.has_place != 0u;
    }
    void mix_sends(NebulaVoice& voice, const float* samples);
    void mix_panner(NebulaVoice& voice, VoiceState& state, const float* samples);
    // destination += source * (start + ramp over the subframe: its first 4/5 as authored, all of it in the Native profile)
    void ramp_mix(float* destination, const float* source, float start, float delta) const;
    // ramp_'s positions for this subframe's sample count.
    void make_ramp();
    void effects_begin();
    void effects_end();
    // The mix's form from the device's and the profile: the Native profile always mixes placed with rear buses.
    void apply_form() noexcept;
    [[nodiscard]] bool native() const noexcept { return dsp_.profile == DspProfile::Native; }
    // The Native profile's space: the one chosen, or the one the game's echo lines make (space_from_echoes).
    [[nodiscard]] SpaceParams native_space() const noexcept;
    // An echo line's return level (both its returns' volumes), 0 when it does not run.
    [[nodiscard]] static float line_level(const NebulaEffectLine& config) noexcept;
    // The Native profile's parts made at the output's rate, silent.
    void configure_native();
    // The Native profile's end of a subframe: the sends through the network onto the buses, the buses into the device's form.
    void render_native(float gain);
    // The lines running: the game's four, and placed with rear speakers the two rear echo lines.
    [[nodiscard]] std::size_t effect_lines() const noexcept { return placed_ && rear_ ? 6u : 4u; }
    [[nodiscard]] const std::byte* wave_bytes(const NebulaVoice& voice, std::uint32_t offset,
                                              std::uint32_t size) const;
    [[nodiscard]] std::uint32_t authored_to_output_delay(double authored_samples) const noexcept;
    void size_fir_scratch();
    // A subframe's mix that began at `begin` has ended: its time into the stats.
    void note_mix_time(std::chrono::steady_clock::time_point begin) noexcept;
    void reserve_frames(std::size_t subframe);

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
    // Native on headphones: the subframe's voices with a place, as the two ears hear them.
    std::array<float, kMaxSubframe> ears_left_{}, ears_right_{};
    // The FIRs' history and samples (run_fir): the longest reach at this rate and a subframe, made with the rate.
    std::vector<float> fir_scratch_;
    std::vector<float> source_;
    std::vector<VoiceState> voice_states_;
    // The game's four lines, then the rear echo lines: line 2's and line 3's settings, returning to rear left and right.
    std::array<EffectState, 6> effect_states_{};
    SampleDelay fold_left_, fold_right_;           // the surround buses, one subframe late
    SampleDelay panner_send_left_, panner_send_right_;  // the panner's rear sends: one subframe, half a subframe
    // The frame's output so far, interleaved (left, right), and the last frame ended (end_frame's span).
    std::vector<float> frame_, frame_out_;
    std::vector<float> frame_surround_, surround_out_;
    std::vector<float> frame_lfe_, lfe_out_;       // the Native profile's subwoofer feed (placed)
    double stream_place_ = 0.0;
    bool placed_ = false;   // the mix's form (apply_form)
    bool rear_ = false;
    bool device_placed_ = false;  // the device's form (set_layout)
    bool device_rear_ = false;

    // The Native profile (audio_dsp.h).
    DspSettings dsp_{};
    FeedbackDelayNetwork network_;
    // The network's lines placed round the listener (VBAP on the five buses, kNetworkAzimuths).
    std::array<std::array<float, 5>, FeedbackDelayNetwork::kLines> network_gains_{};
    HeadphoneRenderer headphones_;
    FoldDown fold_down_;
    LowFrequencyFeed low_frequency_;
    // The echo lines' generations and delays the Auto space was last made from.
    std::array<std::uint32_t, 4> space_generation_{};
    std::array<std::uint16_t, 4> space_subframes_{};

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
    std::atomic<std::uint64_t> filter_restarts_{};
};

}  // namespace galaxy::audio
