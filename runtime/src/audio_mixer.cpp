#include "galaxy/audio_mixer.h"
#include "galaxy/benchmark.h"
#include "galaxy/loss_report.h"
#include "galaxy/speaker_law.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace galaxy::audio {
namespace {

constexpr double kPi = 3.14159265358979323846;

// The surround matrix and the center's -3 dB: kUnit, kFold, kMatrix, kCenterGain (speaker_law.h).

// Placed, with rear speakers: the panner's rear effect sends into the rear echo lines at the power the matrix gives them
// on two channels (kUnit^2 + kMatrix^2 of a line's), the echo returning through the rear buses (kRearGain at the
// speaker): sqrt(kUnit^2 + kMatrix^2) / kRearGain = 1 / kFold.
constexpr float kRearEchoSend = 1.0f / kFold;
// Where the Native profile's eight network lines sound from (degrees, 0 ahead, positive right): a ring round the
// listener, each pair mirrored, none on a speaker of its own, so every line reaches two buses.
constexpr std::array<float, galaxy::audio::FeedbackDelayNetwork::kLines> kNetworkAzimuths = {-20.0f, 20.0f,  -60.0f,  60.0f,
                                                                                            -95.0f, 95.0f, -150.0f, 150.0f};

// A forced stop's next gain: half, down to nothing below the 16-bit output's step.
[[nodiscard]] float halved(float gain) noexcept {
    return gain < 1.0f / 32768.0f ? 0.0f : gain * 0.5f;
}

// The 64-step waveform tables of the table oscillators, one cycle each.
[[nodiscard]] float table_wave(bool triangle, std::uint32_t step) noexcept {
    if (triangle) {
        const int i = static_cast<int>(step);
        const int value = i <= 16 ? i : (i <= 48 ? 32 - i : i - 64);
        return static_cast<float>(value) / 16.0f * kUnit;
    }
    return static_cast<float>(std::sin(2.0 * kPi * step / 64.0)) * kUnit;
}

// The panner's quarter-sine law: gain for position 0..1.
[[nodiscard]] float pan_gain(float position) noexcept {
    return static_cast<float>(std::sin(kPi * position / 2.0));
}

// Weights by delay in output samples (index 0: the current sample) for taps at `delays` (in 32 kHz samples, may be
// fractional at the output rate), each split linearly between its two neighbouring output samples.
[[nodiscard]] std::vector<float> delays_to_weights(const float* coefficients, const double* delays, std::size_t count,
                                                   double ratio) {
    double longest = 0.0;
    for (std::size_t k = 0; k < count; ++k) {
        longest = std::max(longest, delays[k] * ratio);
    }
    std::vector<float> weights(static_cast<std::size_t>(std::ceil(longest)) + 2u, 0.0f);
    for (std::size_t k = 0; k < count; ++k) {
        const double at = delays[k] * ratio;
        const auto whole = static_cast<std::size_t>(at);
        const double fraction = at - static_cast<double>(whole);
        weights[whole] += static_cast<float>(coefficients[k] * (1.0 - fraction));
        weights[whole + 1u] += static_cast<float>(coefficients[k] * fraction);
    }
    while (weights.size() > 1u && weights.back() == 0.0f) {
        weights.pop_back();
    }
    return weights;
}

// y[n] = sum weights[m] x[n - m], with `history` holding the previous inputs (newest at the back, resized to the
// weights' reach). `scratch` (AudioMixer::fir_scratch_, sized at the rate for the longest FIR) holds the history and a
// piece of the samples; a count past its room is filtered a piece at a time, so nothing is written past it.
void run_fir(const std::vector<float>& weights, std::vector<float>& history, float* samples, std::size_t count,
             std::vector<float>& scratch) {
    const std::size_t reach = weights.size();
    if (history.size() != reach) {
        history.assign(reach, 0.0f);
    }
    if (scratch.size() <= reach) {
        std::abort();  // AudioMixer::kMostFirTaps bounds every reach, and the scratch is sized past it
    }
    const std::size_t room = scratch.size() - reach;
    while (count != 0u) {
        const std::size_t piece = std::min(count, room);
        // Only [0, reach + piece) is read, all of it written first: no fill.
        float* const x = scratch.data();
        std::copy(history.begin(), history.end(), x);
        std::copy_n(samples, piece, x + reach);
        for (std::size_t n = 0; n < piece; ++n) {
            float sum = 0.0f;
            const float* now = x + reach + n;
            for (std::size_t m = 0; m < reach; ++m) {
                sum += weights[m] * now[-static_cast<std::ptrdiff_t>(m)];
            }
            samples[n] = sum;
        }
        std::copy_n(x + piece, reach, history.begin());
        samples += piece;
        count -= piece;
    }
}

}  // namespace

void SampleDelay::reset(std::size_t delay) {
    delay_ = delay;
    ring_.assign(delay + 1024u, 0.0f);
    read_ = 0u;
}

void SampleDelay::process(const float* in, float* out, std::size_t count) {
    // The two places step and wrap (each wraps at most once a call: delay_ + count stays under the ring's size).
    const std::size_t size = ring_.size();
    std::size_t read = read_;
    std::size_t write = (read_ + delay_) % size;
    for (std::size_t i = 0; i < count; ++i) {
        out[i] = ring_[read];
        ring_[write] = in[i];
        read = read + 1u == size ? 0u : read + 1u;
        write = write + 1u == size ? 0u : write + 1u;
    }
    read_ = read;
}

AudioMixer::AudioMixer(std::uint32_t rate)
    : rate_(std::clamp<std::uint32_t>(rate, 8000u, 192000u)),
      authored_ratio_(static_cast<double>(rate_) / kAuthoredRate),
      // The movie's sound: 128 taps, at a cutoff of 1 its top third-octave band within 0.3 dB of a brick wall. A movie
      // above the output's rate takes one of stream_kernels_above_ (make_stream_kernels).
      stream_kernel_(kStreamTaps, 1.0, kStreamBeta, kStreamPhases),
      source_(kMaxSourceSamples, 0.0f) {
    make_voice_kernels();
    make_stream_kernels();
    const std::size_t subframe = (rate_ + kSubframesPerSecond - 1u) / kSubframesPerSecond;
    fold_left_.reset(subframe);
    fold_right_.reset(subframe);
    panner_send_left_.reset(subframe);
    panner_send_right_.reset(subframe / 2u);
    reserve_frames(subframe);
    size_fir_scratch();
    for (std::size_t k = 0; k < FeedbackDelayNetwork::kLines; ++k) {
        vbap_gains(SpeakerSet::Surround51, kNetworkAzimuths[k], network_gains_[k].data());
    }
    configure_native();
    apply_form();
}

void AudioMixer::configure_native() {
    network_.configure(rate_, native_space());
    headphones_.configure(rate_);
    for (VoiceState& state : voice_states_) {
        state.ears.configure(headphones_.head());
        state.place_set = false;
    }
    fold_down_.configure(rate_);
    low_frequency_.configure(rate_);
}

// The longest FIR's reach at this rate (kMostFirTaps samples back at 32 kHz, delays_to_weights' size) and a subframe.
void AudioMixer::size_fir_scratch() {
    const std::size_t subframe = (rate_ + kSubframesPerSecond - 1u) / kSubframesPerSecond;
    const auto reach = static_cast<std::size_t>(std::ceil(kMostFirTaps * authored_ratio_)) + 2u * kCarriedLead + 2u;
    fir_scratch_.assign(reach + subframe, 0.0f);
}

