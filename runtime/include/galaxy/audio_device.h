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

// The output as opened, for the sound's stats line and the log (read on any thread; 0 where a device has no such
// number). `changes` moves at each open and each change of the fill or the under-runs.
struct OutputReport {
    std::uint32_t rate = 0u;
    std::uint32_t channels = 0u;
    std::uint32_t buffer_frames = 0u;
    std::uint32_t period_frames = 0u;
    std::uint32_t fill_frames = 0u;
    std::uint64_t underruns = 0u;  // wakes that found the device holding nothing
    std::uint32_t low_frames = 0u;  // the fewest left made when the device took its own (SDL's output)
    std::uint64_t refused = 0u;     // writes the system refused (SDL's output)
    std::uint64_t changes = 0u;
    std::uint64_t opens = 0u;      // endpoints opened: a change of the default output opens it again (0: no endpoint)
};

// Destroying a device stops it: no render call runs or starts after its destructor returns, and every thread it made
// is joined, but one held in the system's open of an endpoint past its bound (a stuck driver, AU1): that one is left to
// end by itself and calls nothing of the host's.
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
    // The frames at rate() given to the device ahead of the ones being made, not yet heard: what the platform's queue
    // and the device's buffer still hold (and, where the system says it, the output's own latency). Read by the render
    // function, for the frames it makes.
    [[nodiscard]] virtual std::uint32_t queued_frames() const { return 0u; }
    [[nodiscard]] virtual OutputReport report() const { return {}; }
};

// The system's default output, followed when it changes; with none, the clock pulls until one appears.
std::unique_ptr<AudioDevice> open_audio_device();
// No output: the clock pulls at `rate`.
std::unique_ptr<AudioDevice> open_null_audio_device(std::uint32_t rate);
// Names the calling thread (the device's) for profilers and the CPU report.
void set_audio_thread_name();

#if defined(_WIN32)
namespace detail {
// Tests: the next `opens` opens of an endpoint each take `milliseconds` longer, as a stuck driver's do.
void set_audio_open_delay_for_tests(std::uint32_t milliseconds, std::uint32_t opens);
// Tests: every open device sees the default output change, as when Windows makes a newly plugged controller's speaker the
// default (GH/89): each opens the default endpoint again.
void raise_audio_device_change_for_tests();
}  // namespace detail
#endif

}  // namespace galaxy::host
