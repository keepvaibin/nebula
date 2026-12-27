// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// audio_device_sdl.cpp with a phone that takes its sound streams back (lost_streams.h), in SDL's own audio with the dummy
// driver: the losses are told as SDL tells them, by its log, from a thread that is not the main one, and SDL opens the next
// stream at once. The device is to close the stream, keep the game's time by the clock, and open the next in a plainer way.
// On a full machine any of the threads here can stand still for seconds: a wait is for the event itself, and a count has as
// much longer to grow as the machine took.
#include "galaxy/audio_device.h"
#include "galaxy/test_wait.h"

#include <SDL3/SDL.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

using namespace std::chrono_literals;

namespace {

int g_failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAILED: %s\n", what);
        ++g_failures;
    }
}

std::atomic<int> g_clocks{0};  // made
std::atomic<int> g_ticks{0};   // there now: 1 while no stream is open

// The host's clock (native_audio.cpp's), which pulls while there is no output.
class Clock final : public galaxy::host::AudioDevice {
public:
    explicit Clock(std::uint32_t rate) : rate_(rate) {
        ++g_clocks;
        ++g_ticks;
    }
    ~Clock() override {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
        --g_ticks;
    }
    std::uint32_t rate() const override { return rate_; }
    void start(Render render) override {
        thread_ = std::thread([this, render = std::move(render)] {
            std::vector<float> out(rate_ / 100u * 2u);
            while (!stop_) {
                render(out.data(), rate_ / 100u, rate_);
                std::this_thread::sleep_for(10ms);
            }
        });
    }
    void set_paused(bool) override {}

private:
    const std::uint32_t rate_;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

// The main thread's part: SDL's events, for `time` or until `done`.
template <class Done>
void pump(std::chrono::milliseconds time, Done done) {
    const auto end = std::chrono::steady_clock::now() + time;
    while (std::chrono::steady_clock::now() < end && !done()) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
        }
        std::this_thread::sleep_for(2ms);
    }
}

void pump(std::chrono::milliseconds time) {
    pump(time, [] { return false; });
}

[[nodiscard]] bool plain() {
    const char* const quick = SDL_GetHint(SDL_HINT_ANDROID_LOW_LATENCY_AUDIO);
    return quick != nullptr && std::strcmp(quick, "0") == 0;
}

// Of streams that SDL opens again by itself: four a second at most.
[[nodiscard]] int four_a_second(std::chrono::steady_clock::time_point from, std::chrono::milliseconds expected) {
    const auto longer = std::chrono::steady_clock::now() - from - expected;
    return longer > 0ms ? static_cast<int>(longer / 250ms) : 0;
}

void lose() { SDL_LogError(SDL_LOG_CATEGORY_AUDIO, "aaudio: Audio device triggered error %d (%s)", -899, "AAUDIO_ERROR_DISCONNECTED"); }

}  // namespace

namespace galaxy::host {
std::unique_ptr<AudioDevice> open_null_audio_device(std::uint32_t rate) { return std::make_unique<Clock>(rate); }
}  // namespace galaxy::host

int main() {
    (void)SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    // Above what the device asks for: its third way names Android's OpenSL ES, which is not here, and would then take the
    // machine's own sound, which a build machine does not have.
    (void)SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE);
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        std::fprintf(stderr, "FAILED: SDL does not start: %s\n", SDL_GetError());
        return 1;
    }
    std::atomic<int> rendered{0}, inside{0};
    std::atomic<bool> overlapped{false};
    const auto goes_on = [&] {
        const int before = rendered;
        pump(300ms);
        pump(galaxy::kTestWaitDeadline, [&] { return rendered > before + 3; });
        return rendered > before + 3;
    };
    {
        std::unique_ptr<galaxy::host::AudioDevice> device = galaxy::host::open_audio_device();
        const galaxy::host::AudioDevice* const opened = device.get();  // the last render calls come from inside its end
        device->start([&, opened](float* out, std::uint32_t frames, std::uint32_t) {
            if (++inside != 1) overlapped = true;
            std::memset(out, 0, std::size_t{frames} * opened->speakers().size() * sizeof(float));
            ++rendered;
            --inside;
        });
        expect(goes_on() && device->report().opens == 1u && g_clocks == 0, "the stream plays");
        (void)SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "480");  // Android's first way asks for it as it opens

        // Headphones: SDL opens the next stream itself, and nothing here changes.
        std::thread(lose).join();
        expect(goes_on() && device->report().opens == 1u && g_clocks == 0 && !plain(), "one loss is SDL's to mend");

        // A phone that takes back every stream until the third way.
        std::atomic<bool> stop{false};
        std::atomic<int> streams{0};
        const auto from = std::chrono::steady_clock::now();
        std::thread phone([&] {
            while (!stop) {
                std::this_thread::sleep_for(43ms);
                if (device->report().opens < 3u && g_ticks == 0 && !stop) {
                    lose();  // and SDL opens the next as this returns
                    ++streams;
                }
            }
        });
        pump(galaxy::kTestWaitDeadline, [] { return g_clocks != 0; });
        expect(g_clocks != 0 && goes_on(), "lost again and again: the stream is closed and the clock keeps the time");
        pump(galaxy::kTestWaitDeadline, [&] { return device->report().opens == 3u; });
        expect(device->report().opens == 3u && plain() && SDL_GetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES) == nullptr,
               "two pauses later the third way is open: no low latency path, SDL's own buffer");
        std::printf("streams that SDL opened by itself: %d\n", streams.load());
        // Four for each of the two ways, the headphones' among the first four.
        expect(streams >= 7 && streams <= 12 + four_a_second(from, 4s), "and SDL opened no more than a few by itself: at 43 ms each it would have been over 100");
        expect(goes_on() && !overlapped, "it plays, and the sound was made by one at a time");
        stop = true;
        phone.join();

        // The system refuses SDL the next stream: SDL plays into nothing and says its device is gone.
        SDL_Event gone{};
        gone.type = SDL_EVENT_AUDIO_DEVICE_REMOVED;
        gone.adevice.which = 1u;
        const std::uint64_t opens = device->report().opens;
        (void)SDL_PushEvent(&gone);
        pump(galaxy::kTestWaitDeadline, [&] { return device->report().opens == opens + 1u; });
        expect(device->report().opens == opens + 1u && goes_on() && !overlapped, "a device that is gone is opened again by itself");

        // The main thread is busy (a load) while the phone takes the streams back: SDL's own opens are held back too.
        stop = false;
        std::atomic<int> alone{0};
        const auto alone_from = std::chrono::steady_clock::now();
        std::thread busy([&] {
            while (!stop) {
                std::this_thread::sleep_for(20ms);
                lose();
                ++alone;
            }
        });
        std::this_thread::sleep_for(1'500ms);
        const bool four = galaxy::test_wait([&] { return alone >= 4; });
        const int unpumped = alone, most = 12 + four_a_second(alone_from, 1'500ms);
        stop = true;
        busy.join();
        expect(four && unpumped <= most, "a busy main thread: SDL opens four, then four a second, never as fast as they are lost");
        pump(galaxy::kTestWaitDeadline, [&] { return device->report().opens == opens + 2u; });
        expect(device->report().opens == opens + 2u && goes_on(), "and it plays again");

        // The end while a stream is being lost.
        std::thread([&] { for (int i = 0; i < 4; ++i) lose(); }).join();
        device.reset();
    }
    pump(50ms);
    SDL_Quit();
    if (g_failures == 0) std::puts("SDL sound output: all passed");
    return g_failures == 0 ? 0 : 1;
}