// AU5: a kernel for each standard movie rate above the output's, cut at the output's Nyquist; those already made for
// this rate are kept.
void AudioMixer::make_stream_kernels() {
    std::vector<RateKernel> made;
    for (const std::uint32_t movie_rate : kStreamRates) {
        if (movie_rate <= rate_) {
            continue;
        }
        const double cutoff = static_cast<double>(rate_) / movie_rate;
        made.push_back(RateKernel{movie_rate, InterpolationKernel(kStreamTaps, cutoff, kStreamBeta, kStreamPhases)});
        ++stats_.stream_kernels_made;
    }
    stream_kernels_above_ = std::move(made);
    stream_kernel_in_use_ = -1;
}

int AudioMixer::stream_kernel_for(std::uint32_t movie_rate) const noexcept {
    if (movie_rate <= rate_) {
        return -1;
    }
    for (std::size_t i = 0; i < stream_kernels_above_.size(); ++i) {
        if (stream_kernels_above_[i].rate >= movie_rate) {
            return static_cast<int>(i);
        }
    }
    // Past the highest standard rate (MovieAudio takes none above it): the highest's, the lowest cutoff.
    return static_cast<int>(stream_kernels_above_.size()) - 1;
}

void AudioMixer::set_rate(std::uint32_t rate) {
    const std::uint32_t was = rate_;
    rate_ = std::clamp<std::uint32_t>(rate, 8000u, 192000u);
    authored_ratio_ = static_cast<double>(rate_) / kAuthoredRate;
    if (rate_ != was) {
        make_stream_kernels();
    }
    size_fir_scratch();
    const std::size_t subframe = (rate_ + kSubframesPerSecond - 1u) / kSubframesPerSecond;
    fold_left_.reset(subframe);
    fold_right_.reset(subframe);
    panner_send_left_.reset(subframe);
    panner_send_right_.reset(subframe / 2u);
    reserve_frames(subframe);
    subframe_counter_ = 0u;
    frame_.clear();
    frame_surround_.clear();
    frame_lfe_.clear();
    configure_native();
    stream_history_.clear();
    stream_running_ = false;
    for (VoiceState& state : voice_states_) {
        state.fir_key_mode = 0xFFFFu;
        state.fir_history.clear();
        state.iir_valid = false;
    }
    for (EffectState& state : effect_states_) {
        state.subframes = 0xFFFFu;
        state.fir.clear();
    }
}

void AudioMixer::setup(NebulaVoice* voices, std::uint32_t count, const NebulaEffectLine* effects) {
    ++stats_.setups;
    set_voices(voices, count);
    effects_ = effects;
}

void AudioMixer::set_voices(NebulaVoice* voices, std::uint32_t count) {
    voices_ = voices;
    voice_count_ = count;
    const std::size_t had = voice_states_.size();
    voice_states_.resize(count);
    for (std::size_t i = had; i < voice_states_.size(); ++i) {
        voice_states_[i].ears.configure(headphones_.head());
    }
}

void AudioMixer::set_category_gains(const NativeAudioBusGains& gains) noexcept {
    const auto clean = [](float gain) { return gain >= 0.0f ? std::min(gain, 4.0f) : 0.0f; };
    category_gains_ = {clean(gains.music), clean(gains.voice), clean(gains.sfx), clean(gains.ambience),
                       clean(gains.cutscene)};
    category_gains_set_ = true;
}

std::uint32_t AudioMixer::authored_to_output_delay(double authored_samples) const noexcept {
    return static_cast<std::uint32_t>(std::lround(authored_samples * authored_ratio_));
}

float* AudioMixer::bus(std::uint32_t index) noexcept {
    if (index >= kEffect0 && index < kEffect0 + 4u) {
        return effect_states_[index - kEffect0].input.data();
    }
    return index != NEBULA_AUDIO_BUS_NONE && index < kBusCount ? buses_[index].data() : nullptr;
}

void AudioMixer::set_layout(bool placed, bool rear) noexcept {
    rear = placed && rear;
    if (placed == device_placed_ && rear == device_rear_) {
        return;
    }
    device_placed_ = placed;
    device_rear_ = rear;
    apply_form();
}

void AudioMixer::apply_form() noexcept {
    placed_ = native() || device_placed_;
    rear_ = native() || device_rear_;
    frame_.clear();
    frame_surround_.clear();
    frame_lfe_.clear();
    // The matrix's delays start silent when the two channels come back; the rear echo lines start silent.
    const std::size_t subframe = (rate_ + kSubframesPerSecond - 1u) / kSubframesPerSecond;
    fold_left_.reset(subframe);
    fold_right_.reset(subframe);
    panner_send_left_.reset(subframe);
    panner_send_right_.reset(subframe / 2u);
    for (std::size_t line = 4u; line < effect_states_.size(); ++line) {
        effect_states_[line].subframes = 0xFFFFu;
        effect_states_[line].fir.clear();
    }
    for (VoiceState& state : voice_states_) {
        state.placed_set = false;
        state.place_set = false;
    }
    ramp_samples_ = 0u;  // the profiles ramp volumes over different parts of a subframe
}

void AudioMixer::mix(float gain, std::uint32_t used) {
    if (!configured()) {
        return;
    }
    galaxy::bench::note_audio_thread();
    const auto begin = std::chrono::steady_clock::now();
    ++stats_.subframes;
    ++frame_subframes_;
    samples_ = static_cast<std::uint32_t>((subframe_counter_ + 1u) * rate_ / kSubframesPerSecond -
                                          subframe_counter_ * rate_ / kSubframesPerSecond);
    ++subframe_counter_;
    make_ramp();
    const std::size_t n = samples_;
    for (auto& b : buses_) {
        std::fill_n(b.begin(), n, 0.0f);
    }
    std::fill_n(ears_left_.begin(), n, 0.0f);
    std::fill_n(ears_right_.begin(), n, 0.0f);
    effects_begin();

    const std::uint32_t mixed = std::min(used, voice_count_);
    for (std::uint32_t index = 0; index < mixed; ++index) {
        NebulaVoice& voice = voices_[index];
        if (voice.active != 0u && voice.finished == 0u) {
            render_voice(index, voice);
        }
    }
    if (native()) {
        render_native(gain);
        note_mix_time(begin);
        return;
    }

    float* left = buses_[kLeft].data();
    float* right = buses_[kRight].data();
    const float* center = buses_[kCenter].data();
    const float* inverted = buses_[kRightInverted].data();
    if (placed_) {
        // Speakers of their own (the law, point 5): the surround buses are the rear with no delay, the inverted right
        // joins the right as it is, the center apart; the speakers' gains are the output's (speaker_law.h).
        const float* rear_left = buses_[kSurroundLeft].data();
        const float* rear_right = buses_[kSurroundRight].data();
        for (std::size_t i = 0; i < n; ++i) {
            frame_.push_back(left[i] * gain);
            frame_.push_back((right[i] + inverted[i]) * gain);
            frame_surround_.push_back(center[i] * gain);
            frame_surround_.push_back(rear_left[i] * gain);
            frame_surround_.push_back(rear_right[i] * gain);
        }
        effects_end();
        note_mix_time(begin);
        return;
    }
    // Two channels, as made: the surround buses one subframe late, matrix-encoded into left and right.
    // Written for [0, n) by the delays before any read: no fill.
    std::array<float, kMaxSubframe> late_left;
    std::array<float, kMaxSubframe> late_right;
    fold_left_.process(buses_[kSurroundLeft].data(), late_left.data(), n);
    fold_right_.process(buses_[kSurroundRight].data(), late_right.data(), n);
    for (std::size_t i = 0; i < n; ++i) {
        left[i] += kFold * (kUnit * late_left[i] + kMatrix * late_right[i]) + kCenterGain * center[i];
        right[i] += kFold * (-kMatrix * late_left[i] - kUnit * late_right[i]) + kCenterGain * center[i] - inverted[i];
        frame_.push_back(left[i] * gain);
        frame_.push_back(right[i] * gain);
    }
    effects_end();
    note_mix_time(begin);
}

