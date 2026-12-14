// SDL's sound output (audio_device.h): a stream with a pull callback; SDL follows the default device and converts to it.
// The stream takes the device's channel count, in SDL's order for that count (SDL_audio.h), so a device with more than
// two speakers gets each of them; when the default device changes, SDL gives the stream the new device's format (its
// device end, SDL_audio.c UpdateAudioStreamFormatsPhysical), which the callback reads and follows. The callback
// allocates nothing: it makes what SDL asks for in pieces no larger than the buffer made at start.
#include "galaxy/audio_device.h"
#include "galaxy/audio_dsp.h"
#include "galaxy/audio_pacing.h"

#include <SDL3/SDL.h>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if defined(__APPLE__) && TARGET_OS_IPHONE
#include "ios_host.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <span>
#include <vector>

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

constexpr std::uint32_t kMostChannels = 8u;
// The pieces the callback makes: four of the device's buffers, at least 10 ms (a device that names no buffer).
constexpr std::uint32_t kBuffersAPiece = 4u;

#if defined(__APPLE__) && TARGET_OS_IPHONE
class SdlAudioDevice;
SdlAudioDevice* g_device = nullptr;  // the open device, for the media-services reset (the main thread)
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
        if (!open_stream()) {
            std::fprintf(stderr, "[audio] no output: %s\n", SDL_GetError());
            channels_ = 2;
            fallback_ = open_null_audio_device(rate_);
            fallback_->start(render_);
            return;
        }
#if defined(__APPLE__) && TARGET_OS_IPHONE
        g_device = this;
        galaxy::ios::set_audio_reset_hook(&SdlAudioDevice::media_services_reset);
#endif
    }

    // The stream at the rate and channel count it had (start, and on iOS a return from the background or a reset of
    // the system's media services), resumed. False when SDL opens none.
    bool open_stream() {
        channels_ = playable_channels(device_channels_.load(std::memory_order_relaxed));
        const SDL_AudioSpec spec{SDL_AUDIO_F32, channels_, static_cast<int>(rate_)};
        stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &SdlAudioDevice::pull, this);
        if (stream_ == nullptr) {
            return false;
        }
        // The piece's buffer, made here for every channel count a device may take: nothing grows on SDL's thread.
        SDL_AudioSpec device{};
        int device_frames = 0;
        if (!SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream_), &device, &device_frames)) {
            device_frames = 0;
        }
        piece_frames_ = std::max(static_cast<std::uint32_t>(std::max(device_frames, 0)) * kBuffersAPiece, rate_ / 100u);
        out_.assign(static_cast<std::size_t>(piece_frames_) * kMostChannels, 0.0f);
        ramp_.set_rate(rate_);
        rise_.store(true, std::memory_order_release);
        SDL_ResumeAudioStreamDevice(stream_);
        return true;
    }

#if defined(__APPLE__) && TARGET_OS_IPHONE
    // The system's media services restarted (AVAudioSessionMediaServicesWereResetNotification): every audio object is
    // dead, so the stream is made again (main thread).
    static void media_services_reset() {
        SdlAudioDevice* const device = g_device;
        if (device == nullptr || device->fallback_ != nullptr) {
            return;
        }
        const bool was_open = device->stream_ != nullptr;
        if (was_open) {
            SDL_DestroyAudioStream(device->stream_);
            device->stream_ = nullptr;
        }
        if (!was_open) {
            return;  // in the background: the return opens it
        }
        std::fprintf(stderr, "[sound] media services reset: %s\n", device->open_stream() ? "stream reopened" : "no stream");
    }
#endif

    ~SdlAudioDevice() override {
#if defined(__APPLE__) && TARGET_OS_IPHONE
        if (g_device == this) {
            galaxy::ios::set_audio_reset_hook(nullptr);
            g_device = nullptr;
        }
#endif
        // Ends the callbacks before the buffer they write goes (SDL_DestroyAudioStream unbinds the stream under its
        // device's lock); the fallback joins its own thread.
        if (stream_ != nullptr) {
            SDL_DestroyAudioStream(stream_);
            stream_ = nullptr;
        }
        fallback_.reset();
    }

    [[nodiscard]] std::uint32_t queued_frames() const override {
#if defined(__APPLE__) && TARGET_OS_IPHONE
        // The output's own latency and IO buffer beside the stream's queue (a Bluetooth route adds 150 to 250 ms).
        return queued_.load(std::memory_order_relaxed) + galaxy::ios::output_latency_frames(rate_);
#else
        return queued_.load(std::memory_order_relaxed);
#endif
    }

    void set_paused(bool paused) override {
#if defined(__APPLE__) && TARGET_OS_IPHONE
        // The background (set_paused is the background's and the minimise's): the stream goes, SDL closes the queue,
        // and the session is let go so other apps' sound resumes; the return opens it again as it was.
        if (fallback_ == nullptr) {
            if (paused && stream_ != nullptr) {
                SDL_DestroyAudioStream(stream_);
                stream_ = nullptr;
                std::fprintf(stderr, "[sound] stream closed for background\n");
                galaxy::ios::release_audio_session();
            } else if (!paused && stream_ == nullptr) {
                std::fprintf(stderr, "[sound] stream %s\n", open_stream() ? "reopened" : "could not be reopened");
            }
            return;
        }
#endif
        if (stream_ != nullptr) {
            // The sound comes back rising from silence, not as a step (GainRamp).
            if (!paused) {
                rise_.store(true, std::memory_order_release);
            }
            (void)(paused ? SDL_PauseAudioStreamDevice(stream_) : SDL_ResumeAudioStreamDevice(stream_));
        }
        if (fallback_ != nullptr) {
            fallback_->set_paused(paused);
        }
    }

