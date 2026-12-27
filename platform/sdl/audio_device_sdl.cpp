// SDL's sound output (audio_device.h): a stream with a pull callback; SDL follows the default device and converts to it.
// The stream takes the device's channel count, in SDL's order for that count (SDL_audio.h), so a device with more than
// two speakers gets each of them; when the default device changes, SDL gives the stream the new device's format (its
// device end, SDL_audio.c UpdateAudioStreamFormatsPhysical), which the callback reads and the maker follows.
//
// GH/84: the sound is made ahead, on a thread of this device's (ahead_output.h); the callback, on the system's own
// thread (PipeWire's realtime one), only hands it on: it waits for nothing and allocates nothing of ours.
#include "galaxy/ahead_output.h"
#include "galaxy/audio_device.h"
#include "galaxy/audio_dsp.h"
#include "galaxy/kept_output.h"
#include "galaxy/lost_streams.h"

#include <SDL3/SDL.h>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if defined(__APPLE__) && TARGET_OS_IPHONE
#include "ios_host.h"
#endif

// Android's streams the system takes back (lost_streams.h). The test builds it for the machine it runs on.
#if defined(__ANDROID__) || defined(NEBULA_LOST_STREAMS_TEST)
#define NEBULA_LOST_STREAMS 1
#else
#define NEBULA_LOST_STREAMS 0
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <span>
#include <string>
#include <utility>

namespace galaxy::host {
namespace {

using galaxy::audio::Speaker;

// SDL's channel order for each count: galaxy::audio::sdl_channel_order (speaker_law.h, tested there). One channel is
// played as the front pair (SDL mixes it down).
[[nodiscard]] int playable_channels(int device_channels) noexcept {
    return std::clamp(device_channels, 2, 8);
}

[[nodiscard]] std::span<const Speaker> order_of(int channels) noexcept {
    const int count = playable_channels(channels);
    return galaxy::audio::sdl_channel_order(count);
}

[[nodiscard]] std::int64_t now_ns() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The device's buffer, smaller where SDL's is for a game that makes its sound inside it: what is made ahead covers a slow
// sound frame now, so the buffer need not. PipeWire 5.3 ms of SDL's 21: with what is made ahead 25.6 ms wait at most, as
// against 21.3 (measured). Android 10 ms of 20, of which SDL keeps three. A user's own SDL_AUDIO_DEVICE_SAMPLE_FRAMES stays.
void ask_for_a_small_buffer([[maybe_unused]] std::uint32_t rate, [[maybe_unused]] StreamWay way) {
#if NEBULA_LOST_STREAMS
    if (way != StreamWay::Quick) {
        // SDL's own buffer, through the phone's usual mixer.
        (void)SDL_ResetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES);
        (void)SDL_SetHint(SDL_HINT_ANDROID_LOW_LATENCY_AUDIO, "0");
        return;
    }
#endif
#if defined(__ANDROID__)
    (void)SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, std::to_string(rate / 100u).c_str());
#elif defined(__linux__)
    const char* const driver = SDL_GetCurrentAudioDriver();
    if (driver != nullptr && std::strcmp(driver, "pipewire") == 0) {
        (void)SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "256");
    }
#endif
}

#if defined(__APPLE__) && TARGET_OS_IPHONE
class SdlAudioDevice;
SdlAudioDevice* g_device = nullptr;  // the open device, for the media-services reset (the main thread)
#elif NEBULA_LOST_STREAMS
class SdlAudioDevice;
// The device, for what SDL tells of its stream: set before the first stream opens, cleared after the last has closed.
std::atomic<SdlAudioDevice*> g_device{nullptr};
SDL_LogOutputFunction g_log = nullptr;
void* g_log_data = nullptr;
// SDL tells of a stream the system took back only in its log, on the device's thread and before it opens the next
// (SDL_aaudio.c AAUDIO_PlayDevice). CMakeLists.txt holds SDL's source to these words.
constexpr const char* kStreamLost = "Audio device triggered error";
void SDLCALL hear_log(void*, int category, SDL_LogPriority priority, const char* message);
bool SDLCALL hear_event(void*, SDL_Event* event);
#endif