void AudioMixer::note_mix_time(std::chrono::steady_clock::time_point begin) noexcept {
    const auto took = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - begin).count());
    stats_.mix_ns += took;
    stats_.mix_most_ns = std::max(stats_.mix_most_ns, took);
    if (took > std::uint64_t{1'000'000'000u} / kSubframesPerSecond) {
        ++stats_.late_mixes;
    }
}

// Room for a frame of 16 subframes in each buffer end_frame swaps, so no game frame allocates.
void AudioMixer::reserve_frames(std::size_t subframe) {
    constexpr std::size_t kFrameSubframes = 16u;
    for (std::vector<float>* pair : {&frame_, &frame_out_}) {
        pair->reserve(subframe * 2u * kFrameSubframes);
    }
    for (std::vector<float>* surround : {&frame_surround_, &surround_out_}) {
        surround->reserve(subframe * 3u * kFrameSubframes);
    }
    for (std::vector<float>* lfe : {&frame_lfe_, &lfe_out_}) {
        lfe->reserve(subframe * kFrameSubframes);
    }
}

std::span<const float> AudioMixer::end_frame() {
    ++stats_.frames;
    std::vector<float>& out = frame_out_;
    out.swap(frame_);
    frame_.clear();
    surround_out_.swap(frame_surround_);
    frame_surround_.clear();
    lfe_out_.swap(frame_lfe_);
    frame_lfe_.clear();
    const std::size_t outputs = out.size() / 2u;
    const std::uint32_t subframes = frame_subframes_;
    frame_subframes_ = 0u;
    const std::uint32_t movie_rate = movie_.rate();
    if (movie_rate == 0u || subframes == 0u || outputs == 0u) {
        stream_running_ = false;
        return out;
    }
    ++stats_.stream_frames;
    // History: taps - 1 earlier samples' room, then the new ones; outputs from position taps/2 - 1.
    const std::size_t taps = kStreamTaps;
    const std::size_t keep = taps + 1u;
    // A movie's start, or a movie at another rate: the history and the place start over. Above the output's rate the
    // kernel is the one made at the output's open for the movie's rate (AU5): nothing is made here.
    if (!stream_running_ || movie_rate != stream_rate_ || stream_history_.size() != keep * 2u) {
        stream_history_.assign(keep * 2u, 0.0f);
        stream_running_ = true;
        stream_place_ = 0.0;
        stream_carry_ = 0u;
        stream_rate_ = movie_rate;
        stream_kernel_in_use_ = stream_kernel_for(movie_rate);
    }
    const InterpolationKernel& stream_kernel =
        stream_kernel_in_use_ < 0 ? stream_kernel_ : stream_kernels_above_[static_cast<std::size_t>(stream_kernel_in_use_)].kernel;
    // The movie's samples for these subframes at its rate; where a subframe is no whole number of them, the part over
    // carries to the next frame.
    const std::uint64_t made = static_cast<std::uint64_t>(subframes) * movie_rate + stream_carry_;
    const auto stream_frames = static_cast<std::size_t>(made / kSubframesPerSecond);
    stream_carry_ = made % kSubframesPerSecond;
    // The history, then this frame's samples (zero where the movie gives none), in one buffer kept from frame to frame.
    std::vector<float>& x = stream_input_;
    x.assign(stream_history_.begin(), stream_history_.end());
    x.resize(stream_history_.size() + stream_frames * 2u, 0.0f);
    movie_.pull(x.data() + stream_history_.size(), stream_frames, movie_rate);
    // The output's rate exactly: a block's whole outputs do not fall on whole movie samples, the remainder carries over.
    const double step = 1.0 / (static_cast<double>(rate_) / movie_rate);
    const double origin = static_cast<double>(taps / 2u) + stream_place_;
    for (std::size_t j = 0; j < outputs; ++j) {
        const double at = origin + static_cast<double>(j) * step;
        const auto whole = static_cast<std::size_t>(at);
        const InterpolationKernel::Phase p = stream_kernel.phase(at - static_cast<double>(whole));
        // Under the movie's rate the carried remainder can be below -1 (a step over one sample), putting the first tap
        // before the history: the taps then start at its first sample.
        const std::size_t lead = taps / 2u - 1u;
        const std::size_t first = whole >= lead ? whole - lead : 0u;
        float l = 0.0f;
        float r = 0.0f;
        for (std::size_t k = 0; k < taps; ++k) {
            const float w = p.from[k] + (p.to[k] - p.from[k]) * p.part;
            l += w * x[(first + k) * 2u];
            r += w * x[(first + k) * 2u + 1u];
        }
        out[j * 2u] += l;
        out[j * 2u + 1u] += r;
    }
    stream_place_ += static_cast<double>(outputs) * step - static_cast<double>(stream_frames);
    std::copy(x.end() - static_cast<std::ptrdiff_t>(keep * 2u), x.end(), stream_history_.begin());
    return out;
}

void AudioMixer::render_voice(std::uint32_t index, NebulaVoice& voice) {
    ++stats_.voice_renders;
    VoiceState& state = voice_states_[index];
    float* out = voice_out_.data();
    const bool paused = voice.paused != 0u;
    const bool starting = voice.starting != 0u;
    if (starting) {
        state.phase = 0.0;
        state.history = {};
        state.last = 0.0f;
        state.cycle = 0.0;
        state.loop_pending = false;
        state.fir_history.clear();
        state.iir.x1 = state.iir.x2 = state.iir.y1 = state.iir.y2 = 0.0f;
        state.iir_valid = false;  // the new sound's filter as asked, with no fade from the last sound's
        state.placed_set = false;
        state.place_set = false;
    }
    if (paused) {
        std::fill_n(out, samples_, state.last);
    } else {
        render_source(state, voice, out);
    }
    apply_fir(state, voice, out);
    apply_iir(state, voice, out);
    if (category_gains_set_) {
        apply_category(state, voice, out);
    }
    if (native() && voice.has_place != 0u) {
        apply_way(state, voice, out);
    }
    // A note with a rear amount on its sends is placed by the panner on speakers of their own (the law, point 3); the
    // path not taken keeps its volumes at their targets, so a change of output starts from them.
    if (voice.panner == NEBULA_VOICE_PANNER || (placed_ && voice.panner == NEBULA_VOICE_PLACED)) {
        mix_panner(voice, state, out);
        if (voice.panner == NEBULA_VOICE_PLACED) {
            for (NebulaAudioSend& send : voice.sends) {
                send.current = send.target;
            }
        }
    } else {
        mix_sends(voice, out);
        if (voice.panner == NEBULA_VOICE_PLACED) {
            voice.panner_volume = voice.panner_target;
        }
    }
    if (!paused) {
        voice.starting = 0u;
    }
}

