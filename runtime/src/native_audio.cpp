// The game's sound on every host (native_audio.h): the native mixer's frames at the master volume with the remote speaker
// added, pulled by the output device (audio_device.h), and given to the host's extensions (host_extension.h).
#include "galaxy/native_audio.h"
#include "galaxy/host_extension.h"
#include "galaxy/launch_args.h"

#include "galaxy/audio_device.h"
#include "galaxy/audio_kernels.h"
#include "galaxy/audio_mixer.h"
#include "galaxy/audio_pacing.h"
#include "galaxy/benchmark_cover.h"
#include "galaxy/luma_audio_service.h"
#include "galaxy/runtime_settings.h"
#include "galaxy/wiimote_speaker.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <span>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace galaxy::host {
namespace {

[[nodiscard]] std::int64_t steady_ns(std::chrono::steady_clock::time_point at) noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(at.time_since_epoch()).count();
}

// No output: pulled by the host's clock, as a device would (PullClock: the rate's frames each second, none lost to the
// steps' rounding). Its thread is joined by the destructor.
class NullAudioDevice final : public AudioDevice {
public:
    explicit NullAudioDevice(std::uint32_t rate) : rate_(rate) {}

    ~NullAudioDevice() override {
        {
            std::lock_guard<std::mutex> lock(lock_);
            stopping_ = true;
        }
        wake_.notify_one();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    [[nodiscard]] std::uint32_t rate() const override { return rate_; }

    void start(Render render) override {
        if (thread_.joinable()) {
            return;
        }
        thread_ = std::thread([this, render = std::move(render)] {
            set_audio_thread_name();
            constexpr std::int64_t kStepsPerSecond = 200;
            const std::chrono::nanoseconds step(PullClock::kSecondNs / kStepsPerSecond);
            std::vector<float> out(static_cast<std::size_t>(PullClock::most_frames(rate_)) * speakers().size());
            PullClock clock;
            auto next = std::chrono::steady_clock::now();
            clock.start(steady_ns(next), rate_);
            std::unique_lock<std::mutex> lock(lock_);
            for (;;) {
                next += step;
                // Behind by more than PullClock's limit (a debugger, a hitch): the schedule starts again from now, as
                // the clock does.
                const auto now = std::chrono::steady_clock::now();
                if (next + std::chrono::nanoseconds(PullClock::kMostBehindNs) < now) {
                    next = now + step;
                }
                if (wake_.wait_until(lock, next, [this] { return stopping_; })) {
                    return;
                }
                lock.unlock();
                const std::uint32_t frames = clock.take(steady_ns(std::chrono::steady_clock::now()));
                if (frames != 0u && !paused_.load(std::memory_order_relaxed)) {
                    render(out.data(), frames, rate_);
                }
                lock.lock();
            }
        });
    }

    void set_paused(bool paused) override { paused_.store(paused, std::memory_order_relaxed); }

private:
    const std::uint32_t rate_;
    std::atomic<bool> paused_{false};
    std::mutex lock_;
    std::condition_variable wake_;
    bool stopping_ = false;  // under lock_
    std::thread thread_;
};

}  // namespace

std::unique_ptr<AudioDevice> open_null_audio_device(std::uint32_t rate) {
    return std::make_unique<NullAudioDevice>(rate);
}

