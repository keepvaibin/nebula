// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The system's sound output on the Mac (audio_device.h): Core Audio's default output unit, which follows the default
// device and converts the game's rate to the device's; it pulls float samples on its own thread, as the device needs
// them. The game renders one channel for each of the device's speakers (up to eight), in the device's own channel order,
// each named from the device's preferred channel layout; the unit hands client channel n to device channel n. The device
// is watched: another default output, its rate, its latency and its going away are each followed off the render thread.
#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudio/CoreAudio.h>
#import <Foundation/Foundation.h>

#include "apple_host.h"
#include "galaxy/audio_device.h"
#include "galaxy/audio_pacing.h"
#include "galaxy/kept_output.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <span>
#include <string>
#include <vector>

namespace galaxy::host {
namespace {

constexpr std::uint32_t kMostChannels = 8u;

// A Core Audio object's property of one value, or 0.
template <class T>
[[nodiscard]] T device_value(AudioObjectID object, AudioObjectPropertySelector selector, AudioObjectPropertyScope scope) {
    const AudioObjectPropertyAddress address{selector, scope, kAudioObjectPropertyElementMain};
    T value{};
    UInt32 size = sizeof(value);
    return AudioObjectGetPropertyData(object, &address, 0, nullptr, &size, &value) == noErr ? value : T{};
}

[[nodiscard]] AudioObjectID default_output() {
    return device_value<AudioObjectID>(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice,
                                       kAudioObjectPropertyScopeGlobal);
}

// A property's bytes (a variable-size one: a layout, a buffer list), empty when the object has none.
[[nodiscard]] std::vector<std::byte> device_bytes(AudioObjectID object, AudioObjectPropertySelector selector,
                                                  AudioObjectPropertyScope scope) {
    const AudioObjectPropertyAddress address{selector, scope, kAudioObjectPropertyElementMain};
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(object, &address, 0, nullptr, &size) != noErr || size == 0u) {
        return {};
    }
    std::vector<std::byte> bytes(size);
    if (AudioObjectGetPropertyData(object, &address, 0, nullptr, &size, bytes.data()) != noErr) {
        return {};
    }
    bytes.resize(size);
    return bytes;
}

// The device's name for the log.
[[nodiscard]] std::string device_name(AudioObjectID device) {
    const AudioObjectPropertyAddress address{kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal,
                                             kAudioObjectPropertyElementMain};
    CFStringRef name = nullptr;
    UInt32 size = sizeof(name);
    if (AudioObjectGetPropertyData(device, &address, 0, nullptr, &size, &name) != noErr || name == nullptr) {
        return "(no name)";
    }
    char text[256] = {};
    const bool ok = CFStringGetCString(name, text, sizeof(text), kCFStringEncodingUTF8);
    CFRelease(name);
    return ok ? std::string(text) : std::string("(no name)");
}

// The device's output channels: every output stream's channels, in order (kAudioDevicePropertyStreamConfiguration).
[[nodiscard]] std::uint32_t output_channels(AudioObjectID device) {
    const std::vector<std::byte> bytes = device_bytes(device, kAudioDevicePropertyStreamConfiguration, kAudioObjectPropertyScopeOutput);
    if (bytes.size() < offsetof(AudioBufferList, mBuffers)) {
        return 0u;
    }
    const auto* const list = reinterpret_cast<const AudioBufferList*>(bytes.data());
    const std::size_t room = (bytes.size() - offsetof(AudioBufferList, mBuffers)) / sizeof(AudioBuffer);
    std::uint32_t channels = 0;
    for (UInt32 i = 0; i < list->mNumberBuffers && i < room; ++i) {
        channels += list->mBuffers[i].mNumberChannels;
    }
    return channels;
}

// One Core Audio channel label as the speaker it is (speaker_law.h). `rears`: the device also has rear surrounds, so
// its surrounds are the sides (7.1, kAudioChannelLayoutTag_MPEG_7_1_C); without them a 5.1's surrounds are taken as
// the backs, as SDL's and Windows' 5.1 name them.
[[nodiscard]] Speaker speaker_of(AudioChannelLabel label, bool rears) noexcept {
    switch (label) {
    case kAudioChannelLabel_Left:
    case kAudioChannelLabel_HeadphonesLeft:
        return Speaker::Left;
    case kAudioChannelLabel_Right:
    case kAudioChannelLabel_HeadphonesRight:
        return Speaker::Right;
    case kAudioChannelLabel_Center:
    case kAudioChannelLabel_Mono:
        return Speaker::Center;
    case kAudioChannelLabel_LFEScreen:
        return Speaker::LowFrequency;
    case kAudioChannelLabel_LeftSurround:
        return rears ? Speaker::SideLeft : Speaker::BackLeft;
    case kAudioChannelLabel_RightSurround:
        return rears ? Speaker::SideRight : Speaker::BackRight;
    case kAudioChannelLabel_LeftSurroundDirect:
        return Speaker::SideLeft;
    case kAudioChannelLabel_RightSurroundDirect:
        return Speaker::SideRight;
    case kAudioChannelLabel_RearSurroundLeft:
        return Speaker::BackLeft;
    case kAudioChannelLabel_RearSurroundRight:
        return Speaker::BackRight;
    default:
        return Speaker::Other;  // silent: wide, heights, discrete, unknown
    }
}

// The labels of a layout's channels: its own descriptions, or those Core Audio gives for its tag or bitmap.
[[nodiscard]] std::vector<AudioChannelLabel> labels_of(const std::vector<std::byte>& bytes) {
    std::vector<AudioChannelLabel> labels;
    if (bytes.size() < offsetof(AudioChannelLayout, mChannelDescriptions)) {
        return labels;
    }
    const auto* layout = reinterpret_cast<const AudioChannelLayout*>(bytes.data());
    std::vector<std::byte> expanded;
    if (layout->mChannelLayoutTag != kAudioChannelLayoutTag_UseChannelDescriptions) {
        const bool bitmap = layout->mChannelLayoutTag == kAudioChannelLayoutTag_UseChannelBitmap;
        const AudioFormatPropertyID asked = bitmap ? kAudioFormatProperty_ChannelLayoutForBitmap : kAudioFormatProperty_ChannelLayoutForTag;
        const UInt32 key = bitmap ? static_cast<UInt32>(layout->mChannelBitmap) : layout->mChannelLayoutTag;
        UInt32 size = 0;
        if (AudioFormatGetPropertyInfo(asked, sizeof(key), &key, &size) != noErr || size < sizeof(AudioChannelLayout)) {
            return labels;
        }
        expanded.resize(size);
        if (AudioFormatGetProperty(asked, sizeof(key), &key, &size, expanded.data()) != noErr) {
            return labels;
        }
        layout = reinterpret_cast<const AudioChannelLayout*>(expanded.data());
        if (layout->mChannelLayoutTag != kAudioChannelLayoutTag_UseChannelDescriptions) {
            return labels;
        }
    }
    const std::vector<std::byte>& held = expanded.empty() ? bytes : expanded;
    const std::size_t room = (held.size() - offsetof(AudioChannelLayout, mChannelDescriptions)) / sizeof(AudioChannelDescription);
    for (UInt32 i = 0; i < layout->mNumberChannelDescriptions && i < room; ++i) {
        labels.push_back(layout->mChannelDescriptions[i].mChannelLabel);
    }
    return labels;
}

// The speakers the game renders for `device`, one a channel in its order: the first eight of its output channels, named
// from its preferred layout. Two at least (a one-channel device takes the pair's first); a device whose layout names
// no front pair has its first two channels taken as left and right.
[[nodiscard]] std::uint32_t speakers_of(AudioObjectID device, std::array<Speaker, kMostChannels>& out) {
    const std::uint32_t channels = std::clamp(output_channels(device), 2u, kMostChannels);
    const std::vector<AudioChannelLabel> labels =
        labels_of(device_bytes(device, kAudioDevicePropertyPreferredChannelLayout, kAudioObjectPropertyScopeOutput));
    const bool rears = std::any_of(labels.begin(), labels.end(), [](AudioChannelLabel label) {
        return label == kAudioChannelLabel_RearSurroundLeft || label == kAudioChannelLabel_RearSurroundRight;
    });
    bool left = false;
    bool right = false;
    for (std::uint32_t i = 0; i < channels; ++i) {
        out[i] = i < labels.size() ? speaker_of(labels[i], rears) : Speaker::Other;
        left = left || out[i] == Speaker::Left;
        right = right || out[i] == Speaker::Right;
    }
    if (!left || !right) {
        out[0] = Speaker::Left;
        out[1] = Speaker::Right;
    }
    return channels;
}

// What `device` holds ahead of a frame given to it, in frames at `rate`: its latency, its safety offset and its buffer,
// and its first output stream's latency (Core Audio's own sum for a frame's presentation).
[[nodiscard]] std::uint32_t output_latency_frames(AudioObjectID device, std::uint32_t rate) {
    if (device == kAudioObjectUnknown) {
        return 0u;
    }
    std::uint64_t frames = device_value<UInt32>(device, kAudioDevicePropertyLatency, kAudioObjectPropertyScopeOutput) +
                           device_value<UInt32>(device, kAudioDevicePropertySafetyOffset, kAudioObjectPropertyScopeOutput) +
                           device_value<UInt32>(device, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal);
    const std::vector<std::byte> streams = device_bytes(device, kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput);
    if (streams.size() >= sizeof(AudioStreamID)) {
        AudioStreamID first = 0;
        std::memcpy(&first, streams.data(), sizeof(first));
        frames += device_value<UInt32>(first, kAudioStreamPropertyLatency, kAudioObjectPropertyScopeGlobal);
    }
    // The device's frames, at its own rate.
    const auto device_rate = device_value<Float64>(device, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal);
    if (device_rate > 0.0 && static_cast<std::uint32_t>(device_rate + 0.5) != rate) {
        frames = static_cast<std::uint64_t>(static_cast<double>(frames) * rate / device_rate + 0.5);
    }
    return static_cast<std::uint32_t>(frames);
}

constexpr AudioObjectPropertyAddress kDefaultOutput{kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal,
                                                    kAudioObjectPropertyElementMain};
// The current device's own changes that are followed.
constexpr AudioObjectPropertyAddress kDeviceWatched[] = {
    {kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain},
    {kAudioDevicePropertyLatency, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain},
    {kAudioDevicePropertyDeviceIsAlive, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain},
    {kAudioDevicePropertyStreamConfiguration, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain},
};

class AppleAudioDevice final : public AudioDevice {
public:
    AppleAudioDevice() {
        if (!galaxy::apple::audio_answers()) {
            return;  // the system's audio does not answer: start() falls back to no output
        }
        if (!make_unit()) {
            return;
        }
        // The device's own rate: the unit converts from what the game renders, which is that rate at the start. A later
        // change of the device's rate is converted by the unit too: the game's clock never steps.
        AudioStreamBasicDescription device{};
        UInt32 size = sizeof(device);
        if (AudioUnitGetProperty(unit_, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, &device, &size) == noErr &&
            device.mSampleRate >= 8000.0 && device.mSampleRate <= 192000.0) {
            rate_ = static_cast<std::uint32_t>(device.mSampleRate + 0.5);
        }
        ramp_.set_rate(rate_);
        device_ = default_output();
        channels_ = speakers_of(device_, speakers_);
        kinds_.store(galaxy::audio::speaker_kinds(std::span<const Speaker>(speakers_.data(), channels_)), std::memory_order_relaxed);
    }