private:
    void set_device_channels(int channels) noexcept {
        device_channels_.store(playable_channels(channels), std::memory_order_relaxed);
    }

    // `additional` bytes of the stream's input are wanted of the `total` the device takes this time (SDL_AudioStreamCallback,
    // both in the stream's input format): `total` is the device's buffer as the stream sees it.
    static void SDLCALL pull(void* self, SDL_AudioStream* stream, int additional, int total) {
        auto* device = static_cast<SdlAudioDevice*>(self);
        // The device's end of the stream is the device's format; another device behind the default (a headset plugged in)
        // changes it, and the stream's input takes its channel count (the stream's lock is held here and is recursive).
        SDL_AudioSpec input{};
        SDL_AudioSpec output{};
        if (SDL_GetAudioStreamFormat(stream, &input, &output) && playable_channels(output.channels) != device->channels_) {
            device->set_device_channels(output.channels);
            input.channels = playable_channels(output.channels);
            if (SDL_SetAudioStreamFormat(stream, &input, nullptr)) {
                device->channels_ = input.channels;
            }
        }
        const auto channels = static_cast<std::uint32_t>(device->channels_);
        const std::uint32_t bytes_per_frame = channels * 4u;
        const auto frames = static_cast<std::uint32_t>(std::max(additional, 0)) / bytes_per_frame;
        const auto device_buffer = static_cast<std::uint32_t>(std::max(total, 0)) / bytes_per_frame;
        // What a piece's frames wait behind before they are heard (P-071): what the stream still queues (its input, put
        // before them) and the device's buffer, playing while this one fills.
        const auto before = [&] {
            const int queued = SDL_GetAudioStreamQueued(stream);
            const std::uint32_t waiting = queued > 0 ? static_cast<std::uint32_t>(queued) / bytes_per_frame : 0u;
            device->queued_.store(waiting + device_buffer, std::memory_order_relaxed);
        };
        if (device->rise_.exchange(false, std::memory_order_acquire)) {
            device->ramp_.from_silence();
        }
        // A device that takes 16 bits at this rate: its steps are made here, with noise shaping, and SDL's conversion then
        // changes nothing. (At another rate SDL makes the samples the device gets.)
        const bool sixteen = output.format == SDL_AUDIO_S16 && output.freq == input.freq;
        const auto render = [&](float* out, std::uint32_t piece) {
            device->render_(out, piece, device->rate_);
            device->ramp_.apply(out, piece, channels);
            if (sixteen) {
                device->shaper_.process(out, piece, channels);
            }
        };
        const auto put = [&](const float* out, std::size_t samples) {
            (void)SDL_PutAudioStreamData(stream, out, static_cast<int>(samples * sizeof(float)));
        };
        pull_in_pieces(frames, channels, device->out_.data(), device->piece_frames_, before, render, put);
    }

    std::uint32_t rate_ = 48000u;
    std::atomic<int> device_channels_{2};  // the device's channel count as SDL reports it (2 to 8)
    int channels_ = 2;                     // the stream's input: what render() writes (the device's thread)
    SDL_AudioStream* stream_ = nullptr;
    std::unique_ptr<AudioDevice> fallback_;
    Render render_;
    std::vector<float> out_;               // piece_frames_ x 8 channels, made at start
    std::uint32_t piece_frames_ = 0u;
    std::atomic<std::uint32_t> queued_{0u};
    GainRamp ramp_;                        // the device's thread
    galaxy::audio::NoiseShaper shaper_;    // the device's thread
    std::atomic<bool> rise_{false};        // the next pull rises from silence (started, or a pause ended)
};

}  // namespace

std::unique_ptr<AudioDevice> open_audio_device() {
    return std::make_unique<SdlAudioDevice>();
}

void set_audio_thread_name() {}

}  // namespace galaxy::host
