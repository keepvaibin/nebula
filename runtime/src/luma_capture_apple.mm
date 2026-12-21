// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Apple's side of LumaCore's capture services (luma_capture_apple.h). The system's question to the player comes the
// first time a device is opened (AVCaptureDevice requestAccess), never at the start; a refusal, a restricted device
// or an app without the usage text (which the system answers by ending the program) is LUMA_E_ABSENT to the mod.
#include "luma_capture_apple.h"

#include <luma_capture.h>

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>

#include <TargetConditionals.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace galaxy::luma_capture::apple {
namespace {

enum class Access { Granted, Refused, Closed };

void nap(int ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

// The usage text must be in the bundle's Info.plist: without it the system ends the program at the first device call
// instead of refusing it. A program run outside its app (a bare executable) has none and is refused here.
bool has_usage_text(NSString* key) {
    return [[NSBundle mainBundle] objectForInfoDictionaryKey:key] != nil;
}

// Granted, refused by the player or the system, or closed while the player was still being asked.
Access ask(AVMediaType type, NSString* key, StoppedFn stopped, void* user) {
    if (!has_usage_text(key)) {
        return Access::Refused;
    }
    switch ([AVCaptureDevice authorizationStatusForMediaType:type]) {
    case AVAuthorizationStatusAuthorized:
        return Access::Granted;
    case AVAuthorizationStatusNotDetermined: {
        // 0 asking, 1 granted, 2 refused. The answer may come after the mod closed: the block owns its own flag.
        auto answer = std::make_shared<std::atomic<int>>(0);
        [AVCaptureDevice requestAccessForMediaType:type
                                 completionHandler:^(BOOL granted) {
                                     answer->store(granted ? 1 : 2, std::memory_order_release);
                                 }];
        while (answer->load(std::memory_order_acquire) == 0) {
            if (stopped(user)) {
                return Access::Closed;
            }
            nap(20);
        }
        return answer->load(std::memory_order_acquire) == 1 ? Access::Granted : Access::Refused;
    }
    default:
        return Access::Refused;  // denied, or restricted by the system's parental or management settings
    }
}

// ---- Microphone ------------------------------------------------------------------------------------------------

// What the tap (an audio thread) hands to the device thread.
struct Heard {
    std::mutex lock;
    std::vector<float> floats;
};

enum class Ran { Closed, Lost, Absent };

Ran listen(std::uint32_t rate, std::uint32_t channels, StoppedFn stopped, SamplesFn samples, void* user) {
    @autoreleasepool {
        AVAudioEngine* engine = [[AVAudioEngine alloc] init];
        AVAudioInputNode* input = engine.inputNode;
        AVAudioFormat* from = [input outputFormatForBus:0];
        if (from == nil || from.sampleRate <= 0.0 || from.channelCount == 0u) {
            return Ran::Absent;  // no input device
        }
        AVAudioFormat* to = [[AVAudioFormat alloc] initWithCommonFormat:AVAudioPCMFormatFloat32
                                                             sampleRate:rate
                                                               channels:channels
                                                            interleaved:YES];
        AVAudioConverter* converter = to == nil ? nil : [[AVAudioConverter alloc] initFromFormat:from toFormat:to];
        if (converter == nil) {
            return Ran::Absent;
        }
        auto heard = std::make_shared<Heard>();
        const double ratio = static_cast<double>(rate) / from.sampleRate;
        [input installTapOnBus:0
                    bufferSize:4096
                        format:from
                         block:^(AVAudioPCMBuffer* buffer, AVAudioTime*) {
                             const AVAudioFrameCount room =
                                 static_cast<AVAudioFrameCount>(std::ceil(buffer.frameLength * ratio)) + 64u;
                             AVAudioPCMBuffer* out = [[AVAudioPCMBuffer alloc] initWithPCMFormat:to frameCapacity:room];
                             __block bool given = false;
                             NSError* convert_error = nil;
                             [converter convertToBuffer:out
                                                  error:&convert_error
                                     withInputFromBlock:^AVAudioBuffer*(AVAudioPacketCount, AVAudioConverterInputStatus* status) {
                                         if (given) {
                                             *status = AVAudioConverterInputStatus_NoDataNow;
                                             return nil;
                                         }
                                         given = true;
                                         *status = AVAudioConverterInputStatus_HaveData;
                                         return buffer;
                                     }];
                             if (convert_error == nil && out.frameLength > 0u && out.floatChannelData != nullptr) {
                                 const std::lock_guard<std::mutex> guard(heard->lock);
                                 const float* data = out.floatChannelData[0];  // interleaved: one plane
                                 heard->floats.insert(heard->floats.end(), data, data + out.frameLength * channels);
                             }
                         }];
        NSError* error = nil;
        if (![engine startAndReturnError:&error]) {
            [input removeTapOnBus:0];
            return Ran::Absent;  // the system refused the device (taken, or no permission after all)
        }
        Ran result = Ran::Closed;
        std::vector<float> mine;
        while (!stopped(user)) {
            {
                const std::lock_guard<std::mutex> guard(heard->lock);
                mine.swap(heard->floats);
            }
            if (!mine.empty()) {
                samples(user, mine.data(), mine.size() / channels);
                mine.clear();
                continue;
            }
            // A change of the system's device or format stops the engine; the caller opens it again.
            if (!engine.running) {
                result = Ran::Lost;
                break;
            }
            nap(4);
        }
        [input removeTapOnBus:0];
        [engine stop];
        return result;
    }
}

// ---- Camera ----------------------------------------------------------------------------------------------------

struct Seen {
    std::mutex lock;
    std::vector<std::uint8_t> rgba;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool fresh = false;
};

}  // namespace
}  // namespace galaxy::luma_capture::apple