struct NativeGameAudio::State {
    // The device, set once at the setup and never cleared: its render calls go on until its destructor returns, and by then
    // `owned` holds nothing (a unique_ptr's reset clears it before it deletes).
    AudioDevice* device{};
    std::unique_ptr<AudioDevice> owned;
    std::unique_ptr<galaxy::audio::AudioMixer> mixer;
    float master{1.0f};
    bool master_started{};
    // 1 while heard, 0 while the window is in the background with focus_loss=mute; ramped across a frame on a change.
    std::vector<float> speaker_frame;  // the remote speaker's frame on its own, while the master ramps
    std::vector<float> mods;           // the mods' voices and streams (luma_audio::mix), before the master
    // The frames made and not yet pulled, in the form they were made in, and their placing on the device's speakers
    // (speaker_law.h); the device's thread only.
    galaxy::audio::SpeakerStage stage;
    std::vector<float> front;  // a frame's left and right, then its center and rear (placed), on their way to the stage
    std::vector<float> apart;
    std::vector<float> low_frequency;  // the Native profile's subwoofer feed (placed), on its way to the stage
    std::function<void()> tick;
    std::atomic<bool> running{false};
    bool started{};
    std::uint64_t output_changes_told{};  // the output's report last said (take_output_note)
    OutputReport output_told{};
    std::uint64_t restarts_told{};
    std::chrono::steady_clock::time_point restarts_due{}, underruns_due{};  // when a count alone may be said again


    void render(float* out, std::uint32_t frames, std::uint32_t rate) {
        const std::span<const Speaker> speakers = device->speakers();
        // The device's report goes to the Speakers row and the game's mode; a placed layout asks the device for every
        // speaker it has (the law, points 2 and 10).
        const std::uint8_t reported = device->reported();
        galaxy::audio::publish_device_speakers(reported);
        const galaxy::SpeakerChoice choice = galaxy::get_sound_settings().audio.speakers;
        device->set_all_speakers(galaxy::audio::resolve_speakers(choice, reported).placed());
        // What waits was made at another rate: it is dropped, and the next frames fade in.
        if (mixer->rate() != rate) {
            mixer->set_rate(rate);
            stage.clear();
        }
        stage.render(
            out, speakers, reported, choice, frames, rate,
            [this] {
                const std::size_t before = stage.waiting();
                if (running.load(std::memory_order_acquire)) {
                    tick();
                }
                return stage.waiting() > before;
            },
            [this](const galaxy::audio::PlayedLayout& played) { mixer->set_layout(played.placed(), played.rear()); });
        // What the mixer made and has not been played: what waits here, what waits in the limiter's lookahead, what just
        // went out and what the device holds. A movie's picture follows this.
        const std::uint64_t unplayed = stage.waiting() + stage.latency() + frames + device->queued_frames();
        mixer->movie().set_unplayed(unplayed, rate);
    }
};

NativeGameAudio::NativeGameAudio() : state_(std::make_unique<State>()) {}
// The device first, while state_ is still held: its render calls read everything there and make the game's frames through
// this object, and its destructor returns only when none runs.
NativeGameAudio::~NativeGameAudio() { state_->owned.reset(); }

void NativeGameAudio::setup(NebulaVoice* voices, std::uint32_t count, const NebulaEffectLine* effects,
                            bool device) {
    State& s = *state_;
    std::uint32_t rate = 48000u;
    if (device) {
        // An extension's NEBULA_EXT_NO_SOUND_DEVICE: the clock pulls, nothing reaches a device.
        s.owned = (galaxy::extensions::flags() & NEBULA_EXT_NO_SOUND_DEVICE) != 0u ? open_null_audio_device(rate)
                                                                                   : open_audio_device();
        s.device = s.owned.get();
        rate = s.device->rate();
    }
    if (s.device != nullptr) {
        const std::uint8_t reported = s.device->reported();
        galaxy::audio::publish_device_speakers(reported);
        s.device->set_all_speakers(
            galaxy::audio::resolve_speakers(galaxy::get_sound_settings().audio.speakers, reported).placed());
    }
    s.mixer = std::make_unique<galaxy::audio::AudioMixer>(rate);
    s.mixer->setup(voices, count, effects);
    const galaxy::RuntimeAudioSettings audio = galaxy::get_sound_settings().audio;
    s.mixer->set_category_gains({1.0f, audio.music, audio.voice, audio.sfx, audio.ambience, audio.cutscene});
}

void NativeGameAudio::grow(NebulaVoice* voices, std::uint32_t count) {
    State& s = *state_;
    if (s.mixer != nullptr) {
        s.mixer->set_voices(voices, count);
    }
}

