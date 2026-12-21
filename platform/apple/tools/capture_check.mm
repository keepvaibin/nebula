// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Runs the microphone and camera devices of luma_capture_apple.mm outside the game:
//
//   capture_check status         the system's answers for the microphone and the camera
//   capture_check mic <seconds>  the microphone at 48 kHz, 2 channels, counting what it gives
//   capture_check cam <seconds>  the camera at its own format, counting what it gives
//
// mic and cam ask the player's system for the device the first time (a question on the screen): they run only when
// the answer is already given, unless the word `ask` follows. Built by hand with the Info.plist (the usage texts) in
// the program, as a bare program has none and is refused the device:
//   clang++ -std=c++20 -fobjc-arc -I runtime/include -I native/include -I runtime/src
//       platform/apple/tools/capture_check.mm runtime/src/luma_capture_apple.mm -framework AVFoundation -framework CoreMedia
//       -framework CoreVideo -framework Foundation -Wl,-sectcreate,__TEXT,__info_plist,<Info.plist> -o <out>
#include "luma_capture_apple.h"

#import <AVFoundation/AVFoundation.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

#include <luma_capture.h>

namespace {

struct Counts {
    std::atomic<bool> stop{false};
    std::atomic<std::uint64_t> things{0};
    std::atomic<std::uint64_t> last_a{0}, last_b{0};
    std::atomic<std::uint32_t> unequal{0};
    float peak = 0.0f;
};

const char* name_of(AVAuthorizationStatus status) {
    switch (status) {
    case AVAuthorizationStatusNotDetermined: return "not determined";
    case AVAuthorizationStatusRestricted: return "restricted";
    case AVAuthorizationStatusDenied: return "denied";
    case AVAuthorizationStatusAuthorized: return "authorized";
    }
    return "?";
}

}  // namespace

int main(int argc, char** argv) {
    using namespace galaxy::luma_capture;
    if (argc < 2) {
        return 2;
    }
    const AVAuthorizationStatus audio = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
    const AVAuthorizationStatus video = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo];
    std::printf("microphone: %s, camera: %s, usage texts in the program: %s %s\n", name_of(audio), name_of(video),
                [[NSBundle mainBundle] objectForInfoDictionaryKey:@"NSMicrophoneUsageDescription"] != nil ? "mic" : "no-mic",
                [[NSBundle mainBundle] objectForInfoDictionaryKey:@"NSCameraUsageDescription"] != nil ? "cam" : "no-cam");
    if (std::strcmp(argv[1], "status") == 0) {
        return 0;
    }
    const bool mic = std::strcmp(argv[1], "mic") == 0;
    const bool ask = argc > 3 && std::strcmp(argv[3], "ask") == 0;
    const AVAuthorizationStatus need = mic ? audio : video;
    if (need == AVAuthorizationStatusNotDetermined && !ask) {
        std::printf("the system has not been asked yet: not run (it would show its question)\n");
        return 3;
    }
    const int seconds = argc > 2 ? std::atoi(argv[2]) : 2;
    Counts counts;
    std::int32_t status = 0;
    std::thread worker([&] {
        if (mic) {
            status = apple::run_microphone(
                48000u, 2u, [](void* user) { return static_cast<Counts*>(user)->stop.load(); },
                [](void* user, const float* samples, std::size_t frames) {
                    auto* c = static_cast<Counts*>(user);
                    c->things += frames;
                    for (std::size_t i = 0; i < frames * 2u; ++i) {
                        c->peak = std::max(c->peak, std::abs(samples[i]));
                    }
                },
                &counts);
        } else {
            status = apple::run_camera(
                0u, 0u, 0u, [](void* user) { return static_cast<Counts*>(user)->stop.load(); },
                [](void* user, const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height) {
                    auto* c = static_cast<Counts*>(user);
                    ++c->things;
                    c->last_a = width;
                    c->last_b = height;
                    if (rgba[3] != 255u) {
                        ++c->unequal;
                    }
                },
                &counts);
        }
    });
    std::this_thread::sleep_for(std::chrono::seconds(seconds));
    counts.stop = true;
    worker.join();
    if (mic) {
        std::printf("microphone run returned %d: %llu frames (about %.1f s of sound at 48 kHz), peak %.4f\n", status,
                    static_cast<unsigned long long>(counts.things.load()), counts.things.load() / 48000.0, counts.peak);
    } else {
        std::printf("camera run returned %d: %llu pictures, last %llux%llu, pictures with alpha not 255: %u\n", status,
                    static_cast<unsigned long long>(counts.things.load()), static_cast<unsigned long long>(counts.last_a.load()),
                    static_cast<unsigned long long>(counts.last_b.load()), counts.unequal.load());
    }
    return 0;
}