void AudioMixer::apply_category(VoiceState& state, const NebulaVoice& voice, float* samples) {
    const std::uint8_t bus = voice.category < category_gains_.size() ? voice.category : std::uint8_t{NEBULA_SOUND_EFFECT};
    const float target = category_gains_[bus];
    if (!state.category_set || state.category_bus != bus) {
        // A voice's first sound, or a new owner on another bus, starts at its own gain: nothing of a muted bus leaks
        // through a ramp from the previous owner's.
        state.category_gain = target;
        state.category_ramp = 0u;
        state.category_bus = bus;
        state.category_set = true;
    } else if (state.category_target != target) {
        state.category_ramp = std::max<std::uint32_t>(rate_ / 100u, 1u);
    }
    state.category_target = target;
    std::uint32_t i = 0;
    for (; i < samples_ && state.category_ramp != 0u; ++i) {
        state.category_gain += (state.category_target - state.category_gain) / static_cast<float>(state.category_ramp);
        --state.category_ramp;
        samples[i] *= state.category_gain;
    }
    // The ramp's end: one gain for the rest, and a unit gain changes no sample.
    const float gain = state.category_gain;
    if (gain != 1.0f) {
        for (; i < samples_; ++i) {
            samples[i] *= gain;
        }
    }
}

void AudioMixer::render_source(VoiceState& state, NebulaVoice& voice, float* out) {
    const std::uint32_t n = samples_;
    if (voice.format == NEBULA_AUDIO_OSCILLATOR) {
        render_oscillator(state, voice, out);
        return;
    }
    if (voice.format != NEBULA_AUDIO_PCM16) {
        std::fill_n(out, n, 0.0f);
        return;
    }
    // The source samples this subframe covers, after the previous subframe's last taps.
    double span = std::min(static_cast<double>(voice.rate) / kSubframesPerSecond, static_cast<double>(kMaxSourceSpan));
    if (!(span >= 0.0)) {
        span = 0.0;  // a rate that is not a number: the voice holds its place (the phase would keep it for good)
    }
    const double end_position = state.phase + span;
    const auto needed = static_cast<std::uint32_t>(end_position);
    float* x = source_.data();
    std::copy(state.history.begin(), state.history.end(), x);
    ++stats_.pcm_renders;
    read_pcm(state, voice, x + kVoiceTaps, needed);
    // Output i reads at source position phase + i * span / n, the taps around it. The whole source band passes; a step of
    // more than one source sample an output takes a lower cutoff, so a raised pitch does not fold back.
    const double start = state.phase;
    const double step = span / n;
    const InterpolationKernel& kernel = voice_kernel(step);
    // A kernel of fewer taps reads round the same sample as the longest, so a change of pitch moves nothing in time.
    const std::uint32_t lead = (kVoiceTaps - kernel.taps()) / 2u;
    for (std::uint32_t i = 0; i < n; ++i) {
        const double at = start + i * step;
        const auto whole = static_cast<std::uint32_t>(at);
        out[i] = kernel.read(x + whole + lead, at - whole);
    }
    state.last = out[n - 1u];
    state.phase = end_position - needed;
    std::copy_n(x + needed, kVoiceTaps, state.history.begin());
}

// PCM: `restart` the sample it starts (or loops) at, `address` the next byte, `left` the samples before the end.
void AudioMixer::read_pcm(VoiceState& state, NebulaVoice& voice, float* out, std::uint32_t count) {
    constexpr std::uint32_t bytes = sizeof(std::int16_t);
    const auto restart = [&] {
        voice.left = voice.end - voice.restart;
        voice.address = voice.restart * bytes;
        state.loop_pending = false;
    };
    const auto fetch = [&](std::uint32_t samples) {
        if (samples == 0u) {
            return;
        }
        const std::byte* data = wave_bytes(voice, voice.address, samples * bytes);
        if (data == nullptr) {
            ++stats_.unresolved_reads;
            galaxy::loss::note(galaxy::loss::Kind::SoundRead);
            std::fill_n(out, samples, 0.0f);
        } else {
            for (std::uint32_t k = 0; k < samples; ++k) {
                std::int16_t value;
                std::memcpy(&value, data + k * 2u, sizeof(value));
                out[k] = value / 32768.0f;
            }
        }
    };
    if (voice.finished != 0u) {
        std::fill_n(out, count, 0.0f);
        return;
    }
    if (voice.starting != 0u) {
        restart();
    }
    // A loop shorter than the read wraps as often as the read needs (each pass takes at least one sample); one of no
    // samples (its start at or past its end) has nothing to play: the voice ends there, and the loss report says so.
    bool pending = state.loop_pending;
    for (;;) {
        if (pending) {
            state.loop_pending = false;
            if (voice.loop == 0u) {
                std::fill_n(out, count, 0.0f);
                voice.finished = 1u;
                return;
            }
            if (voice.loop_start >= voice.end) {
                std::fill_n(out, count, 0.0f);
                voice.finished = 1u;
                galaxy::loss::note(galaxy::loss::Kind::SoundLoop);
                return;
            }
            voice.restart = voice.loop_start;
            restart();
        }
        const std::uint32_t left = voice.left;
        if (left < count) {
            fetch(left);
            out += left;
            count -= left;
            pending = true;
            continue;
        }
        fetch(count);
        voice.left = left - count;
        if (left == count) {
            state.loop_pending = true;
        }
        voice.address += count * bytes;
        return;
    }
}

void AudioMixer::render_oscillator(VoiceState& state, const NebulaVoice& voice, float* out) {
    ++stats_.oscillator_renders;
    const std::uint32_t n = samples_;
    const double per_authored_sample = static_cast<double>(voice.rate) / kAuthoredRate;
    const double step = per_authored_sample / authored_ratio_;
    double cycle = std::isfinite(state.cycle) ? state.cycle : 0.0;
    const auto advance = [&](double by) {
        cycle += by;
        cycle -= std::floor(cycle);
    };
    if (native()) {
        // The waveforms without the images of their jumps and corners; the modulated square at each sample's own step.
        const auto play = [&](Waveform wave, float level) {
            for (std::uint32_t i = 0; i < n; ++i) {
                out[i] = level * band_limited_wave(wave, cycle, step);
                advance(step);
            }
            state.cycle = cycle;
        };
        switch (voice.oscillator) {
        case NEBULA_AUDIO_SQUARE: play(Waveform::Square, 1.0f); return;
        case NEBULA_AUDIO_SAWTOOTH: play(Waveform::Sawtooth, 1.0f); return;
        case NEBULA_AUDIO_PULSE25: play(Waveform::Pulse25, 1.0f); return;
        case NEBULA_AUDIO_TRIANGLE: play(Waveform::Triangle, kUnit); return;
        case NEBULA_AUDIO_SINE:
        case NEBULA_AUDIO_SINE_PM: play(Waveform::Sine, kUnit); return;
        case NEBULA_AUDIO_SQUARE_FM: {
            float* modulator = buses_[kSurroundRight].data();
            for (std::uint32_t i = 0; i < n; ++i) {
                const double m = std::clamp(modulator[i], -1.0f, 1.0f) * (32767.0 / 131072.0);
                modulator[i] = 0.0f;
                const double by = std::max(per_authored_sample + m, 0.0) / authored_ratio_;
                out[i] = band_limited_wave(Waveform::Square, cycle, by);
                advance(by);
            }
            state.cycle = cycle;
            return;
        }
        default: break;  // a constant and the noises have no images to keep out
        }
    }
    switch (voice.oscillator) {
    case NEBULA_AUDIO_SQUARE:
        for (std::uint32_t i = 0; i < n; ++i) {
            out[i] = cycle < 0.5 ? 0.5f : -0.5f;
            advance(step);
        }
        break;
    case NEBULA_AUDIO_SAWTOOTH:
        for (std::uint32_t i = 0; i < n; ++i) {
            out[i] = static_cast<float>(cycle < 0.5 ? 2.0 * cycle : 2.0 * cycle - 2.0);
            advance(step);
        }
        break;
    case NEBULA_AUDIO_SQUARE_FM: {
        // The rate follows the surround-right bus (its 16 bits added to the pitch, wrapping), which it consumes.
        float* modulator = buses_[kSurroundRight].data();
        for (std::uint32_t i = 0; i < n; ++i) {
            out[i] = cycle < 0.5 ? 0.5f : -0.5f;
            const double m = std::clamp(modulator[i], -1.0f, 1.0f) * (32767.0 / 131072.0);
            modulator[i] = 0.0f;
            advance(std::max(per_authored_sample + m, 0.0) / authored_ratio_);
        }
        break;
    }
    case NEBULA_AUDIO_PULSE25:
        for (std::uint32_t i = 0; i < n; ++i) {
            out[i] = cycle < 0.25 ? 0.5f : -0.5f;
            advance(step);
        }
        break;
    case NEBULA_AUDIO_TRIANGLE:
    case NEBULA_AUDIO_SINE:
    case NEBULA_AUDIO_SINE_PM:
        for (std::uint32_t i = 0; i < n; ++i) {
            out[i] = table_wave(voice.oscillator == NEBULA_AUDIO_TRIANGLE, static_cast<std::uint32_t>(cycle * 64.0) & 63u);
            advance(step);
        }
        break;
    case NEBULA_AUDIO_CONSTANT:
        std::fill_n(out, n, voice.rate);
        break;
    case NEBULA_AUDIO_NOISE_A:
    case NEBULA_AUDIO_NOISE_B:
        // Noise held for each 64th of the cycle.
        ++stats_.noise_renders;
        for (std::uint32_t i = 0; i < n; ++i) {
            const auto step_index = static_cast<std::uint32_t>(cycle * 64.0) & 63u;
            if (step_index != state.noise_step) {
                state.noise_step = step_index;
                state.noise_seed ^= state.noise_seed << 13u;
                state.noise_seed ^= state.noise_seed >> 17u;
                state.noise_seed ^= state.noise_seed << 5u;
                state.noise = static_cast<float>(static_cast<std::int32_t>(state.noise_seed) / 2147483648.0);
            }
            out[i] = state.noise;
            advance(step);
        }
        break;
    default:
        std::fill_n(out, n, 0.0f);
        break;
    }
    state.cycle = cycle;
}