    ~AppleAudioDevice() override {
        if (watching_) {
            AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &kDefaultOutput, &AppleAudioDevice::changed, this);
            watching_ = false;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            unwatch_device();
            closing_ = true;
        }
        if (queue_ != nullptr) {
            dispatch_sync(queue_, ^{});  // a refresh already queued has finished
        }
        kept_.stop();
        if (unit_ != nullptr) {
            AudioOutputUnitStop(unit_);
            AudioUnitUninitialize(unit_);
            AudioComponentInstanceDispose(unit_);
        }
    }

    [[nodiscard]] std::uint32_t rate() const override { return rate_; }

    // The channels the unit takes, in the device's order (set only while the unit is stopped).
    [[nodiscard]] std::span<const Speaker> speakers() const noexcept override {
        return std::span<const Speaker>(speakers_.data(), channels_);
    }

    [[nodiscard]] std::uint8_t reported() const noexcept override { return kinds_.load(std::memory_order_relaxed); }

    // The output's latency (output_latency_frames), asked at start and again when the output changes, never on the
    // render thread.
    [[nodiscard]] std::uint32_t queued_frames() const override { return latency_frames_.load(std::memory_order_relaxed); }

    void start(Render render) override {
        @autoreleasepool {
            render_ = std::move(render);
            queue_ = dispatch_queue_create("nebula.audio.device", DISPATCH_QUEUE_SERIAL);
            if (!kept_.start(rate_, render_)) {
                std::fprintf(stderr, "[audio] no output: the game's clock pulls its sound, and the output is tried again\n");
            }
            watching_ = AudioObjectAddPropertyListener(kAudioObjectSystemObject, &kDefaultOutput, &AppleAudioDevice::changed,
                                                       this) == noErr;
        }
    }

