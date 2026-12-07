// SPDX-License-Identifier: GPL-3.0-only
// The system's sound output on Apple's systems (audio_device.h): Core Audio's default output unit, which follows the
// default device and converts to it; it pulls float samples on its own thread, as the device needs them.
#import <AudioToolbox/AudioToolbox.h>
#import <Foundation/Foundation.h>

#include "apple_host.h"
#include "galaxy/audio_device.h"

#include <TargetConditionals.h>
#if TARGET_OS_OSX
#import <CoreAudio/CoreAudio.h>
#else
#import <AVFAudio/AVFAudio.h>
#endif

#include <atomic>
#include <cstdio>
#include <cstring>
#include <vector>

namespace galaxy::host {
namespace {

#if TARGET_OS_OSX
// A Core Audio object's property of one value, or 0.
template <class T>
[[nodiscard]] T device_value(AudioObjectID object, AudioObjectPropertySelector selector, AudioObjectPropertyScope scope) {
    const AudioObjectPropertyAddress address{selector, scope, kAudioObjectPropertyElementMain};
    T value{};
    UInt32 size = sizeof(value);
    return AudioObjectGetPropertyData(object, &address, 0, nullptr, &size, &value) == noErr ? value : T{};
}

// What the default output holds ahead of a frame given to it, in frames at `rate`: the device's latency, its safety
// offset and its buffer, and its first output stream's latency (Core Audio's own sum for a frame's presentation).
[[nodiscard]] std::uint32_t output_latency_frames(std::uint32_t rate) {
    const auto device = device_value<AudioObjectID>(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice,
                                                    kAudioObjectPropertyScopeGlobal);
    if (device == kAudioObjectUnknown) {
        return 0u;
    }
    std::uint64_t frames = device_value<UInt32>(device, kAudioDevicePropertyLatency, kAudioObjectPropertyScopeOutput) +
                           device_value<UInt32>(device, kAudioDevicePropertySafetyOffset, kAudioObjectPropertyScopeOutput) +
                           device_value<UInt32>(device, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal);
    const AudioObjectPropertyAddress streams{kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput,
                                             kAudioObjectPropertyElementMain};
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(device, &streams, 0, nullptr, &size) == noErr && size >= sizeof(AudioStreamID)) {
        std::vector<AudioStreamID> ids(size / sizeof(AudioStreamID));
        if (AudioObjectGetPropertyData(device, &streams, 0, nullptr, &size, ids.data()) == noErr && !ids.empty()) {
            frames += device_value<UInt32>(ids[0], kAudioStreamPropertyLatency, kAudioObjectPropertyScopeGlobal);
        }
    }
    // The device's frames, at its own rate.
    const auto device_rate = device_value<Float64>(device, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal);
    if (device_rate > 0.0 && static_cast<std::uint32_t>(device_rate + 0.5) != rate) {
        frames = static_cast<std::uint64_t>(static_cast<double>(frames) * rate / device_rate + 0.5);
    }
    return static_cast<std::uint32_t>(frames);
}
#else
// The session's output latency and its IO buffer, in frames at `rate`.
[[nodiscard]] std::uint32_t output_latency_frames(std::uint32_t rate) {
    AVAudioSession* const session = [AVAudioSession sharedInstance];
    const double seconds = session.outputLatency + session.IOBufferDuration;
    return seconds > 0.0 ? static_cast<std::uint32_t>(seconds * rate + 0.5) : 0u;
}
#endif

class AppleAudioDevice final : public AudioDevice {
public:
    AppleAudioDevice() {
        if (!galaxy::apple::audio_answers()) {
            return;  // the system's audio does not answer: start() falls back to no output
        }
        AudioComponentDescription wanted{};
        wanted.componentType = kAudioUnitType_Output;
#if TARGET_OS_OSX
        wanted.componentSubType = kAudioUnitSubType_DefaultOutput;
#else
        wanted.componentSubType = kAudioUnitSubType_RemoteIO;
#endif
        wanted.componentManufacturer = kAudioUnitManufacturer_Apple;
        const AudioComponent component = AudioComponentFindNext(nullptr, &wanted);
        if (component == nullptr || AudioComponentInstanceNew(component, &unit_) != noErr) {
            unit_ = nullptr;
            return;
        }
        // The device's own rate: the unit converts from what the game renders, which is that rate.
        AudioStreamBasicDescription device{};
        UInt32 size = sizeof(device);
        if (AudioUnitGetProperty(unit_, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, &device, &size) == noErr &&
            device.mSampleRate >= 8000.0 && device.mSampleRate <= 192000.0) {
            rate_ = static_cast<std::uint32_t>(device.mSampleRate + 0.5);
        }
    }

    ~AppleAudioDevice() override {
        unwatch_output();
        if (unit_ != nullptr) {
            AudioOutputUnitStop(unit_);
            AudioUnitUninitialize(unit_);
            AudioComponentInstanceDispose(unit_);
        }
        fallback_.reset();
    }