void NativeGameAudio::start(std::function<void()> tick) {
    State& s = *state_;
    if (s.device != nullptr && !s.started) {
        s.started = true;
        s.tick = std::move(tick);
        s.device->start([&s](float* out, std::uint32_t frames, std::uint32_t rate) { s.render(out, frames, rate); });
    }
    s.running.store(true, std::memory_order_release);
}

void NativeGameAudio::stop() {
    state_->running.store(false, std::memory_order_release);
}

void NativeGameAudio::mix(float gain, std::uint32_t used) {
    if (state_->mixer != nullptr) {
        state_->mixer->mix(gain, used);
    }
}

// The frame: the master volume (ramped across the frame from the last one's), the remote speaker, the output's samples.
void NativeGameAudio::frame() {
    if (state_->mixer == nullptr) {
        return;
    }
    State& s = *state_;
    const std::span<const float> samples = s.mixer->end_frame();
    const std::span<const float> apart = s.mixer->surround();
    const std::span<const float> low_frequency = s.mixer->low_frequency();
    // The player's sound profile (audio_dsp.h), taken between frames: the next frame is mixed in it.
    s.mixer->set_dsp(galaxy::audio::dsp_settings());
    const galaxy::RuntimeAudioSettings audio = galaxy::get_sound_settings().audio;
    // A mod's music (audio.music) fades the game's own out and back.
    s.mixer->set_category_gains({1.0f, audio.music * galaxy::luma_audio::game_music_share(), audio.voice, audio.sfx, audio.ambience, audio.cutscene});
    // Muted in the background: the mix goes on at full pace and the master ramps to silence, so nothing clicks. Under
    // the benchmark's cover the master fades with it (benchmark_cover.h).
    const bool muted = galaxy::background_muted();
    const float target = (muted || audio.master < 0.0f) ? 0.0f : std::min(audio.master, 4.0f) * galaxy::bench::cover_audible();
    const float start = s.master_started ? s.master : target;
    s.master_started = true;
    s.master = target;
    const std::size_t frames = samples.size() / 2u;
    if (frames == 0u) {
        return;
    }
    s.front.resize(frames * 2u);
    const std::span<float> out(s.front.data(), frames * 2u);
    // The mods' sound (LumaCore audio, services/audio.md) joins the game's front left and right before the master
    // volume, each bus at the player's volume for it: effects and ui follow Sound effects.
    const float buses[4] = {audio.sfx, audio.sfx, audio.voice, audio.music};
    s.mods.assign(frames * 2u, 0.0f);
    const bool mods = galaxy::luma_audio::mix(s.mods.data(), frames, s.mixer->rate(), buses);
    for (std::size_t i = 0; i < frames; ++i) {
        const float gain = start + (target - start) * static_cast<float>(i + 1u) / static_cast<float>(frames);
        out[i * 2u] = (mods ? samples[i * 2u] + s.mods[i * 2u] : samples[i * 2u]) * gain;
        out[i * 2u + 1u] = (mods ? samples[i * 2u + 1u] + s.mods[i * 2u + 1u] : samples[i * 2u + 1u]) * gain;
    }
    s.apart.resize(apart.empty() ? 0u : frames * 3u);
    if (!apart.empty()) {
        for (std::size_t i = 0; i < frames; ++i) {
            const float gain = start + (target - start) * static_cast<float>(i + 1u) / static_cast<float>(frames);
            for (std::size_t k = 0; k < 3u; ++k) {
                s.apart[i * 3u + k] = apart[i * 3u + k] * gain;
            }
        }
    }
    s.low_frequency.resize(low_frequency.size() == frames ? frames : 0u);
    for (std::size_t i = 0; i < s.low_frequency.size(); ++i) {
        const float gain = start + (target - start) * static_cast<float>(i + 1u) / static_cast<float>(frames);
        s.low_frequency[i] = low_frequency[i] * gain;
    }
    // The remote speaker has no bus in the mix: the master volume (the mute and the benchmark's cover with it) is applied to it
    // here, up to 1. Silent, it stops listening and drops what arrived meanwhile.
    const float speaker_target = std::min(target, 1.0f);
    const float speaker_start = std::min(start, 1.0f);
    galaxy::input::speaker::Speaker& speaker = galaxy::input::speaker::game_speaker();
    if (speaker_start == speaker_target) {
        speaker.mix(out, s.mixer->rate(), audio.wiimote_speaker * speaker_target);
        // A mod's own speaker-bus sound (audio 1.2): a second ring, so the game's and the mods' each have one writer.
        galaxy::input::speaker::mod_speaker().mix(out, s.mixer->rate(), audio.wiimote_speaker * speaker_target);
    } else {
        s.speaker_frame.assign(frames * 2u, 0.0f);
        speaker.mix(s.speaker_frame, s.mixer->rate(), audio.wiimote_speaker);
        galaxy::input::speaker::mod_speaker().mix(s.speaker_frame, s.mixer->rate(), audio.wiimote_speaker);
        for (std::size_t i = 0; i < frames; ++i) {
            const float gain = speaker_start + (speaker_target - speaker_start) * static_cast<float>(i + 1u) / static_cast<float>(frames);
            out[i * 2u] += s.speaker_frame[i * 2u] * gain;
            out[i * 2u + 1u] += s.speaker_frame[i * 2u + 1u] * gain;
        }
    }
    // Mono (the game's mode 0 already pans nothing): the mean of the two channels on both.
    const galaxy::audio::PlayedLayout form =
        s.device != nullptr ? s.stage.form() : galaxy::audio::resolve_speakers(audio.speakers, galaxy::audio::kSpeakersFront);
    if (form.two == galaxy::audio::TwoChannel::Mono) {
        galaxy::audio::fold_to_mono(out, {});
    }
    // MONO SOUND (accessibility): on any speakers or headphones, the remote speaker's and the mods' sound with the rest.
    if (galaxy::get_sound_settings().mono_audio) {
        galaxy::audio::fold_to_mono(out, s.apart);
    }
    galaxy::luma_audio::tap_output(out.data(), frames, s.mixer->rate());  // what the player hears, to mods' taps
    const bool trace_first = ::galaxy::diagnosing(::galaxy::kDiagnoseFileReads);
    static bool first_sound = false;
    if (trace_first && !first_sound && std::any_of(out.begin(), out.end(), [](float value) { return value != 0.0f; })) {
        first_sound = true;
        std::fprintf(stderr, "[read] first sound\n");
    }
    if (galaxy::extensions::hears_sound()) {
        galaxy::extensions::sound(out.data(), static_cast<std::uint32_t>(frames), 2u, s.mixer->rate());
    }
    // AD2/AU7: no clip here. The stage's true-peak limiter, on the device's speakers as placed, keeps the sound under
    // -1 dBTP without clipping it (audio_limiter.h). Without a device nothing pulls: the frame goes no further than the extensions.
    if (s.device != nullptr) {
        s.stage.push(out, s.apart, s.low_frequency);
    }
}