class SdlAudioDevice final : public AudioDevice {
public:
    SdlAudioDevice() {
#if defined(__APPLE__) && TARGET_OS_IPHONE
        // Before the device opens SDL answers its placeholder (44100 Hz); every iPhone and iPad plays at 48 kHz, which
        // the session asks for (ios_host.mm set_audio_session), so nothing is resampled on the way.
        rate_ = 48000u;
#else
        SDL_AudioSpec device{};
        int device_frames = 0;
        if (SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &device, &device_frames)) {
            if (device.freq >= 8000 && device.freq <= 192000) {
                rate_ = static_cast<std::uint32_t>(device.freq);
            }
            set_device_channels(device.channels);
        }
#endif
    }

    [[nodiscard]] std::uint32_t rate() const override { return rate_; }

    [[nodiscard]] std::span<const Speaker> speakers() const noexcept override { return order_of(channels_); }

    [[nodiscard]] std::uint8_t reported() const noexcept override {
        return galaxy::audio::speaker_kinds(order_of(device_channels_.load(std::memory_order_relaxed)));
    }

    void start(Render render) override {
        render_ = std::move(render);
#if NEBULA_LOST_STREAMS
        g_device.store(this, std::memory_order_release);
        if (g_log == nullptr) {
            SDL_GetLogOutputFunction(&g_log, &g_log_data);
            SDL_SetLogOutputFunction(&hear_log, nullptr);
            (void)SDL_AddEventWatch(&hear_event, nullptr);
        }
#endif
        const bool plays = kept_.start(rate_, render_);
        if (!plays) {
            std::fprintf(stderr, "[audio] no output: %s; the clock pulls the sound and the output is tried again\n", SDL_GetError());
        }
#if defined(__APPLE__) && TARGET_OS_IPHONE
        g_device = this;
        galaxy::ios::set_audio_reset_hook(&SdlAudioDevice::media_services_reset);
#endif
    }

    // A stream at the game's rate and the device's channel count, silent until begin_stream (KeptOutput: the start, and again
    // after SDL had none to give). False when SDL opens none.
    bool prepare_stream() {
        close_stream();
        SDL_AudioSpec device{};
        int device_frames = 0;
#if !defined(__APPLE__) || !TARGET_OS_IPHONE
        if (SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &device, &device_frames)) {
            set_device_channels(device.channels);
        }
#endif
        if (wake_ == nullptr && (wake_ = SDL_CreateSemaphore(0u)) == nullptr) {
            return false;
        }
#if NEBULA_LOST_STREAMS
        losses_.opened();
        closing_.store(false, std::memory_order_release);
#endif
        ask_for_a_small_buffer(rate_, losses_.way());
        const SDL_AudioSpec spec{SDL_AUDIO_F32, playable_channels(device_channels_.load(std::memory_order_relaxed)), static_cast<int>(rate_)};
        SDL_AudioStream* const stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &SdlAudioDevice::pull, this);
        if (stream == nullptr) {
            return false;
        }
        // The ring is made here, for every channel count and more than any device's buffer: nothing grows on SDL's thread.
        if (!SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream), &device, &device_frames) || device.freq <= 0) {
            device_frames = 0;
        } else {
            device_frames = static_cast<int>(static_cast<std::int64_t>(std::max(device_frames, 0)) * rate_ / device.freq);
        }
        buffer_frames_.store(static_cast<std::uint32_t>(device_frames), std::memory_order_relaxed);
        ahead_.open(rate_, static_cast<std::uint32_t>(device_frames));
        const std::lock_guard<std::mutex> lock(stream_mutex_);
        stream_ = stream;
        stream_channels_ = spec.channels;
        return true;
    }

    bool begin_stream(bool paused) {
        const std::lock_guard<std::mutex> lock(stream_mutex_);
        channels_ = stream_channels_;
        paused_.store(paused, std::memory_order_relaxed);
        opens_.fetch_add(1u, std::memory_order_relaxed);
        std::fprintf(stderr, "[sound] stream open: %d channels at %u Hz, buffer %u frames, %u made ahead\n", channels_, rate_,
                     buffer_frames_.load(std::memory_order_relaxed), ahead_.target());
        if (start_maker() && (paused || SDL_ResumeAudioStreamDevice(stream_))) {
            return true;
        }
        stop_maker();  // the clock pulls the sound from here on
        return false;
    }

    bool start_maker() {
        making_.store(true, std::memory_order_release);
        maker_ = SDL_CreateThread(&SdlAudioDevice::make, "Nebula Audio", this);
        return maker_ != nullptr;
    }

    // No render call of the maker's runs or starts after this.
    void stop_maker() {
        if (maker_ != nullptr) {
            making_.store(false, std::memory_order_release);
            SDL_SignalSemaphore(wake_);
            SDL_WaitThread(std::exchange(maker_, nullptr), nullptr);
        }
    }

    // The maker's thread: blocks until enough is made, then a sleep until the device has taken some.
    static int SDLCALL make(void* self) {
        auto* const device = static_cast<SdlAudioDevice*>(self);
        (void)SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_TIME_CRITICAL);
        while (device->making_.load(std::memory_order_acquire)) {
#if NEBULA_LOST_STREAMS
            if (device->gone_.exchange(false, std::memory_order_acq_rel)) {
                (void)SDL_RunOnMainThread(&SdlAudioDevice::renew_stream, nullptr, false);
            }
#endif
            const bool made = !device->paused_.load(std::memory_order_relaxed) &&
                              device->ahead_.make_block([device](float* out, std::uint32_t frames) {
                                  device->channels_ = device->device_channels_.load(std::memory_order_relaxed);
                                  device->render_(out, frames, device->rate_);
                                  return static_cast<std::uint32_t>(device->channels_);
                              });
            if (!made) {
                SDL_WaitSemaphore(device->wake_);
            }
        }
        return 0;
    }

    // True when one was open.
    bool close_stream() {
        SDL_AudioStream* stream = nullptr;
        {
            const std::lock_guard<std::mutex> lock(stream_mutex_);
            stream = std::exchange(stream_, nullptr);
        }
        if (stream != nullptr) {
            SDL_DestroyAudioStream(stream);
        }
        stop_maker();
        return stream != nullptr;
    }

