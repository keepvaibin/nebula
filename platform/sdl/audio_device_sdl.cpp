// SDL's sound output (audio_device.h): a stream with a pull callback; SDL follows the default device and converts to it.
// The stream takes the device's channel count, in SDL's order for that count (SDL_audio.h), so a device with more than
// two speakers gets each of them; when the default device changes, SDL gives the stream the new device's format (its
// device end, SDL_audio.c UpdateAudioStreamFormatsPhysical), which the callback reads and follows. The callback
// allocates nothing: it makes what SDL asks for in pieces no larger than the buffer made at start.
#include "galaxy/audio_device.h"
#include "galaxy/audio_pacing.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <span>
#include <vector>

namespace galaxy::host {
namespace {

using galaxy::audio::Speaker;

// SDL's channel order for each count (SDL_audio.h): 2 FL FR; 3 FL FR LFE; 4 FL FR BL BR; 5 FL FR LFE BL BR;
// 6 FL FR FC LFE BL BR; 7 FL FR FC LFE BC SL SR; 8 FL FR FC LFE BL BR SL SR. One channel is played as the front pair
// (SDL mixes it down).
constexpr Speaker kL = Speaker::Left, kR = Speaker::Right, kC = Speaker::Center, kLfe = Speaker::LowFrequency,
                  kBL = Speaker::BackLeft, kBR = Speaker::BackRight, kSL = Speaker::SideLeft, kSR = Speaker::SideRight,
                  kBC = Speaker::Other;
constexpr std::array<std::array<Speaker, 8>, 9> kOrder{{
    {kL, kR},
    {kL, kR},
    {kL, kR},
    {kL, kR, kLfe},
    {kL, kR, kBL, kBR},
    {kL, kR, kLfe, kBL, kBR},
    {kL, kR, kC, kLfe, kBL, kBR},
    {kL, kR, kC, kLfe, kBC, kSL, kSR},
    {kL, kR, kC, kLfe, kBL, kBR, kSL, kSR},
}};

[[nodiscard]] int playable_channels(int device_channels) noexcept {
    return std::clamp(device_channels, 2, 8);
}

[[nodiscard]] std::span<const Speaker> order_of(int channels) noexcept {
    const int count = playable_channels(channels);
    return std::span<const Speaker>(kOrder[static_cast<std::size_t>(count)].data(), static_cast<std::size_t>(count));
}

constexpr std::uint32_t kMostChannels = 8u;
// The pieces the callback makes: four of the device's buffers, at least 10 ms (a device that names no buffer).
constexpr std::uint32_t kBuffersAPiece = 4u;

class SdlAudioDevice final : public AudioDevice {
public:
    SdlAudioDevice() {
        SDL_AudioSpec device{};
        int device_frames = 0;
        if (SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &device, &device_frames)) {
            if (device.freq >= 8000 && device.freq <= 192000) {
                rate_ = static_cast<std::uint32_t>(device.freq);
            }
            set_device_channels(device.channels);
        }
    }

    [[nodiscard]] std::uint32_t rate() const override { return rate_; }

    [[nodiscard]] std::span<const Speaker> speakers() const noexcept override { return order_of(channels_); }

    [[nodiscard]] std::uint8_t reported() const noexcept override {
        return galaxy::audio::speaker_kinds(order_of(device_channels_.load(std::memory_order_relaxed)));
    }

    void start(Render render) override {
        render_ = std::move(render);
        channels_ = playable_channels(device_channels_.load(std::memory_order_relaxed));
        const SDL_AudioSpec spec{SDL_AUDIO_F32, channels_, static_cast<int>(rate_)};
        stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &SdlAudioDevice::pull, this);
        if (stream_ == nullptr) {
            std::fprintf(stderr, "[audio] no output: %s\n", SDL_GetError());
            channels_ = 2;
            fallback_ = open_null_audio_device(rate_);
            fallback_->start(render_);
            return;
        }
        // The piece's buffer, made here for every channel count a device may take: nothing grows on SDL's thread.
        SDL_AudioSpec device{};
        int device_frames = 0;
        if (!SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream_), &device, &device_frames)) {
            device_frames = 0;
        }
        piece_frames_ = std::max(static_cast<std::uint32_t>(std::max(device_frames, 0)) * kBuffersAPiece, rate_ / 100u);
        out_.assign(static_cast<std::size_t>(piece_frames_) * kMostChannels, 0.0f);
        SDL_ResumeAudioStreamDevice(stream_);
    }

    ~SdlAudioDevice() override {
        // Ends the callbacks before the buffer they write goes (SDL_DestroyAudioStream unbinds the stream under its
        // device's lock); the fallback joins its own thread.
        if (stream_ != nullptr) {
            SDL_DestroyAudioStream(stream_);
            stream_ = nullptr;
        }
        fallback_.reset();
    }

    [[nodiscard]] std::uint32_t queued_frames() const override { return queued_.load(std::memory_order_relaxed); }

    void set_paused(bool paused) override {
        if (stream_ != nullptr) {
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
        const auto render = [&](float* out, std::uint32_t piece) { device->render_(out, piece, device->rate_); };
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
};

}  // namespace

std::unique_ptr<AudioDevice> open_audio_device() {
    return std::make_unique<SdlAudioDevice>();
}

void set_audio_thread_name() {}

}  // namespace galaxy::host