    [[nodiscard]] std::uint32_t rate() const override { return rate_; }

    // The output's latency (output_latency_frames), asked at start and again when the output changes, never on the
    // render thread.
    [[nodiscard]] std::uint32_t queued_frames() const override { return latency_frames_.load(std::memory_order_relaxed); }

    void start(Render render) override {
      @autoreleasepool {
        render_ = std::move(render);
        bool started = false;
        if (unit_ != nullptr) {
            AudioStreamBasicDescription format{};
            format.mSampleRate = rate_;
            format.mFormatID = kAudioFormatLinearPCM;
            format.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
            format.mChannelsPerFrame = 2;
            format.mBitsPerChannel = 32;
            format.mBytesPerFrame = 8;
            format.mFramesPerPacket = 1;
            format.mBytesPerPacket = 8;
            AURenderCallbackStruct callback{};
            callback.inputProc = &AppleAudioDevice::pull;
            callback.inputProcRefCon = this;
            started = AudioUnitSetProperty(unit_, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &format, sizeof(format)) == noErr &&
                      AudioUnitSetProperty(unit_, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &callback,
                                           sizeof(callback)) == noErr &&
                      AudioUnitInitialize(unit_) == noErr && AudioOutputUnitStart(unit_) == noErr;
        }
        if (!started) {
            std::fprintf(stderr, "[audio] no output: the game's clock pulls its sound instead\n");
            fallback_ = open_null_audio_device(rate_);
            fallback_->start(render_);
        } else {
            latency_frames_.store(output_latency_frames(rate_), std::memory_order_relaxed);
            watch_output();
        }
        running_ = started;
      }
    }

    void set_paused(bool paused) override {
        if (running_ && unit_ != nullptr) {
            (void)(paused ? AudioOutputUnitStop(unit_) : AudioOutputUnitStart(unit_));
        }
        if (fallback_ != nullptr) {
            fallback_->set_paused(paused);
        }
    }

private:
    static OSStatus pull(void* self, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames, AudioBufferList* out) {
        auto* const device = static_cast<AppleAudioDevice*>(self);
        if (out == nullptr || out->mNumberBuffers == 0u || out->mBuffers[0].mData == nullptr) {
            return noErr;
        }
        const UInt32 room = out->mBuffers[0].mDataByteSize / 8u;
        const UInt32 count = frames < room ? frames : room;
        device->render_(static_cast<float*>(out->mBuffers[0].mData), count, device->rate_);
        return noErr;
    }

#if TARGET_OS_OSX
    static constexpr AudioObjectPropertyAddress kDefaultOutput{kAudioHardwarePropertyDefaultOutputDevice,
                                                               kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};

    // The default output changed (the unit follows it): its latency is asked again, on Core Audio's notifying thread.
    static OSStatus output_changed(AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void* self) {
        auto* const device = static_cast<AppleAudioDevice*>(self);
        device->latency_frames_.store(output_latency_frames(device->rate_), std::memory_order_relaxed);
        return noErr;
    }

    void watch_output() {
        watching_ = AudioObjectAddPropertyListener(kAudioObjectSystemObject, &kDefaultOutput, &AppleAudioDevice::output_changed,
                                                   this) == noErr;
    }

    void unwatch_output() {
        if (watching_) {
            AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &kDefaultOutput, &AppleAudioDevice::output_changed, this);
            watching_ = false;
        }
    }

    bool watching_ = false;
#else
    // The session's route changed (headphones, a speaker): its latency is asked again.
    void watch_output() {
        AppleAudioDevice* const device = this;
        unwatch_output();  // a second start must not leave the first observer behind
        route_observer_ = [[NSNotificationCenter defaultCenter]
            addObserverForName:AVAudioSessionRouteChangeNotification
                        object:nil
                         queue:nil
                    usingBlock:^(NSNotification*) {
                        device->latency_frames_.store(output_latency_frames(device->rate_), std::memory_order_relaxed);
                    }];
    }

    void unwatch_output() {
        if (route_observer_ != nil) {
            [[NSNotificationCenter defaultCenter] removeObserver:route_observer_];
            route_observer_ = nil;
        }
    }

    id route_observer_ = nil;
#endif

    AudioUnit unit_ = nullptr;
    std::uint32_t rate_ = 48000u;
    bool running_ = false;
    std::atomic<std::uint32_t> latency_frames_{0u};
    std::unique_ptr<AudioDevice> fallback_;
    Render render_;
};

}  // namespace

std::unique_ptr<AudioDevice> open_audio_device() {
    // Core Audio and the system's services behind it autorelease on this thread, which has no pool of its own.
    @autoreleasepool {
        return std::make_unique<AppleAudioDevice>();
    }
}

void set_audio_thread_name() {}

}  // namespace galaxy::host