#if defined(__APPLE__) && TARGET_OS_IPHONE
    // The system's media services restarted (AVAudioSessionMediaServicesWereResetNotification): every audio object is
    // dead, so the stream is made again (main thread).
    static void media_services_reset() {
        SdlAudioDevice* const device = g_device;
        if (device == nullptr || !device->close_stream()) {
            return;  // in the background, or with no output yet: the next open is of the new services
        }
        std::fprintf(stderr, "[sound] media services reset: the stream is opened again\n");
        device->kept_.lost();
        device->kept_.try_now();
    }
#endif

#if NEBULA_LOST_STREAMS
    // The device's thread, before SDL opens the next stream. One lost once is SDL's to open again, at once.
    void stream_lost() {
        if (losses_.lost(now_ns() / 1'000'000)) {
            (void)SDL_RunOnMainThread(&SdlAudioDevice::renew_stream, nullptr, false);
        }
        // Until the main thread closes it, SDL opens no more than four a second.
        for (int i = 0; i < 25 && losses_.failing() && !closing_.load(std::memory_order_acquire); ++i) {
            SDL_Delay(10u);
        }
    }

    // The main thread, inside SDL's event pump: the system refused SDL the next stream, and SDL plays into nothing from here
    // on. Its audio part is started again, but not from in here: the maker's thread passes it on.
    void device_gone() {
        restart_ = true;
        gone_.store(true, std::memory_order_release);
        SDL_SignalSemaphore(wake_);
    }

    // The main thread (SDL_InitSubSystem is its). The stream goes, the clock pulls, and the next is opened after the pause.
    static void SDLCALL renew_stream(void*) {
        SdlAudioDevice* const device = g_device.load(std::memory_order_acquire);
        if (device == nullptr) {
            return;
        }
        device->closing_.store(true, std::memory_order_release);
        const std::int64_t pause = std::max(device->losses_.pause_ms(), LostStreams::kFirstPauseMs);
        device->kept_.renew([device, pause] {
            (void)device->close_stream();
            device->take_way(pause);
        }, std::chrono::milliseconds(pause));
    }

    void take_way(std::int64_t pause) {
        const StreamWay way = losses_.way();
        std::fprintf(stderr, "[sound] the system %s: the next opens in %lld ms, %s\n",
                     restart_ ? "gives no new stream" : "keeps taking the stream back", static_cast<long long>(pause),
                     way == StreamWay::Quick ? "as before" : way == StreamWay::Plain ? "without the low latency path" : "through OpenSL ES");
        const bool other = way == StreamWay::Other && !std::exchange(other_, way == StreamWay::Other);
        if (!std::exchange(restart_, false) && !other) {
            return;
        }
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        if (other_) {
            (void)SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "openslES");
        }
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
            (void)SDL_ResetHint(SDL_HINT_AUDIO_DRIVER);  // a system without it: whatever it has
            (void)SDL_InitSubSystem(SDL_INIT_AUDIO);
        }
    }