// FIR: taps (filter bits 0-4) over the previous inputs at 32 kHz, fir[k] at taps - k samples back; at the output
// rate each tap sits at the same time back.
void AudioMixer::apply_fir(VoiceState& state, const NebulaVoice& voice, float* samples) {
    // The tap count is the filter's five bits: a larger one (a field of eight) reaches no further.
    const std::uint32_t taps = std::min<std::uint32_t>(voice.fir_taps, kMostFirTaps);
    if (taps == 0u) {
        return;
    }
    ++stats_.fir_renders;
    std::array<float, 8> key{};
    std::copy_n(voice.fir, 8u, key.begin());
    if (state.fir_key_mode != taps || state.fir_key != key || state.fir.empty()) {
        std::array<float, 8> coefficients{};
        std::array<double, 8> delays{};
        const std::uint32_t used = std::min<std::uint32_t>(taps, 8u);
        for (std::uint32_t k = 0; k < used; ++k) {
            coefficients[k] = voice.fir[k];
            delays[k] = static_cast<double>(taps - k);
        }
        state.fir = native() ? carried_fir(coefficients.data(), delays.data(), used, authored_ratio_)
                             : delays_to_weights(coefficients.data(), delays.data(), used, authored_ratio_);
        state.fir_key_mode = static_cast<std::uint16_t>(taps);
        state.fir_key = key;
    }
    run_fir(state.fir, state.fir_history, samples, samples_, fir_scratch_);
}

// IIR: y[n] = c0 x[n] + c1 x[n-1] + c2 y[n-1] + c3 y[n-2] at 32 kHz, carried to the output rate through the analog
// filter both rates' bilinear transforms share (exact at DC, the same shape with the top octave compressed). AD2: the
// output stays float (the console's filter saturated at 16 bits; the output's true-peak limiter, audio_limiter.h, keeps
// the sum in range instead). {1, 0, 0, 0} passes the signal through.
AudioMixer::Biquad AudioMixer::make_iir(const std::array<float, 4>& key) const noexcept {
    Biquad f;
    const double b0 = key[0];
    const double b1 = key[1];
    const double a1 = key[2];
    const double a2 = key[3];
    if (native()) {
        const BiquadCoefficients c = matched_biquad(kAuthoredRate, rate_, b0, b1, a1, a2);
        f.b0 = c.b0;
        f.b1 = c.b1;
        f.b2 = c.b2;
        f.a1 = -c.a1;
        f.a2 = -c.a2;
        f.through = false;
        return f;
    }
    // z^-1 at 32 kHz = (A + B q) / (B + A q), q = z^-1 at the output rate.
    const double r = static_cast<double>(rate_) / kAuthoredRate;
    const double A = 1.0 - r;
    const double B = 1.0 + r;
    const double lead = b0 * B + b1 * A;
    const double trail = b0 * A + b1 * B;
    const double n0 = lead * B;
    const double n1 = lead * A + trail * B;
    const double n2 = trail * A;
    const double d0 = B * B - a1 * A * B - a2 * A * A;
    const double d1 = 2.0 * A * B - a1 * (A * A + B * B) - 2.0 * a2 * A * B;
    const double d2 = A * A - a1 * A * B - a2 * B * B;
    f.b0 = static_cast<float>(n0 / d0);
    f.b1 = static_cast<float>(n1 / d0);
    f.b2 = static_cast<float>(n2 / d0);
    f.a1 = static_cast<float>(-d1 / d0);
    f.a2 = static_cast<float>(-d2 / d0);
    f.through = false;
    return f;
}

void AudioMixer::apply_iir(VoiceState& state, const NebulaVoice& voice, float* samples) {
    const std::array<float, 4> key{voice.iir[0], voice.iir[1], voice.iir[2], voice.iir[3]};
    const bool through =
        voice.iir_on == 0u || (key[0] == kUnit && key[1] == 0.0f && key[2] == 0.0f && key[3] == 0.0f);
    // A filter's coefficients into `into`, its history kept.
    const auto take = [](Biquad& into, const Biquad& from) noexcept {
        into.b0 = from.b0;
        into.b1 = from.b1;
        into.b2 = from.b2;
        into.a1 = from.a1;
        into.a2 = from.a2;
        into.through = from.through;
    };
    const auto filter_for = [&]() {
        Biquad f;
        if (!through) {
            f = make_iir(key);
        }
        return f;
    };
    if (!state.iir_valid) {
        // A voice's start or a new rate: the filter as asked, no fade, its history kept (cleared at a start).
        take(state.iir, filter_for());
        state.iir_fade = 0u;
        state.iir_next_set = false;
        state.iir_key = key;
        state.iir_key_through = through;
        state.iir_valid = true;
    } else if (through != state.iir_key_through || (!through && key != state.iir_key)) {
        // A change: faded from the filter playing (AD3), or waiting for the fade under way to end.
        state.iir_key = key;
        state.iir_key_through = through;
        if (state.iir_fade != 0u) {
            state.iir_next = filter_for();
            state.iir_next_set = true;
        } else {
            state.iir_old = state.iir;
            take(state.iir, filter_for());
            state.iir_fade = kIirFade;
        }
    }
    if (state.iir.through && state.iir_fade == 0u) {
        // Passed as it is: only the history is kept, for a filter that comes in later.
        if (samples_ >= 2u) {
            state.iir.x2 = state.iir.y2 = samples[samples_ - 2u];
            state.iir.x1 = state.iir.y1 = samples[samples_ - 1u];
        } else if (samples_ == 1u) {
            state.iir.x2 = state.iir.y2 = state.iir.x1;
            state.iir.x1 = state.iir.y1 = samples[0];
        }
        return;
    }
    ++stats_.iir_renders;
    // One sample through `f`. A filter that ran away (past kRunawayLevel, or not a number) starts again from silence; a tail decayed
    // below any audible level is zero, so the feedback never runs on denormals.
    const auto run = [this](Biquad& f, float x) noexcept {
        float y = x;
        if (!f.through) {
            y = f.b0 * x + f.b1 * f.x1 + f.b2 * f.x2 + f.a1 * f.y1 + f.a2 * f.y2;
            if (!sane_level(y)) {
                f.x1 = f.x2 = f.y1 = f.y2 = 0.0f;
                y = 0.0f;
                filter_restarts_.fetch_add(1u, std::memory_order_relaxed);
            } else if (std::fabs(y) < 1e-25f) {
                y = 0.0f;
            }
        }
        f.x2 = f.x1;
        f.x1 = x;
        f.y2 = f.y1;
        f.y1 = y;
        return y;
    };
    for (std::uint32_t i = 0; i < samples_; ++i) {
        const float x0 = samples[i];
        float y0 = run(state.iir, x0);
        if (state.iir_fade != 0u) {
            const float old = run(state.iir_old, x0);
            const float w = static_cast<float>(kIirFade - state.iir_fade + 1u) / static_cast<float>(kIirFade);
            y0 = old + (y0 - old) * w;
            if (--state.iir_fade == 0u && state.iir_next_set) {
                // The change asked for during the fade: the next fade starts from the filter now playing.
                state.iir_old = state.iir;
                take(state.iir, state.iir_next);
                state.iir_next_set = false;
                state.iir_fade = kIirFade;
            }
        }
        samples[i] = y0;
    }
}