@interface NebulaCameraSink : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate> {
    std::shared_ptr<galaxy::luma_capture::apple::Seen> _seen;
}
- (instancetype)initWithSeen:(std::shared_ptr<galaxy::luma_capture::apple::Seen>)seen;
@end

@implementation NebulaCameraSink
- (instancetype)initWithSeen:(std::shared_ptr<galaxy::luma_capture::apple::Seen>)seen {
    if ((self = [super init])) {
        _seen = std::move(seen);
    }
    return self;
}

// The video queue: the system's BGRA bytes become RGBA rows top first, alpha opaque, as the other backends give them.
- (void)captureOutput:(AVCaptureOutput*)output
    didOutputSampleBuffer:(CMSampleBufferRef)sample
           fromConnection:(AVCaptureConnection*)connection {
    CVPixelBufferRef pixels = CMSampleBufferGetImageBuffer(sample);
    if (pixels == nullptr || CVPixelBufferLockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
        return;
    }
    const auto width = static_cast<std::uint32_t>(CVPixelBufferGetWidth(pixels));
    const auto height = static_cast<std::uint32_t>(CVPixelBufferGetHeight(pixels));
    const std::size_t pitch = CVPixelBufferGetBytesPerRow(pixels);
    const auto* base = static_cast<const std::uint8_t*>(CVPixelBufferGetBaseAddress(pixels));
    if (CVPixelBufferGetPixelFormatType(pixels) == kCVPixelFormatType_32BGRA && base != nullptr && width != 0u &&
        height != 0u && pitch >= static_cast<std::size_t>(width) * 4u) {
        const std::lock_guard<std::mutex> guard(_seen->lock);
        _seen->rgba.resize(static_cast<std::size_t>(width) * height * 4u);
        std::uint8_t* to = _seen->rgba.data();
        for (std::uint32_t y = 0; y < height; ++y) {
            const std::uint8_t* row = base + static_cast<std::size_t>(y) * pitch;
            for (std::uint32_t x = 0; x < width; ++x, row += 4, to += 4) {
                to[0] = row[2];
                to[1] = row[1];
                to[2] = row[0];
                to[3] = 255u;
            }
        }
        _seen->width = width;
        _seen->height = height;
        _seen->fresh = true;
    }
    CVPixelBufferUnlockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly);
}
@end