    void set_paused(bool paused) override {
        // The clock first when it pulls: then the unit, if it is open.
        kept_.set_paused(paused);
        std::lock_guard<std::mutex> lock(mutex_);
        paused_ = paused;
        if (!open_) {
            return;
        }
        if (paused) {
            (void)AudioOutputUnitStop(unit_);
        } else {
            // The sound comes back rising from silence, not as a step (GainRamp).
            rise_.store(true, std::memory_order_release);
            (void)AudioOutputUnitStart(unit_);
        }
    }

private:
    bool make_unit() {
        AudioComponentDescription wanted{};
        wanted.componentType = kAudioUnitType_Output;
        wanted.componentSubType = kAudioUnitSubType_DefaultOutput;
        wanted.componentManufacturer = kAudioUnitManufacturer_Apple;
        const AudioComponent component = AudioComponentFindNext(nullptr, &wanted);
        if (component == nullptr || AudioComponentInstanceNew(component, &unit_) != noErr) {
            unit_ = nullptr;
        }
        return unit_ != nullptr;
    }

    // KeptOutput's three: the unit's input format for the default output's speakers, initialised and silent; started, with
    // those speakers as the game's; and the front pair for the clock.
    bool prepare_unit() {
        @autoreleasepool {
            return prepare_unit_in_pool();
        }
    }