void AudioMixer::ramp_mix(float* destination, const float* source, float start, float delta) const {
    if (destination == nullptr || (start == 0.0f && delta == 0.0f)) {
        return;
    }
    for (std::uint32_t i = 0; i < samples_; ++i) {
        const float volume = start + delta * ramp_[i];
        destination[i] += source[i] * volume;
    }
}

void AudioMixer::make_ramp() {
    if (ramp_samples_ == samples_) {
        return;
    }
    ramp_samples_ = samples_;
    if (native()) {
        // One line from the last target to this one, its last sample on it: the game's envelopes have no flat steps.
        for (std::uint32_t i = 0; i < samples_; ++i) {
            ramp_[i] = static_cast<float>(i + 1u) / static_cast<float>(samples_);
        }
        return;
    }
    // The volume reaches its target 65 samples of 32 kHz into the subframe.
    const double authored_per_output = static_cast<double>(kAuthoredTickSamples) / samples_;
    for (std::uint32_t i = 0; i < samples_; ++i) {
        const double t = std::clamp((i * authored_per_output - 1.0) / 64.0, 0.0, 1.0);
        ramp_[i] = static_cast<float>(t);
    }
}

void AudioMixer::apply_way(VoiceState& state, const NebulaVoice& voice, float* samples) {
    const std::array<float, 3> asked{voice.place[0], voice.place[1], voice.place[2]};
    if (!std::isfinite(asked[0]) || !std::isfinite(asked[1]) || !std::isfinite(asked[2])) {
        return;
    }
    const bool first = !state.place_set;
    // The game says where once a frame: the sound glides there over the frame's subframes.
    constexpr float kGlide = 0.25f;
    for (std::size_t k = 0; k < 3u; ++k) {
        state.place[k] = first ? asked[k] : state.place[k] + (asked[k] - state.place[k]) * kGlide;
    }
    state.place_set = true;
    const float level = std::hypot(state.place[0], state.place[2]);
    const float distance = std::hypot(level, state.place[1]);
    if (distance > 1e-3f) {
        constexpr float kDegrees = 57.29577951f;
        state.ears.set_direction(std::atan2(state.place[0], -state.place[2]) * kDegrees,
                                 std::atan2(state.place[1], level) * kDegrees);
    }
    const BiquadCoefficients way = path_lowpass(rate_, distance, voice.occlusion);
    const float gain = occlusion_gain(voice.occlusion);
    if (first) {
        (void)state.way.reset(way);
        state.way_gain = gain;
        state.ears.clear();
    } else if (!(way == state.way.target())) {
        (void)state.way.set_target(way, samples_);
    }
    const float was = state.way_gain;
    for (std::uint32_t i = 0; i < samples_; ++i) {
        samples[i] = state.way.process_sample(samples[i]) * (was + (gain - was) * ramp_[i]);
    }
    state.way_gain = gain;
}

void AudioMixer::mix_sends(NebulaVoice& voice, const float* samples) {
    if (voice.forced_stop != 0u) {
        // Every target becomes half its current volume; the voice finishes once all are zero.
        bool silent = true;
        for (NebulaAudioSend& send : voice.sends) {
            send.target = halved(send.current);
            silent = silent && send.current == 0.0f;
        }
        if (silent) {
            voice.finished = 1u;
        }
    }
    for (NebulaAudioSend& send : voice.sends) {
        float* destination = bus(send.bus);
        if (destination == nullptr) {
            continue;
        }
        ramp_mix(destination, samples, send.current, send.target - send.current);
        send.current = send.target;
    }
}

// The surround panner: pan and front/rear positions pick quarter-sine gains; the volume ramps to its target; the
// effect send feeds effect lines 2 and 3 from the front and the panner's rear sends from the back. Placed, the gains are
// the law's (speaker_law.h panner_gains) and ramp from the last subframe's with the volume (point 7).
void AudioMixer::mix_panner(NebulaVoice& voice, VoiceState& state, const float* samples) {
    ++stats_.panner_renders;
    if (voice.forced_stop != 0u) {
        voice.panner_target = halved(voice.panner_volume);
        if (voice.panner_volume == 0.0f) {
            voice.finished = 1u;
        }
    }
    if (placed_) {
        const PannerGains law = panner_gains(voice.pan, voice.rear, rear_);
        const std::array<float, 4> gains{law.front_left, law.front_right, law.rear_left, law.rear_right};
        const std::array<float, 4>& was = state.placed_set ? state.placed_gains : gains;
        const float send = voice.panner_send;
        const float send_was = state.placed_set ? state.placed_send : send;
        const float current = voice.panner_volume;
        const float target = voice.panner_target;
        const std::array<std::uint32_t, 4> dry{kLeft, kRight, kSurroundLeft, kSurroundRight};
        const std::array<std::uint32_t, 4> wet{kEffect0 + 2u, kEffect0 + 3u, kPannerSendLeft, kPannerSendRight};
        const bool in_place = heard_in_place(voice);
        if (in_place) {
            std::array<float, kMaxSubframe> heard;
            for (std::uint32_t i = 0; i < samples_; ++i) {
                heard[i] = samples[i] * (current + (target - current) * ramp_[i]);
            }
            state.ears.process(headphones_.head(), heard.data(), ears_left_.data(), ears_right_.data(), samples_);
        }
        for (std::size_t i = 0; i < 4u; ++i) {
            const float start = was[i] * current;
            if (!in_place) {
                ramp_mix(bus(dry[i]), samples, start, gains[i] * target - start);
            }
            ramp_mix(bus(wet[i]), samples, start * send_was, gains[i] * target * send - start * send_was);
        }
        state.placed_gains = gains;
        state.placed_send = send;
        state.placed_set = true;
        voice.panner_volume = target;
        return;
    }
    const float left = pan_gain(1.0f - voice.pan);
    const float right = pan_gain(voice.pan);
    const float front = pan_gain(1.0f - voice.rear);
    const float back = pan_gain(voice.rear);
    const std::array<float, 4> gains{left * front, right * front, left * back, right * back};
    const std::array<std::uint32_t, 4> dry{kLeft, kRight, kSurroundLeft, kSurroundRight};
    const std::array<std::uint32_t, 4> wet{kEffect0 + 2u, kEffect0 + 3u, kPannerSendLeft, kPannerSendRight};
    const float current = voice.panner_volume;
    const float delta = voice.panner_target - current;
    const float send = voice.panner_send;
    for (std::size_t i = 0; i < 4u; ++i) {
        ramp_mix(bus(dry[i]), samples, gains[i] * current, gains[i] * delta);
        ramp_mix(bus(wet[i]), samples, gains[i] * current * send, gains[i] * delta * send);
    }
    voice.panner_volume = voice.panner_target;
}

