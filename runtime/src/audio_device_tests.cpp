// AU1: the system's open of a sound endpoint never holds the game (audio_device_wasapi.cpp). A planted stuck driver
// (each open made slower, galaxy::host::detail::set_audio_open_delay_for_tests): the device is handed back after its
// 2 s bound, the clock pulls the sound meanwhile at the device's rate, the device thread takes over once the open ends,
// and no two threads ever render at once. A device destroyed during an open that does not end returns within the bound
// and renders nothing after. On a machine without an endpoint the device pulls on its own clock: the same holds.
#include "galaxy/audio_device.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

namespace {

int s_failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++s_failures;
    }
}

using Clock = std::chrono::steady_clock;

struct Renders {
    std::atomic<int> inside{0};
    std::atomic<int> most_inside{0};
    std::atomic<std::uint64_t> frames{0};
    std::atomic<std::uint64_t> calls{0};
    std::atomic<bool> after_stop{false};
    std::atomic<bool> stopped{false};
};

galaxy::host::AudioDevice::Render render_into(Renders* renders) {
    return [renders](float* out, std::uint32_t frames, std::uint32_t) {
        const int now = renders->inside.fetch_add(1) + 1;
        int most = renders->most_inside.load();
        while (now > most && !renders->most_inside.compare_exchange_weak(most, now)) {
        }
        if (renders->stopped.load()) {
            renders->after_stop = true;
        }
        // Silence: the test plays nothing a listener hears. The channel count is the device's; two at least.
        for (std::uint32_t i = 0; i < frames * 2u; ++i) {
            out[i] = 0.0f;
        }
        renders->frames += frames;
        renders->calls += 1u;
        renders->inside.fetch_sub(1);
    };
}

double seconds_since(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

void stuck_open_is_bounded() {
    galaxy::host::detail::set_audio_open_delay_for_tests(3500u, 1u);
    Renders renders;
    const Clock::time_point began = Clock::now();
    auto device = galaxy::host::open_audio_device();
    const double handed = seconds_since(began);
    expect(handed >= 1.9 && handed < 2.8, "AU1: a stuck open hands the device back at its 2 s bound");
    std::printf("stuck open: device handed back after %.2f s\n", handed);
    const std::uint32_t rate = device->rate();
    expect(rate >= 8000u && rate <= 768000u, "AU1: the device has a rate to pull at meanwhile");
    device->start(render_into(&renders));
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    const std::uint64_t pulled = renders.frames.load();
    // 0.6 s at the rate, allowing for the wait's grain and a loaded machine: half to one and a half times.
    expect(pulled >= rate * 3u / 10u && pulled <= rate * 9u / 10u, "AU1: the clock pulls the sound while the open is stuck");
    std::printf("stuck open: %llu frames pulled in 0.6 s at %u Hz\n", static_cast<unsigned long long>(pulled), rate);
    // The open ends 3.5 s after it began; the device thread renders (or, without an endpoint, pulls) from then on.
    while (seconds_since(began) < 4.0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const std::uint64_t at_handover = renders.calls.load();
    std::this_thread::sleep_for(std::chrono::milliseconds(800));
    expect(renders.calls.load() > at_handover, "AU1: once the open ends the sound goes on");
    expect(renders.most_inside.load() == 1, "AU1: never two renders at once (clock and device hand over)");
    const Clock::time_point stopping = Clock::now();
    device.reset();
    renders.stopped = true;
    expect(seconds_since(stopping) < 1.5, "AU1: a device that is playing stops at once");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    expect(!renders.after_stop.load(), "AU1: nothing renders after the device is destroyed");
}

void destroyed_during_stuck_open() {
    galaxy::host::detail::set_audio_open_delay_for_tests(9000u, 1u);
    Renders renders;
    auto device = galaxy::host::open_audio_device();
    device->start(render_into(&renders));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const Clock::time_point stopping = Clock::now();
    device.reset();
    renders.stopped = true;
    const double took = seconds_since(stopping);
    expect(took >= 1.9 && took < 2.8, "AU1: a device destroyed in a stuck open returns at its 2 s bound");
    std::printf("stuck open: destroyed in %.2f s\n", took);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    expect(!renders.after_stop.load(), "AU1: the thread left in the open renders nothing after");
    galaxy::host::detail::set_audio_open_delay_for_tests(0u, 0u);
}

void quick_open_is_not_held() {
    galaxy::host::detail::set_audio_open_delay_for_tests(0u, 0u);
    Renders renders;
    const Clock::time_point began = Clock::now();
    auto device = galaxy::host::open_audio_device();
    expect(seconds_since(began) < 1.9, "an open that ends in time hands the device back when it ends");
    device->start(render_into(&renders));
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    expect(renders.calls.load() > 0u, "the sound runs");
    expect(renders.most_inside.load() == 1, "one render at a time");
    device.reset();
}

}  // namespace

int main() {
    quick_open_is_not_held();
    stuck_open_is_bounded();
    destroyed_during_stuck_open();
    if (s_failures == 0) {
        std::printf("audio device: all passed\n");
    }
    return s_failures == 0 ? 0 : 1;
}