#endif

    ~SdlAudioDevice() override {
#if defined(__APPLE__) && TARGET_OS_IPHONE
        if (g_device == this) {
            galaxy::ios::set_audio_reset_hook(nullptr);
            g_device = nullptr;
        }
#endif
        // Ends the callbacks before the ring they read goes (SDL_DestroyAudioStream unbinds the stream under its device's
        // lock); the clock's thread and the maker's are joined.
        kept_.stop();
        (void)close_stream();
#if NEBULA_LOST_STREAMS
        g_device.store(nullptr, std::memory_order_release);
#endif
        SDL_DestroySemaphore(wake_);
    }

    [[nodiscard]] std::uint32_t queued_frames() const override {
#if defined(__APPLE__) && TARGET_OS_IPHONE
        // The output's own latency and IO buffer beside the stream's queue (a Bluetooth route adds 150 to 250 ms).
        return ahead_.queued(now_ns()) + galaxy::ios::output_latency_frames(rate_);
#else
        return ahead_.queued(now_ns());
#endif
    }

    [[nodiscard]] OutputReport report() const override {
        OutputReport report;
        report.rate = rate_;
        report.channels = static_cast<std::uint32_t>(device_channels_.load(std::memory_order_relaxed));
        report.buffer_frames = buffer_frames_.load(std::memory_order_relaxed);
        report.period_frames = ahead_.asked();
        report.fill_frames = ahead_.target();
        report.underruns = ahead_.shorts();
        report.low_frames = ahead_.lowest() != UINT32_MAX ? ahead_.lowest() : 0u;
        report.refused = ahead_.refused();
        report.opens = opens_.load(std::memory_order_relaxed);
        // Moves at an open, a cut, the first refused write and a change of the cover.
        report.changes = (report.opens << 48u) | ((report.underruns & 0xFFFFFFu) << 24u) | (report.refused != 0u ? 1u << 23u : 0u) |
                         (ahead_.cover() & 0x7FFFFFu);
        return report;
    }

    void set_paused(bool paused) override {
#if defined(__APPLE__) && TARGET_OS_IPHONE
        // The background (set_paused is the background's and the minimise's): the stream goes, SDL closes the queue,
        // and the session is let go so other apps' sound resumes; the return opens it again as it was.
        if (paused) {
            kept_.set_paused(true);
            if (close_stream()) {
                std::fprintf(stderr, "[sound] stream closed for background\n");
                galaxy::ios::release_audio_session();
                kept_.lost();
            }
        } else {
            kept_.set_paused(false);
            kept_.try_now();
        }
#else
        // The clock first when it pulls: then the stream, if there is one.
        kept_.set_paused(paused);
        const std::lock_guard<std::mutex> lock(stream_mutex_);
        if (stream_ != nullptr) {
            // While paused nothing is made; the sound comes back from where it stopped, rising from silence, not as a step.
            paused_.store(paused, std::memory_order_relaxed);
            if (!paused) {
                ahead_.rise();
                SDL_SignalSemaphore(wake_);
            }
            (void)(paused ? SDL_PauseAudioStreamDevice(stream_) : SDL_ResumeAudioStreamDevice(stream_));
        }
#endif
    }