// An effect line: the delayed signal (FIR'd before or after the sends) back into the delay with the line's input.
void AudioMixer::effects_begin() {
    const std::size_t n = samples_;
    if (native()) {
        // No echo line runs: the voices' sends gather in the lines' inputs for the network (render_native). The Auto
        // space follows the lines the game sets.
        for (std::size_t line = 0; line < effect_lines(); ++line) {
            std::fill_n(effect_states_[line].input.begin(), n, 0.0f);
        }
        if (dsp_.space == SpaceChoice::Auto && effects_ != nullptr) {
            bool changed = false;
            for (std::size_t line = 0; line < 4u; ++line) {
                changed = changed || effects_[line].generation != space_generation_[line] ||
                          effects_[line].subframes != space_subframes_[line];
                space_generation_[line] = effects_[line].generation;
                space_subframes_[line] = effects_[line].subframes;
            }
            if (changed) {
                network_.set_params(native_space());
            }
        }
        return;
    }
    // A line's row is written for [0, n) before its sends read it: no fill.
    std::array<std::array<float, kMaxSubframe>, 6> sends;
    const std::size_t lines = effect_lines();
    for (std::size_t line = 0; line < lines; ++line) {
        EffectState& e = effect_states_[line];
        std::fill_n(e.input.begin(), n, 0.0f);
        if (effects_ == nullptr) {
            continue;
        }
        const NebulaEffectLine& config = effects_[line < 4u ? line : line - 2u];
        if (config.generation != e.generation || config.subframes != e.subframes) {
            e.generation = config.generation;
            e.subframes = config.subframes;
            e.delay.assign(std::max<std::size_t>(
                               static_cast<std::size_t>(std::lround(config.subframes * static_cast<double>(rate_) /
                                                                    kSubframesPerSecond)),
                               1u),
                           0.0f);
            e.position = 0u;
            e.history_a.clear();
            e.history_b.clear();
        }
        if (config.filter == 0u || config.subframes == 0u) {
            continue;
        }
        ++stats_.effect_subframes;
        std::array<float, 8> key{};
        std::copy_n(config.fir, 8u, key.begin());
        if (e.fir.empty() || e.fir_key != key) {
            std::array<float, 8> coefficients{};
            std::array<double, 8> delays{};
            for (std::size_t k = 0; k < 8u; ++k) {
                coefficients[k] = config.fir[k];
                delays[k] = static_cast<double>(8u - k);
            }
            e.fir = delays_to_weights(coefficients.data(), delays.data(), 8u, authored_ratio_);
            e.fir_key = key;
        }
        float* delayed = sends[line].data();
        const std::size_t size = e.delay.size();
        for (std::size_t i = 0, at = e.position; i < n; ++i) {
            delayed[i] = e.delay[at];
            at = at + 1u == size ? 0u : at + 1u;
        }
        if ((config.filter & 1u) != 0u) {
            run_fir(e.fir, e.history_a, delayed, n, fir_scratch_);
        }
        std::copy_n(delayed, n, e.input.begin());
        if ((config.filter & 2u) != 0u) {
            run_fir(e.fir, e.history_b, e.input.data(), n, fir_scratch_);
        }
    }
    // The sends, after every line's feedback is in place (a line may send into another's input). A rear echo line
    // returns its line's left and right to the rear left and right, nothing else.
    const auto rear_return = [](std::uint32_t target) -> std::uint32_t {
        return target == kLeft ? static_cast<std::uint32_t>(kSurroundLeft)
                               : (target == kRight ? static_cast<std::uint32_t>(kSurroundRight)
                                                   : static_cast<std::uint32_t>(NEBULA_AUDIO_BUS_NONE));
    };
    for (std::size_t line = 0; line < lines && effects_ != nullptr; ++line) {
        const NebulaEffectLine& config = effects_[line < 4u ? line : line - 2u];
        if (config.filter == 0u || config.subframes == 0u) {
            continue;
        }
        for (const auto& [target, volume] : {std::pair{config.bus_a, config.volume_a},
                                             std::pair{config.bus_b, config.volume_b}}) {
            float* destination = bus(line < 4u ? target : rear_return(target));
            if (destination == nullptr || volume == 0.0f) {
                continue;
            }
            for (std::size_t i = 0; i < n; ++i) {
                destination[i] += sends[line][i] * volume;
            }
        }
    }
}

void AudioMixer::effects_end() {
    if (native()) {
        return;
    }
    const std::size_t n = samples_;
    if (!placed_) {
        // Two channels: the panner's rear effect sends, the left one subframe late, the right half a subframe late,
        // matrixed into effect lines 2 and 3.
        // Written for [0, n) by the delays before any read: no fill.
        std::array<float, kMaxSubframe> late_left;
        std::array<float, kMaxSubframe> late_right;
        panner_send_left_.process(buses_[kPannerSendLeft].data(), late_left.data(), n);
        panner_send_right_.process(buses_[kPannerSendRight].data(), late_right.data(), n);
        float* line2 = effect_states_[2].input.data();
        float* line3 = effect_states_[3].input.data();
        for (std::size_t i = 0; i < n; ++i) {
            line2[i] += kUnit * late_left[i] - kMatrix * late_right[i];
            line3[i] += -kMatrix * late_left[i] + kUnit * late_right[i];
        }
    } else if (rear_) {
        // Rear speakers (the law, point 5): each rear send into its rear echo line, no delay, no matrix.
        const float* send_left = buses_[kPannerSendLeft].data();
        const float* send_right = buses_[kPannerSendRight].data();
        float* line4 = effect_states_[4].input.data();
        float* line5 = effect_states_[5].input.data();
        for (std::size_t i = 0; i < n; ++i) {
            line4[i] += kRearEchoSend * send_left[i];
            line5[i] += kRearEchoSend * send_right[i];
        }
    }
    const std::size_t lines = effect_lines();
    for (std::size_t line = 0; line < lines && effects_ != nullptr; ++line) {
        EffectState& e = effect_states_[line];
        const NebulaEffectLine& config = effects_[line < 4u ? line : line - 2u];
        if (config.filter == 0u || config.subframes == 0u || e.delay.empty()) {
            continue;
        }
        const std::size_t size = e.delay.size();
        for (std::size_t i = 0, at = e.position; i < n; ++i) {
            e.delay[at] = sane_level(e.input[i]) ? e.input[i] : 0.0f;  // the loop keeps nothing absurd
            at = at + 1u == size ? 0u : at + 1u;
        }
        e.position = (e.position + n) % e.delay.size();
    }
}