int NativeGameAudio::movie_audio(const void* record, std::uint32_t size) {
    if (state_->mixer == nullptr) {
        return 0;
    }
    galaxy::audio::MovieAudio& movie = state_->mixer->movie();
    if (record == nullptr) {
        return static_cast<int>(movie.room());
    }
    return movie.push(static_cast<const std::uint8_t*>(record), size) ? 1 : 0;
}

double NativeGameAudio::movie_audio_position() {
    return state_->mixer != nullptr ? state_->mixer->movie().position() : 0.0;
}

void NativeGameAudio::movie_audio_open(std::uint32_t rate, bool mono) {
    if (state_->mixer != nullptr) {
        state_->mixer->movie().open(mono, rate);
    }
}

void NativeGameAudio::movie_audio_gain(float gain, std::uint32_t milliseconds) {
    if (state_->mixer != nullptr) {
        state_->mixer->movie().set_gain(gain, static_cast<std::int32_t>(std::min<std::uint32_t>(milliseconds, 60000u)));
    }
}

void NativeGameAudio::movie_audio_control(std::uint32_t what) {
    if (state_->mixer == nullptr) {
        return;
    }
    galaxy::audio::MovieAudio& movie = state_->mixer->movie();
    switch (what) {
    case NEBULA_MOVIE_AUDIO_CLOSE:
        movie.close();
        break;
    case NEBULA_MOVIE_AUDIO_RESET:
        movie.reset();
        break;
    case NEBULA_MOVIE_AUDIO_RESUME:
        movie.resume();
        break;
    default:
        break;
    }
}