private:
    void set_device_channels(int channels) noexcept {
        device_channels_.store(playable_channels(channels), std::memory_order_relaxed);
    }

    // `additional` bytes of the stream's input are wanted of the `total` the device takes this time (SDL_AudioStreamCallback,
    // both in the stream's input format): `total` is the device's buffer as the stream sees it.
    static void SDLCALL pull(void* self, SDL_AudioStream* stream, int additional, int total) {
        auto* const device = static_cast<SdlAudioDevice*>(self);
        // The device's end of the stream is the device's format; another device behind the default (a headset plugged in)
        // changes it, and what is made from now on takes its channel count.
        SDL_AudioSpec input{};
        SDL_AudioSpec output{};
        if (!SDL_GetAudioStreamFormat(stream, &input, &output) || input.channels <= 0) {
            return;
        }
        device->set_device_channels(output.channels);
        const std::uint32_t bytes_per_frame = static_cast<std::uint32_t>(input.channels) * 4u;
        const auto frames_in = [bytes_per_frame](int bytes) { return static_cast<std::uint32_t>(std::max(bytes, 0)) / bytes_per_frame; };
        // A device that takes 16 bits at this rate: its steps are made here, with noise shaping, and SDL's conversion then
        // changes nothing. (At another rate SDL makes the samples the device gets.)
        const bool sixteen = output.format == SDL_AUDIO_S16 && output.freq == input.freq;
        const auto put = [&](float* samples, std::uint32_t frames, std::uint32_t channels) {
            if (static_cast<int>(channels) != input.channels) {
                // The stream's input takes the layout these were made in (its lock is held here and is recursive).
                SDL_AudioSpec made = input;
                made.channels = static_cast<int>(channels);
                if (!SDL_SetAudioStreamFormat(stream, &made, nullptr)) {
                    return false;
                }
                input = made;
            }
            if (sixteen) {
                device->shaper_.process(samples, frames, channels);
            }
            return SDL_PutAudioStreamData(stream, samples, static_cast<int>(frames * channels * 4u));
        };
        // What these frames wait behind before they are heard (P-071): what the stream still queues and the device's buffer,
        // playing while this one fills.
        device->ahead_.pull(now_ns(), frames_in(additional), frames_in(SDL_GetAudioStreamQueued(stream)), frames_in(total), put);
        SDL_SignalSemaphore(device->wake_);
    }

    std::uint32_t rate_ = 48000u;
    std::atomic<int> device_channels_{2};  // the device's channel count as SDL reports it (2 to 8)
    int channels_ = 2;                     // what render() makes now (the thread that calls it: the maker's, or the clock's)
    std::mutex stream_mutex_;              // the stream, its channel count and the maker's start
    SDL_AudioStream* stream_ = nullptr;
    int stream_channels_ = 2;
    Render render_;
    galaxy::host::AheadOutput ahead_;      // the maker's thread and the device's
    SDL_Semaphore* wake_ = nullptr;        // the device took some, or the maker is to look again
    SDL_Thread* maker_ = nullptr;
    std::atomic<bool> making_{false};
    std::atomic<bool> paused_{false};
    std::atomic<std::uint32_t> buffer_frames_{0u};  // the device's, at rate_
    std::atomic<std::uint64_t> opens_{0u};
    LostStreams losses_;
#if NEBULA_LOST_STREAMS
    std::atomic<bool> closing_{false};
    std::atomic<bool> gone_{false};
    bool restart_ = false;  // SDL's audio part is started again with the next stream (the main thread)
    bool other_ = false;    // through the system's other interface since the last (the main thread)
#endif
    galaxy::audio::NoiseShaper shaper_;    // the device's thread
    KeptOutput kept_{{[this] { return prepare_stream(); }, [this](bool paused) { return begin_stream(paused); }, [this] { channels_ = 2; }}};
};

#if NEBULA_LOST_STREAMS
void SDLCALL hear_log(void*, int category, SDL_LogPriority priority, const char* message) {
    g_log(g_log_data, category, priority, message);
    if (category == SDL_LOG_CATEGORY_AUDIO && priority >= SDL_LOG_PRIORITY_ERROR && std::strstr(message, kStreamLost) != nullptr) {
        if (SdlAudioDevice* const device = g_device.load(std::memory_order_acquire); device != nullptr) {
            device->stream_lost();
        }
    }
}

bool SDLCALL hear_event(void*, SDL_Event* event) {
    if (event->type == SDL_EVENT_AUDIO_DEVICE_REMOVED && !event->adevice.recording) {
        if (SdlAudioDevice* const device = g_device.load(std::memory_order_acquire); device != nullptr) {
            device->device_gone();
        }
    }
    return true;  // the watch only looks
}
#endif

}  // namespace

std::unique_ptr<AudioDevice> open_audio_device() {
    return std::make_unique<SdlAudioDevice>();
}

void set_audio_thread_name() {}

}  // namespace galaxy::host