void AudioMixer::set_dsp(const DspSettings& settings) {
    if (settings == dsp_) {
        return;
    }
    const DspSettings was = dsp_;
    dsp_ = settings;
    if (was.profile != dsp_.profile) {
        // Either way the echo lines and the network start silent: nothing one profile left sounds in the other.
        for (EffectState& state : effect_states_) {
            state.subframes = 0xFFFFu;
            state.fir.clear();
        }
        // The voices' filters are carried another way: taken anew, each from where its sound is.
        for (VoiceState& state : voice_states_) {
            state.fir_key_mode = 0xFFFFu;
            state.iir_valid = false;
        }
        network_.clear();
        headphones_.clear();
        fold_down_.clear();
        low_frequency_.clear();
        space_generation_.fill(0xFFFFFFFFu);
        apply_form();
    }
    if (was.headphones != dsp_.headphones) {
        headphones_.clear();
        for (VoiceState& state : voice_states_) {
            state.place_set = false;
        }
    }
    network_.set_params(native_space());
}

float AudioMixer::line_level(const NebulaEffectLine& config) noexcept {
    if (config.filter == 0u || config.subframes == 0u) {
        return 0.0f;
    }
    float level = 0.0f;
    if (config.bus_a != NEBULA_AUDIO_BUS_NONE && std::isfinite(config.volume_a)) level += std::fabs(config.volume_a);
    if (config.bus_b != NEBULA_AUDIO_BUS_NONE && std::isfinite(config.volume_b)) level += std::fabs(config.volume_b);
    return level;
}

SpaceParams AudioMixer::native_space() const noexcept {
    if (dsp_.space != SpaceChoice::Auto) {
        return space_preset(dsp_.space);
    }
    // Each running line as the network reads it: once round its loop the sound passes the FIR once or twice
    // (filter bits 1 and 2), so its gain is the FIR's DC gain to that power and its brightness the FIR's gain at
    // Nyquist over its DC gain to the same power.
    std::array<AuthoredEcho, 4> echoes{};
    std::size_t count = 0;
    for (std::size_t line = 0; line < 4u && effects_ != nullptr; ++line) {
        const NebulaEffectLine& config = effects_[line];
        const float level = line_level(config);
        if (level <= 0.0f) {
            continue;
        }
        double dc = 0.0, nyquist = 0.0;
        for (std::size_t k = 0; k < 8u; ++k) {
            dc += config.fir[k];
            nyquist += (k % 2u == 0u ? 1.0 : -1.0) * config.fir[k];
        }
        const double passes = ((config.filter & 1u) != 0u ? 1.0 : 0.0) + ((config.filter & 2u) != 0u ? 1.0 : 0.0);
        AuthoredEcho& echo = echoes[count++];
        echo.delay_seconds = static_cast<float>(config.subframes) / static_cast<float>(kSubframesPerSecond);
        echo.loop_gain = static_cast<float>(std::pow(std::fabs(dc), passes));
        echo.brightness = std::fabs(dc) > 1e-6 ? static_cast<float>(std::pow(std::min(std::fabs(nyquist) / std::fabs(dc), 1.0), passes)) : 0.0f;
        echo.level = level;
    }
    return space_from_echoes(std::span<const AuthoredEcho>(echoes.data(), count));
}

void AudioMixer::render_native(float gain) {
    const std::size_t n = samples_;
    // The sends: each echo line's input this subframe (the voices' sends; no line's feedback runs in this profile) at
    // the line's return level, and the panner's rear sends at the level of the lines the rear echo lines take theirs from.
    std::array<float, kMaxSubframe> send;
    std::fill_n(send.begin(), n, 0.0f);
    float rear_level = 0.0f;
    for (std::size_t line = 0; line < 4u && effects_ != nullptr; ++line) {
        const float level = line_level(effects_[line]);
        if (line == 2u || line == 3u) {
            rear_level += 0.5f * level;
        }
        if (level == 0.0f) {
            continue;
        }
        const float* input = effect_states_[line].input.data();
        for (std::size_t i = 0; i < n; ++i) {
            send[i] += level * input[i];
        }
    }
    if (rear_level != 0.0f) {
        const float* send_left = buses_[kPannerSendLeft].data();
        const float* send_right = buses_[kPannerSendRight].data();
        for (std::size_t i = 0; i < n; ++i) {
            send[i] += rear_level * kRearEchoSend * (send_left[i] + send_right[i]);
        }
    }
    std::array<std::array<float, kMaxSubframe>, FeedbackDelayNetwork::kLines> wet;
    std::array<float*, FeedbackDelayNetwork::kLines> lines{};
    for (std::size_t k = 0; k < lines.size(); ++k) {
        lines[k] = wet[k].data();
    }
    network_.process(send.data(), lines.data(), n);
    // The five buses: the inverted right joins the right as it is (as placed), each network line onto its two buses.
    std::array<float, kMaxSubframe> right;
    const float* plain_right = buses_[kRight].data();
    const float* inverted = buses_[kRightInverted].data();
    for (std::size_t i = 0; i < n; ++i) {
        right[i] = plain_right[i] + inverted[i];
    }
    const std::array<float*, 5> five{buses_[kLeft].data(), right.data(), buses_[kCenter].data(), buses_[kSurroundLeft].data(),
                                     buses_[kSurroundRight].data()};
    for (std::size_t k = 0; k < lines.size(); ++k) {
        for (std::size_t b = 0; b < five.size(); ++b) {
            const float g = network_gains_[k][b];
            if (g == 0.0f) {
                continue;
            }
            for (std::size_t i = 0; i < n; ++i) {
                five[b][i] += g * wet[k][i];
            }
        }
    }
    const std::array<const float*, 5> made{five[0], five[1], five[2], five[3], five[4]};
    if (device_placed_) {
        // Speakers of their own: the buses as they are (the stage folds what the device lacks), and the subwoofer feed.
        std::array<float, kMaxSubframe> lfe;
        low_frequency_.process(made.data(), lfe.data(), n);
        for (std::size_t i = 0; i < n; ++i) {
            frame_.push_back(made[0][i] * gain);
            frame_.push_back(made[1][i] * gain);
            frame_surround_.push_back(made[2][i] * gain);
            frame_surround_.push_back(made[3][i] * gain);
            frame_surround_.push_back(made[4][i] * gain);
            frame_lfe_.push_back(lfe[i] * gain);
        }
        return;
    }
    std::array<float, kMaxSubframe> out_left;
    std::array<float, kMaxSubframe> out_right;
    if (dsp_.headphones) {
        headphones_.process(made.data(), out_left.data(), out_right.data(), n);
        for (std::size_t i = 0; i < n; ++i) {
            out_left[i] += ears_left_[i];
            out_right[i] += ears_right_[i];
        }
    } else {
        const std::array<const float*, 8> channels{made[0], made[1], made[2], nullptr, made[3], made[4], nullptr, nullptr};
        fold_down_.process(channels.data(), out_left.data(), out_right.data(), n);
    }
    for (std::size_t i = 0; i < n; ++i) {
        frame_.push_back(out_left[i] * gain);
        frame_.push_back(out_right[i] * gain);
    }
}

// `size` bytes `offset` past the voice's wave, when they lie in the sound memory.
const std::byte* AudioMixer::wave_bytes(const NebulaVoice& voice, std::uint32_t offset, std::uint32_t size) const {
    const auto* wave = reinterpret_cast<const std::byte*>(voice.wave);
    if (voice.wave_end == nullptr) {
        return nullptr;
    }
    const auto available = static_cast<std::size_t>(voice.wave_end - voice.wave);
    return offset <= available && size <= available - offset ? wave + offset : nullptr;
}

}  // namespace galaxy::audio