    bool prepare_unit_in_pool() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (closing_ || !galaxy::apple::audio_answers() || (unit_ == nullptr && !make_unit())) {
            return false;
        }
        close_unit();
        device_ = default_output();
        ready_channels_ = speakers_of(device_, ready_speakers_);
        AURenderCallbackStruct callback{};
        callback.inputProc = &AppleAudioDevice::pull;
        callback.inputProcRefCon = this;
        AudioStreamBasicDescription format{};
        format.mSampleRate = rate_;
        format.mFormatID = kAudioFormatLinearPCM;
        format.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
        format.mChannelsPerFrame = ready_channels_;
        format.mBitsPerChannel = 32;
        format.mBytesPerFrame = 4u * ready_channels_;
        format.mFramesPerPacket = 1;
        format.mBytesPerPacket = 4u * ready_channels_;
        return AudioUnitSetProperty(unit_, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &callback, sizeof(callback)) ==
                   noErr &&
               AudioUnitSetProperty(unit_, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &format, sizeof(format)) == noErr &&
               AudioUnitInitialize(unit_) == noErr;
    }

    bool begin_unit(bool paused) {
        std::lock_guard<std::mutex> lock(mutex_);
        speakers_ = ready_speakers_;
        channels_ = ready_channels_;
        kinds_.store(galaxy::audio::speaker_kinds(std::span<const Speaker>(speakers_.data(), channels_)), std::memory_order_relaxed);
        rise_.store(true, std::memory_order_release);
        paused_ = paused;
        ramp_.set_rate(rate_);
        open_ = paused || AudioOutputUnitStart(unit_) == noErr;
        if (!open_) {
            (void)AudioUnitUninitialize(unit_);
            return false;
        }
        @autoreleasepool {
            if (watched_device_ != device_) {
                unwatch_device();
                watch_device();
            }
            note_device();
        }
        return true;
    }

    void rest() {
        speakers_[0] = Speaker::Left;
        speakers_[1] = Speaker::Right;
        channels_ = 2u;
    }

    // Under mutex_.
    void close_unit() {
        if (unit_ != nullptr) {
            (void)AudioOutputUnitStop(unit_);
            (void)AudioUnitUninitialize(unit_);
        }
        open_ = false;
    }

    static OSStatus pull(void* self, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames, AudioBufferList* out) {
        auto* const device = static_cast<AppleAudioDevice*>(self);
        if (out == nullptr || out->mNumberBuffers == 0u || out->mBuffers[0].mData == nullptr) {
            return noErr;
        }
        const std::uint32_t channels = device->channels_;
        const UInt32 room = out->mBuffers[0].mDataByteSize / (4u * channels);
        const UInt32 count = frames < room ? frames : room;
        auto* const samples = static_cast<float*>(out->mBuffers[0].mData);
        if (device->rise_.exchange(false, std::memory_order_acquire)) {
            device->ramp_.from_silence();
        }
        device->render_(samples, count, device->rate_);
        device->ramp_.apply(samples, count, channels);
        return noErr;
    }

    // Core Audio's notice (on its own thread) that the default output or the device changed: followed on this device's
    // queue, where the unit may be stopped and opened again.
    static OSStatus changed(AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void* self) {
        auto* const device = static_cast<AppleAudioDevice*>(self);
        dispatch_async(device->queue_, ^{
          device->refresh();
        });
        return noErr;
    }

    void refresh() {
        @autoreleasepool {
            bool gone = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (closing_) {
                    return;
                }
                const AudioObjectID now = default_output();
                if (now != device_ || now != watched_device_) {
                    unwatch_device();
                    device_ = now;
                    watch_device();
                } else if (device_value<UInt32>(device_, kAudioDevicePropertyDeviceIsAlive, kAudioObjectPropertyScopeGlobal) == 0u) {
                    std::fprintf(stderr, "[sound] device %s gone; the next default output takes the sound\n", device_name(device_).c_str());
                    return;
                }
                // Another channel set (another device, or the device's own configuration changed): the unit is opened again
                // for it, the clock pulling meanwhile. The same set: nothing stops; only the latency and the log follow.
                std::array<Speaker, kMostChannels> speakers{};
                const std::uint32_t channels = speakers_of(device_, speakers);
                if (open_ && (channels != channels_ || !std::equal(speakers.begin(), speakers.begin() + channels, speakers_.begin()))) {
                    close_unit();
                    gone = true;
                }
                if (!gone) {
                    note_device();
                }
            }
            if (gone) {
                kept_.lost();
            }
            kept_.try_now();  // nothing to do for an output that plays
        }
    }

    // The latency asked again and the device's line logged when something in it changed (under mutex_).
    void note_device() {
        const std::uint32_t latency = output_latency_frames(device_, rate_);
        latency_frames_.store(latency, std::memory_order_relaxed);
        const auto device_rate = static_cast<std::uint32_t>(
            device_value<Float64>(device_, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal) + 0.5);
        if (device_ == noted_device_ && device_rate == noted_rate_ && latency == noted_latency_ && channels_ == noted_channels_) {
            return;
        }
        noted_device_ = device_;
        noted_rate_ = device_rate;
        noted_latency_ = latency;
        noted_channels_ = channels_;
        std::fprintf(stderr, "[sound] device %s %u Hz latency %u frames (%.1f ms), %u channels, the game at %u Hz\n",
                     device_name(device_).c_str(), device_rate, latency, latency * 1000.0 / rate_, channels_, rate_);
    }

    // Listeners on the current device's rate, latency, configuration and life (under mutex_).
    void watch_device() {
        if (device_ == kAudioObjectUnknown) {
            return;
        }
        for (const AudioObjectPropertyAddress& address : kDeviceWatched) {
            (void)AudioObjectAddPropertyListener(device_, &address, &AppleAudioDevice::changed, this);
        }
        watched_device_ = device_;
    }

    void unwatch_device() {
        if (watched_device_ == kAudioObjectUnknown) {
            return;
        }
        for (const AudioObjectPropertyAddress& address : kDeviceWatched) {
            (void)AudioObjectRemovePropertyListener(watched_device_, &address, &AppleAudioDevice::changed, this);
        }
        watched_device_ = kAudioObjectUnknown;
    }

    AudioUnit unit_ = nullptr;
    std::uint32_t rate_ = 48000u;
    bool open_ = false;  // the unit is initialised, and started unless paused
    bool watching_ = false;
    std::mutex mutex_;  // the unit's state, the device watched and the speakers, off the render thread
    bool paused_ = false;
    bool closing_ = false;
    dispatch_queue_t queue_ = nullptr;
    AudioObjectID device_ = kAudioObjectUnknown;
    AudioObjectID watched_device_ = kAudioObjectUnknown;
    AudioObjectID noted_device_ = kAudioObjectUnknown;
    std::uint32_t noted_rate_ = 0u;
    std::uint32_t noted_latency_ = 0u;
    std::uint32_t noted_channels_ = 0u;
    std::array<Speaker, kMostChannels> speakers_{Speaker::Left, Speaker::Right};
    std::uint32_t channels_ = 2u;  // changed only while nothing renders
    std::array<Speaker, kMostChannels> ready_speakers_{Speaker::Left, Speaker::Right};  // the prepared unit's
    std::uint32_t ready_channels_ = 2u;
    std::atomic<std::uint8_t> kinds_{galaxy::audio::kSpeakersFront};
    std::atomic<std::uint32_t> latency_frames_{0u};
    std::atomic<bool> rise_{false};  // the next pull rises from silence (started, resumed, opened again)
    GainRamp ramp_;  // the render thread
    Render render_;
    KeptOutput kept_{{[this] { return prepare_unit(); }, [this](bool paused) { return begin_unit(paused); }, [this] { rest(); }}};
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
