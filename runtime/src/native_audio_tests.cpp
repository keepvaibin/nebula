// The game's sound output (native_audio.cpp) over a device of the test's own. A device ends its render calls inside its
// destructor (audio_device.h), so calls still run while the game's output is being destroyed: each must reach the device it
// runs on, its speakers, report and queue, and find everything it reads still there.
#include "galaxy/native_audio.h"

#include "galaxy/audio_device.h"
#include "galaxy/host_extension.h"
#include "galaxy/launch_args.h"
#include "galaxy/luma_audio_service.h"
#include "galaxy/runtime_settings.h"
#include "galaxy/wiimote_speaker.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// What native_audio.cpp asks of the rest of the host: no extension, no mod's sound, the shipped settings.
namespace galaxy {
bool background_muted() noexcept { return false; }
SoundSettings get_sound_settings() noexcept { return {}; }
namespace extensions {
std::uint32_t flags() noexcept { return 0u; }
bool hears_sound() noexcept { return false; }
void sound(const float*, std::uint32_t, std::uint32_t, std::uint32_t) noexcept {}
}  // namespace extensions
namespace luma_audio {
bool mix(float*, std::size_t, std::uint32_t, const float[4]) noexcept { return false; }
void tap_output(const float*, std::size_t, std::uint32_t) noexcept {}
float game_music_share() noexcept { return 1.0f; }
}  // namespace luma_audio
namespace input::speaker {
Speaker& game_speaker() noexcept {
    static Speaker speaker;
    return speaker;
}
Speaker& mod_speaker() noexcept {
    static Speaker speaker;
    return speaker;
}
void Speaker::mix(std::span<float>, std::uint32_t, float) noexcept {}
}  // namespace input::speaker
}  // namespace galaxy

namespace {

bool passed = true;

void expect(bool holds, const char* what) {
    if (!holds) {
        std::printf("FAILED: %s\n", what);
        passed = false;
    }
}

struct Asked {
    std::atomic<unsigned> renders{0u};
    std::atomic<unsigned> speakers{0u};
    std::atomic<unsigned> reported{0u};
    std::atomic<unsigned> queued{0u};
    std::atomic<unsigned> at_the_end{0u};  // render calls its destructor let finish
    std::atomic<bool> gone{false};
};
Asked* asked = nullptr;

// Renders only when the test says, and some more from a thread of its own while it is being destroyed, as a device whose
// thread was about to ask does.
class EndingDevice final : public galaxy::host::AudioDevice {
public:
    ~EndingDevice() override {
        if (render_) {
            std::thread([this] {
                for (int i = 0; i < 20; ++i) {
                    pull();
                    asked->at_the_end.fetch_add(1u);
                }
            }).join();
        }
        asked->gone = true;
    }
    [[nodiscard]] std::uint32_t rate() const override { return 48000u; }
    void start(Render render) override { render_ = std::move(render); }
    void set_paused(bool) override {}
    [[nodiscard]] std::span<const galaxy::audio::Speaker> speakers() const noexcept override {
        asked->speakers.fetch_add(1u);
        return kFront;
    }
    [[nodiscard]] std::uint8_t reported() const noexcept override {
        asked->reported.fetch_add(1u);
        return galaxy::audio::kSpeakersFront;
    }
    [[nodiscard]] std::uint32_t queued_frames() const override {
        asked->queued.fetch_add(1u);
        return 480u;
    }
    void pull() {
        std::array<float, 480u * 2u> out{};
        render_(out.data(), 480u, 48000u);
        asked->renders.fetch_add(1u);
    }

private:
    static constexpr std::array<galaxy::audio::Speaker, 2> kFront{galaxy::audio::Speaker::Left, galaxy::audio::Speaker::Right};
    Render render_;
};
EndingDevice* opened = nullptr;

void output_ends_while_the_device_asks() {
    Asked counts;
    asked = &counts;
    unsigned frames = 0u;
    {
        std::vector<NebulaVoice> voices(4u);
        galaxy::host::NativeGameAudio audio;
        audio.setup(voices.data(), static_cast<std::uint32_t>(voices.size()), nullptr, true);
        audio.start([&] {
            ++frames;
            audio.mix(1.0f, 0u);
            audio.frame();
        });
        opened->pull();
        opened->pull();
        expect(frames != 0u, "the device's call makes the game's frames");
        expect(counts.speakers.load() >= 2u && counts.reported.load() >= 2u && counts.queued.load() >= 2u,
               "each call asks the device for its speakers, its report and its queue");
        expect(counts.at_the_end.load() == 0u, "nothing has ended yet");
    }
    expect(counts.at_the_end.load() == 20u, "the calls that ran while the output ended all finished");
    expect(counts.queued.load() >= 22u, "and each of them reached its device");
    expect(counts.gone.load(), "the device is gone with the output");
    opened = nullptr;
    asked = nullptr;
}

void output_that_never_started_ends() {
    Asked counts;
    asked = &counts;
    {
        galaxy::host::NativeGameAudio audio;
        audio.setup(nullptr, 0u, nullptr, true);
    }
    expect(counts.gone.load() && counts.at_the_end.load() == 0u, "an output that never started ends without a render call");
    { galaxy::host::NativeGameAudio silent; }
    opened = nullptr;
    asked = nullptr;
}

}  // namespace

namespace galaxy::host {
void set_audio_thread_name() {}
std::unique_ptr<AudioDevice> open_audio_device() {
    auto device = std::make_unique<EndingDevice>();
    opened = device.get();
    return device;
}
}  // namespace galaxy::host

int main() {
    output_ends_while_the_device_asks();
    output_that_never_started_ends();
    std::printf("native audio tests: %s\n", passed ? "all pass" : "FAILED");
    return passed ? 0 : 1;
}