// The device stopped while the app is out of sight (the player's OS may stop it anyway).
void NativeGameAudio::set_paused(bool paused) {
    if (state_->device != nullptr) {
        state_->device->set_paused(paused);
    }
}

std::string NativeGameAudio::stats_line() const {
    if (state_->mixer == nullptr) {
        return "not set up";
    }
    const galaxy::audio::AudioMixerStats& s = state_->mixer->stats();
    std::ostringstream line;
    line << "rate=" << state_->mixer->rate() << " frames=" << s.frames << " subframes=" << s.subframes
         << " voice-renders=" << s.voice_renders << " pcm=" << s.pcm_renders
         << " oscillators=" << s.oscillator_renders << " noise=" << s.noise_renders << " fir=" << s.fir_renders
         << " iir=" << s.iir_renders << " panner=" << s.panner_renders << " effect-subframes=" << s.effect_subframes
         << " stream-frames=" << s.stream_frames << " unresolved=" << s.unresolved_reads
         << " mix-ms=" << s.mix_ns / 1000000u << " mix-most-us=" << s.mix_most_ns / 1000u << " late-mixes=" << s.late_mixes;
    if (state_->device != nullptr) {
        const OutputReport output = state_->device->report();
        line << " fill=" << output.fill_frames << " underruns=" << output.underruns << " low=" << output.low_frames
             << " refused=" << output.refused;
    }
    return line.str();
}

std::string NativeGameAudio::take_output_note() {
    State& s = *state_;
    if (s.device == nullptr) {
        return {};
    }
    // A count that only grows (a voice's filter started again, or the output ran dry with nothing else changed) is said
    // once a minute at most: a player's log shows it, and a machine that keeps failing does not fill the log.
    const auto now = std::chrono::steady_clock::now();
    const std::uint64_t restarts = s.mixer != nullptr ? s.mixer->filter_restarts() : 0u;
    std::ostringstream line;
    if (restarts != s.restarts_told && now >= s.restarts_due) {
        s.restarts_told = restarts;
        s.restarts_due = now + std::chrono::minutes(1);
        line << "voice filters gave a value that was not a number and started again, " << restarts << " times so far";
        return line.str();
    }
    const OutputReport output = s.device->report();
    if (output.changes == s.output_changes_told) {
        return {};
    }
    const OutputReport& told = s.output_told;
    const bool only_dry = output.underruns != told.underruns && output.rate == told.rate && output.channels == told.channels &&
                          output.buffer_frames == told.buffer_frames && output.period_frames == told.period_frames &&
                          output.fill_frames == told.fill_frames && output.refused == told.refused;
    if (only_dry && now < s.underruns_due) {
        return {};
    }
    s.output_changes_told = output.changes;
    s.output_told = output;
    s.underruns_due = now + std::chrono::minutes(1);
    line << "output " << output.rate << " Hz, " << output.channels << " channels, buffer " << output.buffer_frames
         << ", period " << output.period_frames << ", fill " << output.fill_frames << " frames, under-runs "
         << output.underruns;
    if (output.refused != 0u) {
        line << ", writes refused " << output.refused;
    }
    return line.str();
}

}  // namespace galaxy::host
