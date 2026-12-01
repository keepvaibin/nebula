// The platform's sound output: it pulls float samples on its own thread, as the device needs them.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <span>

#include "galaxy/speaker_law.h"

namespace galaxy::host {

// What each of a device's channels is (speaker_law.h), named from its bit or the platform's order, never by position.
using galaxy::audio::Speaker;

class AudioDevice {
public:
    // `frames` frames of speakers() channels into `out` at `rate` Hz; both change when the device does. On the device's
    // thread.
    using Render = std::function<void(float* out, std::uint32_t frames, std::uint32_t rate)>;

    virtual ~AudioDevice() = default;
    [[nodiscard]] virtual std::uint32_t rate() const = 0;
    virtual void start(Render render) = 0;
    virtual void set_paused(bool paused) = 0;
    // The channels opened, as of this render call (on the device's thread).
    [[nodiscard]] virtual std::span<const Speaker> speakers() const noexcept {
        static constexpr Speaker kStereo[] = {Speaker::Left, Speaker::Right};
        return kStereo;
    }
    // The speakers the device has (galaxy::audio::SpeakerKinds), whatever was opened; any thread.
    [[nodiscard]] virtual std::uint8_t reported() const noexcept { return galaxy::audio::kSpeakersFront; }
    // Every speaker the device has is wanted (a placed layout), else the front pair (a two-channel form).
    virtual void set_all_speakers(bool) {}
    // The frames given to the device that it has not played yet, as of the last call of the render function.
    [[nodiscard]] virtual std::uint32_t queued_frames() const { return 0u; }
};

// The output's fill (the frames kept queued ahead of the device) after a quiet spell: a period less, never under one period.
// Below it every engine pass runs the queue dry and plays the rest as silence; a fill raised to a buffer that is not a whole
// number of periods (280 frames at a period of 128) would otherwise step 280, 152, 24.
[[nodiscard]] constexpr std::uint32_t lowered_fill(std::uint32_t fill, std::uint32_t period) noexcept {
    return fill >= period * 2u ? fill - period : period;
}

// The system's default output, followed when it changes; with none, the clock pulls until one appears.
std::unique_ptr<AudioDevice> open_audio_device();
// No output: the clock pulls at `rate`.
std::unique_ptr<AudioDevice> open_null_audio_device(std::uint32_t rate);
// Names the calling thread (the device's) for profilers and the CPU report.
void set_audio_thread_name();

}  // namespace galaxy::host