namespace galaxy::luma_capture::apple {
namespace {

// Of the camera's own formats, the one nearest the size asked (by area, then shape); none when no size is asked.
AVCaptureDeviceFormat* nearest_format(AVCaptureDevice* device, std::uint32_t width, std::uint32_t height) {
    if (width == 0u || height == 0u) {
        return nil;
    }
    AVCaptureDeviceFormat* chosen = nil;
    double best = 0.0;
    for (AVCaptureDeviceFormat* format in device.formats) {
        const CMVideoDimensions size = CMVideoFormatDescriptionGetDimensions(format.formatDescription);
        if (size.width <= 0 || size.height <= 0) {
            continue;
        }
        const double w = width;
        const double h = height;
        const double miss = std::abs(static_cast<double>(size.width) * size.height - w * h) / (w * h) +
                            std::abs(static_cast<double>(size.width) / size.height - w / h);
        if (chosen == nil || miss < best) {
            chosen = format;
            best = miss;
        }
    }
    return chosen;
}

#if TARGET_OS_IOS
// The audio session while a mod's microphone is open: play and record, the game's sound on the speaker (not the earpiece
// a call uses) or on Bluetooth headphones, not mixed with other apps' (the game's own session, ios_host.mm
// set_audio_session, is solo ambient). The last microphone to close puts the game's category back.
std::atomic<int> g_microphones{0};

struct MicrophoneSession {
    MicrophoneSession() noexcept {
        if (g_microphones.fetch_add(1, std::memory_order_acq_rel) != 0) {
            return;
        }
        @autoreleasepool {
            AVAudioSession* const session = AVAudioSession.sharedInstance;
            NSError* failure = nil;
            if (![session setCategory:AVAudioSessionCategoryPlayAndRecord
                          withOptions:AVAudioSessionCategoryOptionDefaultToSpeaker | AVAudioSessionCategoryOptionAllowBluetoothA2DP
                                error:&failure] ||
                ![session setActive:YES error:&failure]) {
                std::fprintf(stderr, "[capture] the session does not record: %s\n", failure.localizedDescription.UTF8String);
                return;
            }
            std::fprintf(stderr, "[capture] session play and record\n");
        }
    }
    ~MicrophoneSession() {
        if (g_microphones.fetch_sub(1, std::memory_order_acq_rel) != 1) {
            return;
        }
        @autoreleasepool {
            NSError* failure = nil;
            const BOOL back = [AVAudioSession.sharedInstance setCategory:AVAudioSessionCategorySoloAmbient error:&failure];
            std::fprintf(stderr, "[capture] session %s\n", back ? "solo ambient again" : failure.localizedDescription.UTF8String);
        }
    }
    MicrophoneSession(const MicrophoneSession&) = delete;
    MicrophoneSession& operator=(const MicrophoneSession&) = delete;
};
#endif

}  // namespace

std::int32_t run_microphone(std::uint32_t rate, std::uint32_t channels, StoppedFn stopped, SamplesFn samples,
                            void* user) noexcept {
    @try {
        switch (ask(AVMediaTypeAudio, @"NSMicrophoneUsageDescription", stopped, user)) {
        case Access::Closed:
            return LUMA_OK;
        case Access::Refused:
            return LUMA_E_ABSENT;
        case Access::Granted:
            break;
        }
#if TARGET_OS_IOS
        // A phone's audio session records only in a category that records, for as long as a microphone is open.
        const MicrophoneSession session_held;
#endif
        // A device change stops the engine: it is opened again, and three losses in a row (each within a second of
        // the last) are the device gone.
        int lost = 0;
        auto started = std::chrono::steady_clock::now();
        while (!stopped(user)) {
            switch (listen(rate, channels, stopped, samples, user)) {
            case Ran::Closed:
                return LUMA_OK;
            case Ran::Absent:
                return LUMA_E_ABSENT;
            case Ran::Lost: {
                const auto now = std::chrono::steady_clock::now();
                lost = now - started < std::chrono::seconds(1) ? lost + 1 : 1;
                started = now;
                if (lost >= 3) {
                    return LUMA_E_IO;
                }
                nap(100);
                break;
            }
            }
        }
        return LUMA_OK;
    } @catch (NSException*) {
        return LUMA_E_ABSENT;
    }
}

std::int32_t run_camera(std::uint32_t width, std::uint32_t height, std::uint32_t fps, StoppedFn stopped,
                        PictureFn picture, void* user) noexcept {
    @try {
        switch (ask(AVMediaTypeVideo, @"NSCameraUsageDescription", stopped, user)) {
        case Access::Closed:
            return LUMA_OK;
        case Access::Refused:
            return LUMA_E_ABSENT;
        case Access::Granted:
            break;
        }
        @autoreleasepool {
            AVCaptureDevice* device = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo];
            if (device == nil) {
                return LUMA_E_ABSENT;
            }
            NSError* error = nil;
            AVCaptureDeviceInput* input = [AVCaptureDeviceInput deviceInputWithDevice:device error:&error];
            if (input == nil) {
                return LUMA_E_ABSENT;
            }
            auto seen = std::make_shared<Seen>();
            NebulaCameraSink* sink = [[NebulaCameraSink alloc] initWithSeen:seen];
            AVCaptureVideoDataOutput* output = [[AVCaptureVideoDataOutput alloc] init];
            output.videoSettings = @{(id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA)};
            output.alwaysDiscardsLateVideoFrames = YES;  // a late picture is skipped, not queued
            dispatch_queue_t queue = dispatch_queue_create("nebula.capture.camera", DISPATCH_QUEUE_SERIAL);
            [output setSampleBufferDelegate:sink queue:queue];
            AVCaptureSession* session = [[AVCaptureSession alloc] init];
            if (![session canAddInput:input] || ![session canAddOutput:output]) {
                return LUMA_E_ABSENT;
            }
            [session addInput:input];
            [session addOutput:output];
            AVCaptureDeviceFormat* format = nearest_format(device, width, height);
            if ((format != nil || fps != 0u) && [device lockForConfiguration:&error]) {
                if (format != nil) {
                    device.activeFormat = format;
                }
                if (fps != 0u) {
                    // Only a rate the chosen format offers (the system raises an exception for any other).
                    for (AVFrameRateRange* range in device.activeFormat.videoSupportedFrameRateRanges) {
                        if (fps >= range.minFrameRate && fps <= range.maxFrameRate) {
                            device.activeVideoMinFrameDuration = CMTimeMake(1, static_cast<int32_t>(fps));
                            device.activeVideoMaxFrameDuration = CMTimeMake(1, static_cast<int32_t>(fps));
                            break;
                        }
                    }
                }
                [device unlockForConfiguration];
            }
            [session startRunning];
            std::int32_t status = LUMA_OK;
            std::vector<std::uint8_t> mine;
            while (!stopped(user)) {
                std::uint32_t w = 0;
                std::uint32_t h = 0;
                {
                    const std::lock_guard<std::mutex> guard(seen->lock);
                    if (seen->fresh) {
                        seen->fresh = false;
                        mine.swap(seen->rgba);
                        w = seen->width;
                        h = seen->height;
                    }
                }
                if (w != 0u) {
                    picture(user, mine.data(), w, h);
                    continue;
                }
                // An unplugged camera stops giving pictures: its leaving is the end.
                if (!device.connected) {
                    status = LUMA_E_IO;
                    break;
                }
                nap(4);
            }
            [session stopRunning];
            [output setSampleBufferDelegate:nil queue:nil];
            return status;
        }
    } @catch (NSException*) {
        return LUMA_E_ABSENT;
    }
}

}  // namespace galaxy::luma_capture::apple
