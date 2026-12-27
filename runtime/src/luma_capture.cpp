// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// LumaCore's capture services (docs/modding/reference/services/audio.md): `audio.microphone` and
// `capture.camera`. Each open starts a thread of its own that opens the device, reads it, converts what it gives
// (the microphone to float at the mod's rate and channels; the camera to RGBA rows top first) and posts the item's
// node; the game thread delivers at a frame's start. A device is let go while the game's window is hidden and opened again
// as it comes back (set_window_hidden). No call waits for a device: closing marks the item and lets the
// thread end by itself (it holds the item through a shared_ptr, so nothing it touches is freed under it).
//
// Devices: Windows, WASAPI (shared mode, the default capture endpoint) and Media Foundation (the first video
// capture source, its video processor converting to RGB32); Android, AAudio (the default input) and the NDK's
// Camera2 (the first camera through an image reader, YUV 4:2:0 converted to RGBA); Linux, SDL3's recording (the
// default recording device) and camera (the first camera, V4L2 or PipeWire, converted by SDL to RGBA). Other
// platforms answer LUMA_E_ABSENT; Apple (macOS and iOS) runs AVFoundation's engine input and capture session
// (luma_capture_apple.mm), the system asking the player on the first open and a refusal ending the item as ABSENT.
#include "galaxy/luma_capture_service.h"
#include "galaxy/luma_mod_memory.h"
#include "galaxy/windows_later.h"

#include <luma_capture.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <audioclient.h>
#include <ks.h>
#include <ksmedia.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#elif defined(__ANDROID__)
// Android: AAudio (the microphone) and the NDK's Camera2 with an image reader (the camera).
#include <aaudio/AAudio.h>
#include <camera/NdkCameraCaptureSession.h>
#include <camera/NdkCameraDevice.h>
#include <camera/NdkCameraManager.h>
#include <camera/NdkCameraMetadata.h>
#include <camera/NdkCaptureRequest.h>
#include <media/NdkImage.h>
#include <media/NdkImageReader.h>
#include <SDL3/SDL_system.h>  // the system's question to the player for a device (the Android host is the SDL host)
#include <jni.h>
#include <cstdlib>
#elif defined(NEBULA_CAPTURE_SDL)
// Linux: SDL3's recording and camera (the Linux host is the SDL host).
#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_camera.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_surface.h>

#include <cmath>

#include "galaxy/capture_handover.h"
#include "galaxy/capture_removals.h"
#elif defined(NEBULA_CAPTURE_APPLE)
#include "luma_capture_apple.h"
#endif

namespace galaxy::luma_capture {
namespace {

static_assert(sizeof(LumaAudioMicrophoneDesc) == 16u, "LumaAudioMicrophoneDesc 1.0 is 16 bytes");
static_assert(sizeof(LumaCaptureCameraDesc) == 16u, "LumaCaptureCameraDesc 1.0 is 16 bytes");

constexpr std::size_t kBlocks = 8u;  // microphone blocks waiting: 170 ms at 48 kHz

struct Item;
struct Node {
    LumaEventNode event;  // first, and both plain members: the kernel's node is the Node
    Item* item;
};

// One open device. Members marked g_lock are shared with its thread.
struct Item {
    Node node{};
    const LumaMod* mod = nullptr;
    std::string mod_id;
    LumaHandle handle = 0;
    LumaEventFn fn = nullptr;
    void* user = nullptr;
    bool camera = false;
    std::string device;  // the microphone open_device asked for; "" the default. Set before its thread starts
    std::atomic<bool> stop{false};  // closed, or its mod gone: the thread ends at its next look
    bool open = false;              // g_lock: its thread has the device
    bool closed = false;            // g_lock: no event from now on
    bool posted = false;            // g_lock
    std::int32_t ended = LUMA_OK;   // g_lock: ENDED to give (its status), not LUMA_OK
    // Microphone (g_lock): blocks of LUMA_AUDIO_MICROPHONE_BLOCK_FRAMES × channels.
    std::uint32_t rate = 48000u;
    std::uint32_t channels = 1u;
    std::vector<float> blocks;
    std::size_t ready_first = 0;
    std::size_t ready_count = 0;
    bool lost = false;
    std::vector<float> handing;  // the game thread's copy
    // Camera (g_lock): the newest picture, swapped in by the thread, out by the delivery.
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t fps = 0;
    std::vector<std::uint8_t> ready;
    bool fresh = false;
    bool skipped = false;
    std::uint32_t ready_width = 0;
    std::uint32_t ready_height = 0;
    std::uint64_t ready_time = 0;
    std::vector<std::uint8_t> shown;  // the game thread's
};

// The device threads are detached and may still run as the process ends (a Media Foundation read has no time limit;
// M-092): the lock and the list they meet are made once and never destroyed, so no static destructor frees them
// under a thread. A mod's stop marks its items closed first (the game's end stops every mod, N-2020), so a thread
// still running then posts nothing.
std::mutex& g_lock = *new std::mutex;
std::vector<std::shared_ptr<Item>>& g_items = *new std::vector<std::shared_ptr<Item>>;  // g_lock; an item leaves once
                                                                                        // closed and not queued
const Item* g_delivering = nullptr;          // g_lock
// The window is hidden and the player did not allow a device to go on: each is let go. Changed under g_lock and told by
// g_shown, read by the devices' threads at each look; made once and never destroyed, as g_lock.
std::atomic<bool> g_hold_devices{false};
std::condition_variable& g_shown = *new std::condition_variable;
std::int32_t (*g_test_device)(const TestDevice&) = nullptr;
const std::vector<ListedDevice>* g_test_list = nullptr;

// A device's thread, at each look: it lets its device go.
bool leave(const Item& item) noexcept {
    return item.stop.load(std::memory_order_acquire) || g_hold_devices.load(std::memory_order_acquire);
}

// A device's thread, once its device gives: the player is told from now until the run ends.
[[maybe_unused]] void device_open(Item& item) noexcept {
    const std::lock_guard<std::mutex> lock(g_lock);
    item.open = true;
}

// A camera's thread, with its device's picture size known: its three pictures, so that no frame allocates.
[[maybe_unused]] void size_pictures(Item& item, std::vector<std::uint8_t>& making, std::size_t bytes) {
    making.resize(bytes);
    std::vector<std::uint8_t> ready(bytes);
    const std::lock_guard<std::mutex> lock(g_lock);
    if (!item.fresh) item.ready.swap(ready);
}
std::atomic<const LumaServiceKernel*> g_kernel{nullptr};

// The kernel a call reads and writes the mod's memory through (M-029). Set while a call runs: enter checks it.
const LumaServiceKernel* mod_kernel() noexcept {
    return g_kernel.load(std::memory_order_acquire);
}
std::atomic<LumaHandle> g_next_handle{1};

void report(const LumaMod* mod, const char* where, std::uint32_t code, const char* a = nullptr) noexcept {
    const char* args[1] = {a};
    if (const LumaServiceKernel* kernel = g_kernel.load(std::memory_order_acquire)) {
        kernel->report(mod, where, code, args, a == nullptr ? 0u : 1u);
    }
}

std::int32_t enter(const LumaMod* mod, const char* where) noexcept {
    const LumaServiceKernel* kernel = g_kernel.load(std::memory_order_acquire);
    if (kernel == nullptr) {
        return LUMA_E_CANCELLED;
    }
    if (mod == nullptr || kernel->mod_id(mod) == nullptr) {
        kernel->unknown_mod(where);
        return LUMA_E_ARGUMENT;
    }
    if (kernel->mod_live(mod) == 0) {
        return LUMA_E_CANCELLED;
    }
    if (kernel->game_thread() == 0) {
        report(mod, where, 100u);  // Service.Thread
        return LUMA_E_THREAD;
    }
    return LUMA_OK;
}

std::int32_t argument(const LumaMod* mod, const char* where, const char* name) noexcept {
    report(mod, where, 101u, name);  // Service.Argument
    return LUMA_E_ARGUMENT;
}

std::int32_t struct_size(const LumaMod* mod, const char* where, const char* name, std::uint32_t found,
                         std::uint32_t expected) noexcept {
    const std::string a = std::to_string(found);
    const std::string b = std::to_string(expected);
    const char* args[3] = {name, a.c_str(), b.c_str()};
    if (const LumaServiceKernel* kernel = g_kernel.load(std::memory_order_acquire)) {
        kernel->report(mod, where, 103u, args, 3u);  // Service.StructSize
    }
    return LUMA_E_ARGUMENT;
}

// With g_lock: queue the item's node (once). Any thread.
void post_locked(Item* item) noexcept {
    if (item->posted || item->closed) {
        return;
    }
    const LumaServiceKernel* kernel = g_kernel.load(std::memory_order_acquire);
    if (kernel != nullptr && kernel->post(&item->node.event) == LUMA_OK) {
        item->posted = true;
    }
}

// Game thread, with g_lock: lets go of the closed items no queue or delivery holds (their threads may still run on
// their own reference).
void reap_locked() {
    g_items.erase(std::remove_if(g_items.begin(), g_items.end(),
                                 [](const std::shared_ptr<Item>& item) {
                                     return item->closed && !item->posted && item.get() != g_delivering;
                                 }),
                  g_items.end());
}

// The device's thread, with g_lock: it ended on its own (status ABSENT or IO).
[[maybe_unused]] void end_locked(Item* item, std::int32_t status) noexcept {
    if (!item->closed && item->ended == LUMA_OK) {
        item->ended = status;
        post_locked(item);
    }
}

// A camera's thread, with a whole picture in `making`: it is the newest one, and `making` the one it takes the place of.
[[maybe_unused]] void give_picture(Item& item, std::vector<std::uint8_t>& making, std::uint32_t width, std::uint32_t height) {
    const auto now = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    const std::size_t bytes = making.size();
    {
        const std::lock_guard<std::mutex> lock(g_lock);
        if (item.closed) return;
        item.skipped |= item.fresh;
        item.ready.swap(making);
        item.fresh = true;
        item.ready_width = width;
        item.ready_height = height;
        item.ready_time = now;
        post_locked(&item);
    }
    making.resize(bytes);  // the delivery's first swap gives back an empty one
}

// What a device's run leaves behind it, done however the run ends (it may end by an exception: std::vector allocates).
template <typename F>
class AtEnd {
public:
    explicit AtEnd(F f) : f_(std::move(f)) {}
    ~AtEnd() { f_(); }
    AtEnd(const AtEnd&) = delete;
    AtEnd& operator=(const AtEnd&) = delete;

private:
    F f_;
};

// ---- The microphone's conversion (its thread) ----------------------------------------------------------------------

// Device frames (float, `in_channels` each) to the mod's rate and channels, into blocks.
struct Converter {
    double place = 0.0;    // between `last` and the next device frame
    float last[2] = {0.0f, 0.0f};
    bool started = false;
    std::vector<float> filling;
    std::size_t filled = 0;

    void push(Item& item, const float* in, std::size_t frames, std::uint32_t in_channels, std::uint32_t in_rate) {
        const double step = static_cast<double>(in_rate) / static_cast<double>(item.rate);
        const std::size_t out_channels = item.channels;
        if (filling.size() != LUMA_AUDIO_MICROPHONE_BLOCK_FRAMES * out_channels) {
            filling.assign(LUMA_AUDIO_MICROPHONE_BLOCK_FRAMES * out_channels, 0.0f);
            filled = 0;
        }
        for (std::size_t f = 0; f < frames; ++f) {
            const float* frame = in + f * in_channels;
            const float left = frame[0];
            const float right = in_channels >= 2u ? frame[1] : frame[0];
            if (!started) {
                last[0] = left;
                last[1] = right;
                started = true;
                continue;
            }
            // Outputs between the last device frame and this one.
            while (place < 1.0) {
                const auto t = static_cast<float>(place);
                const float l = last[0] + (left - last[0]) * t;
                const float r = last[1] + (right - last[1]) * t;
                float* to = filling.data() + filled * out_channels;
                if (out_channels == 1u) {
                    to[0] = 0.5f * (l + r);
                } else {
                    to[0] = l;
                    to[1] = r;
                }
                if (++filled == LUMA_AUDIO_MICROPHONE_BLOCK_FRAMES) {
                    filled = 0;
                    hand(item);
                }
                place += step;
            }
            place -= 1.0;
            last[0] = left;
            last[1] = right;
        }
    }

    void hand(Item& item) {
        const std::lock_guard<std::mutex> lock(g_lock);
        if (item.closed) {
            return;
        }
        if (item.ready_count == kBlocks) {
            item.lost = true;
            return;
        }
        const std::size_t block = LUMA_AUDIO_MICROPHONE_BLOCK_FRAMES * item.channels;
        const std::size_t slot = (item.ready_first + item.ready_count) % kBlocks;
        std::copy(filling.begin(), filling.end(), item.blocks.begin() + static_cast<std::ptrdiff_t>(slot * block));
        item.ready_count++;
        post_locked(&item);
    }
};

#if defined(_WIN32)

template <typename T>
void let_go(T*& p) noexcept {
    if (p != nullptr) {
        p->Release();
        p = nullptr;
    }
}

std::string utf8_of(const wchar_t* wide) {
    if (wide == nullptr) return {};
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (bytes <= 1) return {};
    std::string out(static_cast<std::size_t>(bytes), '\0');
    (void)WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), bytes, nullptr, nullptr);
    out.resize(static_cast<std::size_t>(bytes) - 1u);
    return out;
}

std::wstring wide_of(const std::string& utf8) {
    const int units = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (units <= 1) return {};
    std::wstring out(static_cast<std::size_t>(units), L'\0');
    (void)MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, out.data(), units);
    out.resize(static_cast<std::size_t>(units) - 1u);
    return out;
}

// The active capture endpoints, the default marked. False: the system did not answer.
bool list_microphones(std::vector<ListedDevice>& out) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* devices = nullptr;
    IMMDeviceCollection* all = nullptr;
    const AtEnd close([&] {
        let_go(all);
        let_go(devices);
        if (SUCCEEDED(com)) CoUninitialize();
    });
    UINT count = 0;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                reinterpret_cast<void**>(&devices))) ||
        FAILED(devices->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &all)) || FAILED(all->GetCount(&count))) {
        return false;
    }
    std::string usual;
    {
        IMMDevice* device = nullptr;
        LPWSTR id = nullptr;
        if (SUCCEEDED(devices->GetDefaultAudioEndpoint(eCapture, eConsole, &device)) && SUCCEEDED(device->GetId(&id))) {
            usual = utf8_of(id);
            CoTaskMemFree(id);
        }
        let_go(device);
    }
    // PKEY_Device_FriendlyName, written out: the header that defines it would define every other key here too.
    const PROPERTYKEY friendly = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
    for (UINT i = 0; i < count && out.size() < LUMA_AUDIO_MICROPHONE_DEVICES_MOST; ++i) {
        IMMDevice* device = nullptr;
        IPropertyStore* store = nullptr;
        LPWSTR id = nullptr;
        if (SUCCEEDED(all->Item(i, &device)) && SUCCEEDED(device->GetId(&id))) {
            ListedDevice one;
            one.id = utf8_of(id);
            one.is_default = one.id == usual;
            PROPVARIANT name;
            PropVariantInit(&name);
            if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store)) && SUCCEEDED(store->GetValue(friendly, &name)) &&
                name.vt == VT_LPWSTR) {
                one.name = utf8_of(name.pwszVal);
            }
            (void)PropVariantClear(&name);
            out.push_back(std::move(one));
        }
        if (id != nullptr) CoTaskMemFree(id);
        let_go(store);
        let_go(device);
    }
    return true;
}
constexpr bool kListsMicrophones = true;

// The asked capture endpoint (the default for "") until stop: ABSENT when there is none (or it is refused), IO when it
// goes.
std::int32_t run_microphone(Item& item) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* devices = nullptr;
    IMMDevice* device = nullptr;
    IAudioClient* client = nullptr;
    IAudioCaptureClient* capture = nullptr;
    WAVEFORMATEX* format = nullptr;
    HANDLE ready = nullptr;
    std::int32_t status = LUMA_E_ABSENT;
    Converter converter;
    std::vector<float> floats;
    const AtEnd close([&] {
        let_go(capture);
        let_go(client);
        let_go(device);
        let_go(devices);
        if (format != nullptr) {
            CoTaskMemFree(format);
        }
        if (ready != nullptr) {
            CloseHandle(ready);
        }
        if (SUCCEEDED(com)) {
            CoUninitialize();
        }
    });
    do {
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                    reinterpret_cast<void**>(&devices))) ||
            FAILED(item.device.empty() ? devices->GetDefaultAudioEndpoint(eCapture, eConsole, &device)
                                       : devices->GetDevice(wide_of(item.device).c_str(), &device)) ||
            FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client))) ||
            FAILED(client->GetMixFormat(&format))) {
            break;  // none, or the system's privacy setting refuses it: ABSENT
        }
        bool is_float = format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
        if (format->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
            const auto* extensible = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(format);
            is_float = IsEqualGUID(extensible->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) != 0;
        }
        const std::uint32_t bits = format->wBitsPerSample;
        const std::uint32_t in_channels = std::max<std::uint32_t>(format->nChannels, 1u);
        const std::uint32_t in_rate = format->nSamplesPerSec;
        if ((is_float && bits != 32u) || (!is_float && bits != 16u && bits != 24u && bits != 32u) || in_rate == 0u) {
            break;
        }
        ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (ready == nullptr ||
            FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 200000, 0, format,
                                      nullptr)) ||
            FAILED(client->SetEventHandle(ready)) ||
            FAILED(client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&capture))) ||
            FAILED(client->Start())) {
            break;
        }
        // The most one packet holds is the device's whole buffer: no packet allocates.
        UINT32 most_frames = 0;
        if (FAILED(client->GetBufferSize(&most_frames))) {
            break;
        }
        floats.resize(static_cast<std::size_t>(most_frames) * in_channels);
        status = LUMA_OK;
        device_open(item);
        const std::uint32_t bytes = bits / 8u;
        while (!leave(item)) {
            (void)WaitForSingleObject(ready, 100);
            UINT32 packet = 0;
            HRESULT result = S_OK;
            while (SUCCEEDED(result = capture->GetNextPacketSize(&packet)) && packet > 0u) {
                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                if (FAILED(result = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) {
                    break;
                }
                floats.resize(static_cast<std::size_t>(frames) * in_channels);
                for (std::size_t i = 0; i < floats.size(); ++i) {
                    float value = 0.0f;
                    if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) == 0u) {
                        const BYTE* at = data + i * bytes;
                        if (is_float) {
                            std::memcpy(&value, at, 4u);
                        } else if (bits == 16u) {
                            std::int16_t v;
                            std::memcpy(&v, at, 2u);
                            value = static_cast<float>(v) / 32768.0f;
                        } else if (bits == 24u) {
                            const std::int32_t v = static_cast<std::int32_t>(static_cast<std::uint32_t>(at[0]) << 8u |
                                                                             static_cast<std::uint32_t>(at[1]) << 16u |
                                                                             static_cast<std::uint32_t>(at[2]) << 24u);
                            value = static_cast<float>(v) / 2147483648.0f;
                        } else {
                            std::int32_t v;
                            std::memcpy(&v, at, 4u);
                            value = static_cast<float>(v) / 2147483648.0f;
                        }
                    }
                    floats[i] = value;
                }
                (void)capture->ReleaseBuffer(frames);
                converter.push(item, floats.data(), frames, in_channels, in_rate);
            }
            if (FAILED(result)) {
                status = LUMA_E_IO;  // AUDCLNT_E_DEVICE_INVALIDATED and the like: unplugged or taken
                break;
            }
        }
        (void)client->Stop();
    } while (false);
    return status;
}

// The first video capture source until stop, converted to RGBA rows top first.
std::int32_t run_camera(Item& item) {
    if (!galaxy::win::media_foundation_present()) {
        return LUMA_E_ABSENT;  // Windows N and KN: no camera to find, as on a PC without one
    }
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool started = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    IMFAttributes* find = nullptr;
    IMFActivate** sources = nullptr;
    UINT32 source_count = 0;
    IMFMediaSource* source = nullptr;
    IMFAttributes* settings = nullptr;
    IMFSourceReader* reader = nullptr;
    IMFMediaType* wanted = nullptr;
    IMFMediaType* given = nullptr;
    std::int32_t status = LUMA_E_ABSENT;
    std::vector<std::uint8_t> picture;
    const AtEnd close([&] {
        let_go(given);
        let_go(wanted);
        let_go(reader);
        let_go(settings);
        if (source != nullptr) {
            (void)source->Shutdown();
            let_go(source);
        }
        for (UINT32 i = 0; i < source_count; ++i) {
            let_go(sources[i]);
        }
        if (sources != nullptr) {
            CoTaskMemFree(sources);
        }
        let_go(find);
        if (started) {
            (void)MFShutdown();
        }
        if (SUCCEEDED(com)) {
            CoUninitialize();
        }
    });
    do {
        if (!started || FAILED(MFCreateAttributes(&find, 1)) ||
            FAILED(find->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID)) ||
            FAILED(MFEnumDeviceSources(find, &sources, &source_count)) || source_count == 0u ||
            FAILED(sources[0]->ActivateObject(IID_PPV_ARGS(&source))) || FAILED(MFCreateAttributes(&settings, 1)) ||
            FAILED(settings->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE)) ||
            FAILED(MFCreateSourceReaderFromMediaSource(source, settings, &reader)) ||
            FAILED(MFCreateMediaType(&wanted)) || FAILED(wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) ||
            FAILED(wanted->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32))) {
            break;
        }
        if (item.width != 0u) {
            (void)MFSetAttributeSize(wanted, MF_MT_FRAME_SIZE, item.width, item.height);
        }
        if (item.fps != 0u) {
            (void)MFSetAttributeRatio(wanted, MF_MT_FRAME_RATE, item.fps, 1u);
        }
        const DWORD stream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
        if (FAILED(reader->SetCurrentMediaType(stream, nullptr, wanted))) {
            // The size or rate asked is not one the camera gives: its own, still RGB32.
            (void)wanted->DeleteItem(MF_MT_FRAME_SIZE);
            (void)wanted->DeleteItem(MF_MT_FRAME_RATE);
            if (FAILED(reader->SetCurrentMediaType(stream, nullptr, wanted))) {
                break;
            }
        }
        UINT32 width = 0;
        UINT32 height = 0;
        if (FAILED(reader->GetCurrentMediaType(stream, &given)) ||
            FAILED(MFGetAttributeSize(given, MF_MT_FRAME_SIZE, &width, &height)) || width == 0u || height == 0u) {
            break;
        }
        // RGB32's default stride is negative for rows bottom first.
        const auto stride = static_cast<std::int32_t>(MFGetAttributeUINT32(given, MF_MT_DEFAULT_STRIDE, width * 4u));
        size_pictures(item, picture, static_cast<std::size_t>(width) * height * 4u);
        status = LUMA_OK;
        device_open(item);
        while (!leave(item)) {
            DWORD index = 0;
            DWORD flags = 0;
            LONGLONG when = 0;
            IMFSample* sample = nullptr;
            if (FAILED(reader->ReadSample(stream, 0, &index, &flags, &when, &sample))) {
                status = LUMA_E_IO;
                break;
            }
            if ((flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)) != 0u) {
                let_go(sample);
                status = LUMA_E_IO;
                break;
            }
            if (sample == nullptr) {
                continue;
            }
            IMFMediaBuffer* buffer = nullptr;
            BYTE* bytes = nullptr;
            DWORD length = 0;
            if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)) &&
                SUCCEEDED(buffer->Lock(&bytes, nullptr, &length))) {
                const std::size_t row = static_cast<std::size_t>(width) * 4u;
                const std::size_t step = static_cast<std::size_t>(stride < 0 ? -stride : stride);
                if (step >= row && length >= step * (height - 1u) + row) {
                    for (UINT32 y = 0; y < height; ++y) {
                        const BYTE* from = bytes + (stride < 0 ? (height - 1u - y) : y) * step;
                        std::uint8_t* to = picture.data() + y * row;
                        for (UINT32 x = 0; x < width; ++x) {  // BGRA to RGBA, alpha opaque
                            to[x * 4u] = from[x * 4u + 2u];
                            to[x * 4u + 1u] = from[x * 4u + 1u];
                            to[x * 4u + 2u] = from[x * 4u];
                            to[x * 4u + 3u] = 255u;
                        }
                    }
                    give_picture(item, picture, width, height);
                }
                (void)buffer->Unlock();
            }
            let_go(buffer);
            let_go(sample);
        }
    } while (false);
    return status;
}

constexpr bool kHasDevices = true;
#elif defined(__ANDROID__)

// ---- Android: AAudio and the NDK's Camera2 --------------------------------------------------------------------------

// The player's answer to the system's question for a device: -1 until it comes.
struct Asked {
    std::atomic<int> answer{-1};
};

void asked_answer(void* userdata, const char*, bool granted) {
    // The callback's own reference: the asking thread may have gone on (stop) before the player answered.
    auto* const held = static_cast<std::shared_ptr<Asked>*>(userdata);
    (*held)->answer.store(granted ? 1 : 0, std::memory_order_release);
    delete held;
}

// Whether the app may use the device `permission` names: the system asks the player the first time (a mod reaches
// here only after the player consented to its capture permission); false when refused, when the
// question cannot be asked, or when the item is closed before the answer.
bool may_use(const Item& item, const char* permission) {
    const auto asked = std::make_shared<Asked>();
    auto* const held = new std::shared_ptr<Asked>(asked);
    if (!SDL_RequestAndroidPermission(permission, asked_answer, held)) {
        delete held;
        return false;
    }
    while (asked->answer.load(std::memory_order_acquire) < 0) {
        if (leave(item)) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return asked->answer.load(std::memory_order_acquire) == 1;
}

// The inputs AudioManager knows (AudioDeviceInfo): the id is its number, which AAudio takes.
bool list_microphones(std::vector<ListedDevice>& out) {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (env == nullptr || activity == nullptr || env->PushLocalFrame(64) != 0) return false;
    const AtEnd close([&] {
        if (env->ExceptionCheck()) env->ExceptionClear();
        (void)env->PopLocalFrame(nullptr);
    });
    const jclass context = env->GetObjectClass(activity);
    const jmethodID service = env->GetMethodID(context, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
    if (service == nullptr) return false;
    const jobject manager = env->CallObjectMethod(activity, service, env->NewStringUTF("audio"));
    if (manager == nullptr || env->ExceptionCheck()) return false;
    const jmethodID get = env->GetMethodID(env->GetObjectClass(manager), "getDevices", "(I)[Landroid/media/AudioDeviceInfo;");
    if (get == nullptr) return false;
    const auto devices = static_cast<jobjectArray>(env->CallObjectMethod(manager, get, 1));  // GET_DEVICES_INPUTS
    if (devices == nullptr || env->ExceptionCheck()) return false;
    const jsize count = env->GetArrayLength(devices);
    for (jsize i = 0; i < count && out.size() < LUMA_AUDIO_MICROPHONE_DEVICES_MOST; ++i) {
        const jobject device = env->GetObjectArrayElement(devices, i);
        const jclass kind_of = env->GetObjectClass(device);
        const jint id = env->CallIntMethod(device, env->GetMethodID(kind_of, "getId", "()I"));
        const jint type = env->CallIntMethod(device, env->GetMethodID(kind_of, "getType", "()I"));
        ListedDevice one;
        // AudioDeviceInfo's types. The others (telephony, the FM tuner, the echo reference) are no microphone.
        switch (type) {
            case 15: one.kind = LUMA_AUDIO_MICROPHONE_KIND_BUILT_IN; break;
            case 3: one.kind = LUMA_AUDIO_MICROPHONE_KIND_WIRED; break;
            case 11: case 12: case 22: one.kind = LUMA_AUDIO_MICROPHONE_KIND_USB; break;
            case 7: case 26: one.kind = LUMA_AUDIO_MICROPHONE_KIND_BLUETOOTH; break;
            default: continue;
        }
        one.id = std::to_string(id);
        const jobject product = env->CallObjectMethod(device, env->GetMethodID(kind_of, "getProductName", "()Ljava/lang/CharSequence;"));
        if (product != nullptr) {
            const auto text = static_cast<jstring>(env->CallObjectMethod(
                product, env->GetMethodID(env->GetObjectClass(product), "toString", "()Ljava/lang/String;")));
            if (text != nullptr) {
                if (const char* chars = env->GetStringUTFChars(text, nullptr)) {
                    one.name = chars;
                    env->ReleaseStringUTFChars(text, chars);
                }
            }
        }
        out.push_back(std::move(one));
        env->DeleteLocalRef(device);
    }
    return true;
}
constexpr bool kListsMicrophones = true;

// The asked input (the default for "") until stop: ABSENT when there is none or the app may not record (the player
// refused RECORD_AUDIO), IO when it goes (unplugged, taken by a call).
std::int32_t run_microphone(Item& item) {
    AAudioStreamBuilder* builder = nullptr;
    AAudioStream* stream = nullptr;
    std::int32_t status = LUMA_E_ABSENT;
    Converter converter;
    const AtEnd close([&] {
        if (stream != nullptr) {
            (void)AAudioStream_close(stream);
        }
        if (builder != nullptr) {
            (void)AAudioStreamBuilder_delete(builder);
        }
    });
    do {
        if (!may_use(item, "android.permission.RECORD_AUDIO")) {
            break;
        }
        if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK) {
            break;
        }
        AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_INPUT);
        AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
        AAudioStreamBuilder_setChannelCount(builder, static_cast<std::int32_t>(item.channels));
        AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
        AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_NONE);
        if (!item.device.empty()) {
            const int id = std::atoi(item.device.c_str());
            if (id <= 0) break;
            AAudioStreamBuilder_setDeviceId(builder, id);
        }
        if (AAudioStreamBuilder_openStream(builder, &stream) != AAUDIO_OK || stream == nullptr) {
            break;
        }
        const std::int32_t in_rate = AAudioStream_getSampleRate(stream);
        const std::int32_t in_channels = AAudioStream_getChannelCount(stream);
        if (in_rate <= 0 || in_channels <= 0 || AAudioStream_getFormat(stream) != AAUDIO_FORMAT_PCM_FLOAT ||
            AAudioStream_requestStart(stream) != AAUDIO_OK) {
            break;
        }
        // A fiftieth of a second a read; a read waits at most a tenth, so stop is seen soon.
        const std::int32_t frames_a_read = std::max(in_rate / 50, 64);
        std::vector<float> floats(static_cast<std::size_t>(frames_a_read) * static_cast<std::size_t>(in_channels));
        status = LUMA_OK;
        device_open(item);
        while (!leave(item)) {
            const aaudio_result_t got = AAudioStream_read(stream, floats.data(), frames_a_read, 100000000);
            if (got < 0) {
                status = LUMA_E_IO;  // AAUDIO_ERROR_DISCONNECTED and the like
                break;
            }
            if (got > 0) {
                converter.push(item, floats.data(), static_cast<std::size_t>(got), static_cast<std::uint32_t>(in_channels),
                               static_cast<std::uint32_t>(in_rate));
            }
        }
        (void)AAudioStream_requestStop(stream);
    } while (false);
    return status;
}

// What the camera's own callbacks tell its thread.
struct CameraState {
    std::atomic<bool> gone{false};
};

void camera_disconnected(void* context, ACameraDevice*) {
    static_cast<CameraState*>(context)->gone.store(true, std::memory_order_release);
}

void camera_error(void* context, ACameraDevice*, int) {
    static_cast<CameraState*>(context)->gone.store(true, std::memory_order_release);
}

void session_quiet(void*, ACameraCaptureSession*) {}

// One byte of colour from YUV (BT.601, full swing as the camera's JPEG-range output).
inline std::uint8_t to_byte(int v) noexcept {
    return static_cast<std::uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

// The first camera until stop, its YUV 4:2:0 pictures converted to RGBA rows top first: ABSENT when there is none or
// the app may not use it (CAMERA not granted), IO when it goes.
std::int32_t run_camera(Item& item) {
    ACameraManager* manager = ACameraManager_create();
    ACameraIdList* ids = nullptr;
    ACameraMetadata* about = nullptr;
    ACameraDevice* device = nullptr;
    AImageReader* reader = nullptr;
    ACaptureRequest* request = nullptr;
    ACameraOutputTarget* target = nullptr;
    ACaptureSessionOutputContainer* outputs = nullptr;
    ACaptureSessionOutput* output = nullptr;
    ACameraCaptureSession* session = nullptr;
    CameraState state;
    std::int32_t status = LUMA_E_ABSENT;
    std::vector<std::uint8_t> picture;
    const AtEnd close([&] {
        if (session != nullptr) {
            ACameraCaptureSession_close(session);
        }
        if (output != nullptr) {
            ACaptureSessionOutput_free(output);
        }
        if (outputs != nullptr) {
            ACaptureSessionOutputContainer_free(outputs);
        }
        if (target != nullptr) {
            ACameraOutputTarget_free(target);
        }
        if (request != nullptr) {
            ACaptureRequest_free(request);
        }
        if (device != nullptr) {
            (void)ACameraDevice_close(device);
        }
        if (reader != nullptr) {
            AImageReader_delete(reader);
        }
        if (about != nullptr) {
            ACameraMetadata_free(about);
        }
        if (ids != nullptr) {
            ACameraManager_deleteCameraIdList(ids);
        }
        if (manager != nullptr) {
            ACameraManager_delete(manager);
        }
    });
    do {
        if (!may_use(item, "android.permission.CAMERA")) {
            break;
        }
        if (manager == nullptr || ACameraManager_getCameraIdList(manager, &ids) != ACAMERA_OK || ids == nullptr ||
            ids->numCameras < 1) {
            break;
        }
        const char* const id = ids->cameraIds[0];
        // The size: the one asked when the camera gives it as YUV 4:2:0, else its first such size (its own).
        std::int32_t width = 0;
        std::int32_t height = 0;
        if (ACameraManager_getCameraCharacteristics(manager, id, &about) == ACAMERA_OK && about != nullptr) {
            ACameraMetadata_const_entry sizes{};
            if (ACameraMetadata_getConstEntry(about, ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, &sizes) == ACAMERA_OK) {
                for (std::uint32_t i = 0; i + 3u < sizes.count; i += 4u) {  // format, width, height, input
                    if (sizes.data.i32[i] != AIMAGE_FORMAT_YUV_420_888 || sizes.data.i32[i + 3u] != 0) {
                        continue;
                    }
                    const std::int32_t w = sizes.data.i32[i + 1u];
                    const std::int32_t h = sizes.data.i32[i + 2u];
                    if (width == 0) {
                        width = w;
                        height = h;
                    }
                    if (static_cast<std::uint32_t>(w) == item.width && static_cast<std::uint32_t>(h) == item.height) {
                        width = w;
                        height = h;
                        break;
                    }
                }
            }
        }
        if (width <= 0 || height <= 0) {
            break;
        }
        ACameraDevice_StateCallbacks device_calls{};
        device_calls.context = &state;
        device_calls.onDisconnected = camera_disconnected;
        device_calls.onError = camera_error;
        if (ACameraManager_openCamera(manager, id, &device_calls, &device) != ACAMERA_OK || device == nullptr) {
            break;  // ACAMERA_ERROR_PERMISSION_DENIED, or in use
        }
        if (AImageReader_new(width, height, AIMAGE_FORMAT_YUV_420_888, 2, &reader) != AMEDIA_OK || reader == nullptr) {
            break;
        }
        ANativeWindow* window = nullptr;
        if (AImageReader_getWindow(reader, &window) != AMEDIA_OK || window == nullptr) {
            break;
        }
        ACameraCaptureSession_stateCallbacks session_calls{};
        session_calls.context = &state;
        session_calls.onClosed = session_quiet;
        session_calls.onReady = session_quiet;
        session_calls.onActive = session_quiet;
        if (ACameraDevice_createCaptureRequest(device, TEMPLATE_PREVIEW, &request) != ACAMERA_OK ||
            ACameraOutputTarget_create(window, &target) != ACAMERA_OK ||
            ACaptureRequest_addTarget(request, target) != ACAMERA_OK ||
            ACaptureSessionOutputContainer_create(&outputs) != ACAMERA_OK ||
            ACaptureSessionOutput_create(window, &output) != ACAMERA_OK ||
            ACaptureSessionOutputContainer_add(outputs, output) != ACAMERA_OK ||
            ACameraDevice_createCaptureSession(device, outputs, &session_calls, &session) != ACAMERA_OK ||
            ACameraCaptureSession_setRepeatingRequest(session, nullptr, 1, &request, nullptr) != ACAMERA_OK) {
            break;
        }
        const auto w = static_cast<std::size_t>(width);
        const auto h = static_cast<std::size_t>(height);
        size_pictures(item, picture, w * h * 4u);
        status = LUMA_OK;
        device_open(item);
        while (!leave(item)) {
            if (state.gone.load(std::memory_order_acquire)) {
                status = LUMA_E_IO;
                break;
            }
            AImage* image = nullptr;
            if (AImageReader_acquireLatestImage(reader, &image) != AMEDIA_OK || image == nullptr) {
                std::this_thread::sleep_for(std::chrono::milliseconds(4));  // none yet
                continue;
            }
            std::uint8_t* y_plane = nullptr;
            std::uint8_t* u_plane = nullptr;
            std::uint8_t* v_plane = nullptr;
            int y_length = 0;
            int u_length = 0;
            int v_length = 0;
            std::int32_t y_row = 0;
            std::int32_t uv_row = 0;
            std::int32_t uv_step = 0;
            const bool planes = AImage_getPlaneData(image, 0, &y_plane, &y_length) == AMEDIA_OK &&
                                AImage_getPlaneData(image, 1, &u_plane, &u_length) == AMEDIA_OK &&
                                AImage_getPlaneData(image, 2, &v_plane, &v_length) == AMEDIA_OK &&
                                AImage_getPlaneRowStride(image, 0, &y_row) == AMEDIA_OK &&
                                AImage_getPlaneRowStride(image, 1, &uv_row) == AMEDIA_OK &&
                                AImage_getPlanePixelStride(image, 1, &uv_step) == AMEDIA_OK;
            // Every read below stays inside the planes' lengths.
            const bool whole = planes && y_row >= width && uv_row > 0 && uv_step > 0 &&
                               static_cast<std::size_t>(y_length) >= static_cast<std::size_t>(y_row) * (h - 1u) + w &&
                               static_cast<std::size_t>(u_length) >=
                                   static_cast<std::size_t>(uv_row) * ((h - 1u) / 2u) + ((w - 1u) / 2u) * static_cast<std::size_t>(uv_step) + 1u &&
                               static_cast<std::size_t>(v_length) >=
                                   static_cast<std::size_t>(uv_row) * ((h - 1u) / 2u) + ((w - 1u) / 2u) * static_cast<std::size_t>(uv_step) + 1u;
            if (whole) {
                for (std::size_t row = 0; row < h; ++row) {
                    const std::uint8_t* ys = y_plane + row * static_cast<std::size_t>(y_row);
                    const std::uint8_t* us = u_plane + (row / 2u) * static_cast<std::size_t>(uv_row);
                    const std::uint8_t* vs = v_plane + (row / 2u) * static_cast<std::size_t>(uv_row);
                    std::uint8_t* to = picture.data() + row * w * 4u;
                    for (std::size_t x = 0; x < w; ++x) {
                        const int luma = ys[x];
                        const int cb = us[(x / 2u) * static_cast<std::size_t>(uv_step)] - 128;
                        const int cr = vs[(x / 2u) * static_cast<std::size_t>(uv_step)] - 128;
                        to[x * 4u] = to_byte(luma + ((cr * 359) >> 8));
                        to[x * 4u + 1u] = to_byte(luma - ((cb * 88 + cr * 183) >> 8));
                        to[x * 4u + 2u] = to_byte(luma + ((cb * 454) >> 8));
                        to[x * 4u + 3u] = 255u;
                    }
                }
                give_picture(item, picture, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
            }
            AImage_delete(image);
        }
        (void)ACameraCaptureSession_stopRepeating(session);
    } while (false);
    return status;
}

constexpr bool kHasDevices = true;
#elif defined(NEBULA_CAPTURE_SDL)

// Linux: SDL3's recording (PipeWire, PulseAudio or ALSA, whichever SDL's audio runs on) and its camera (V4L2 or
// PipeWire). The host started SDL's audio; the camera's part is started once, on the main thread, by the first open.

constexpr auto kPollWait = std::chrono::milliseconds(4);

// The default recording device until stop, as float at the mod's rate and channels (SDL converts). One opened as the
// default follows the system's default; one unplugged with nothing to follow gives silence until closed.
// SDL numbers a device anew each time it is plugged in: the id a mod keeps is its name.
bool list_microphones(std::vector<ListedDevice>& out) {
    if (SDL_WasInit(SDL_INIT_AUDIO) == 0u) return false;
    int count = 0;
    SDL_AudioDeviceID* ids = SDL_GetAudioRecordingDevices(&count);
    if (ids == nullptr) return false;
    // SDL takes the system's default here too and gives its name: the first of that name is what `open` takes now.
    const char* const usual = SDL_GetAudioDeviceName(SDL_AUDIO_DEVICE_DEFAULT_RECORDING);
    bool marked = usual == nullptr;
    for (int i = 0; i < count && out.size() < LUMA_AUDIO_MICROPHONE_DEVICES_MOST; ++i) {
        const char* name = SDL_GetAudioDeviceName(ids[i]);
        if (name == nullptr || name[0] == '\0') continue;
        const bool is_default = !marked && std::strcmp(name, usual) == 0;
        marked = marked || is_default;
        out.push_back(ListedDevice{name, name, is_default, LUMA_AUDIO_MICROPHONE_KIND_UNKNOWN});
    }
    SDL_free(ids);
    return true;
}
constexpr bool kListsMicrophones = true;

// The device of that name, 0 with none.
SDL_AudioDeviceID recording_named(const std::string& wanted) {
    int count = 0;
    SDL_AudioDeviceID found = 0;
    if (SDL_AudioDeviceID* ids = SDL_GetAudioRecordingDevices(&count)) {
        for (int i = 0; i < count && found == 0; ++i) {
            const char* name = SDL_GetAudioDeviceName(ids[i]);
            if (name != nullptr && wanted == name) found = ids[i];
        }
        SDL_free(ids);
    }
    return found;
}

std::int32_t run_microphone(Item& item) {
    std::int32_t status = LUMA_E_ABSENT;
    SDL_AudioStream* stream = nullptr;
    Converter converter;
    std::vector<float> floats;
    const AtEnd close([&] {
        if (stream != nullptr) {
            SDL_DestroyAudioStream(stream);
        }
    });
    do {
        if (SDL_WasInit(SDL_INIT_AUDIO) == 0u) {
            break;
        }
        SDL_AudioSpec spec{};
        spec.format = SDL_AUDIO_F32;
        spec.channels = static_cast<int>(item.channels);
        spec.freq = static_cast<int>(item.rate);
        const SDL_AudioDeviceID asked =
            item.device.empty() ? SDL_AUDIO_DEVICE_DEFAULT_RECORDING : recording_named(item.device);
        if (asked == 0) break;
        stream = SDL_OpenAudioDeviceStream(asked, &spec, nullptr, nullptr);
        if (stream == nullptr || !SDL_ResumeAudioStreamDevice(stream)) {
            break;  // none, or the system refuses it: ABSENT
        }
        const std::size_t frame_bytes = sizeof(float) * item.channels;
        const std::size_t frames_a_read = std::max<std::size_t>(item.rate / 10u, 64u);  // a tenth of a second at most
        floats.resize(frames_a_read * item.channels);
        status = LUMA_OK;
        device_open(item);
        while (!leave(item)) {
            const int have = SDL_GetAudioStreamAvailable(stream);
            if (have < 0) {
                status = LUMA_E_IO;
                break;
            }
            const std::size_t frames = std::min(static_cast<std::size_t>(have) / frame_bytes, frames_a_read);
            if (frames == 0u) {
                std::this_thread::sleep_for(kPollWait);
                continue;
            }
            const int got = SDL_GetAudioStreamData(stream, floats.data(), static_cast<int>(frames * frame_bytes));
            if (got < 0) {
                status = LUMA_E_IO;
                break;
            }
            // Already at the mod's rate and channels: the converter only cuts blocks.
            converter.push(item, floats.data(), static_cast<std::size_t>(got) / frame_bytes, item.channels,
                           item.rate);
        }
    } while (false);
    return status;
}

// SDL's camera part, started on the main thread (SDL_InitSubSystem is the main thread's) during its event pumping.
// 0: not asked, 1: asked, 2: started, 3: refused.
std::atomic<int> g_camera_part{0};

// The cameras the system took away (galaxy/capture_removals.h): SDL keeps an unplugged camera that is open in its list,
// making blank frames, until it is closed; its removal comes as an event on the thread that pumps SDL's events.
galaxy::capture::RemovedDevices& g_removed_cameras = *new galaxy::capture::RemovedDevices;

bool SDLCALL watch_camera_removals(void*, SDL_Event* event) {
    if (event->type == SDL_EVENT_CAMERA_DEVICE_REMOVED) g_removed_cameras.mark(event->cdevice.which);
    return true;  // the watch only looks
}

void start_camera_part(void*) {
    const bool started = SDL_InitSubSystem(SDL_INIT_CAMERA);
    if (started) SDL_AddEventWatch(watch_camera_removals, nullptr);
    g_camera_part.store(started ? 2 : 3, std::memory_order_release);
}

// False when the camera part cannot start, or the item closed while it was waited for.
bool camera_part(const Item& item) {
    int expected = 0;
    if (g_camera_part.compare_exchange_strong(expected, 1, std::memory_order_acq_rel) &&
        !SDL_RunOnMainThread(start_camera_part, nullptr, false)) {
        g_camera_part.store(3, std::memory_order_release);
    }
    for (;;) {
        const int part = g_camera_part.load(std::memory_order_acquire);
        if (part >= 2) {
            return part == 2;
        }
        if (leave(item)) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

// Of the camera's own formats, the one nearest the size asked (by area, then shape), then the rate asked; with none
// asked, SDL's first (its best).
SDL_CameraSpec nearest_format(SDL_CameraID id, std::uint32_t width, std::uint32_t height, std::uint32_t fps) {
    SDL_CameraSpec chosen{};
    int count = 0;
    SDL_CameraSpec** formats = SDL_GetCameraSupportedFormats(id, &count);
    if (formats != nullptr && count > 0) {
        chosen = *formats[0];
        if ((width != 0u || fps != 0u) && formats[0]->width > 0 && formats[0]->height > 0) {
            auto miss = [&](const SDL_CameraSpec& s) {
                const double w = width != 0u ? static_cast<double>(width) : static_cast<double>(formats[0]->width);
                const double h = height != 0u ? static_cast<double>(height) : static_cast<double>(formats[0]->height);
                const double size = std::abs(static_cast<double>(s.width) * s.height - w * h) / (w * h) +
                                    std::abs(static_cast<double>(s.width) / s.height - w / h);
                const double rate = s.framerate_denominator > 0
                                        ? static_cast<double>(s.framerate_numerator) / s.framerate_denominator
                                        : 0.0;
                return std::make_pair(size, fps != 0u ? std::abs(rate - fps) : 0.0);
            };
            for (int i = 1; i < count; ++i) {
                if (formats[i]->width > 0 && formats[i]->height > 0 && miss(*formats[i]) < miss(chosen)) {
                    chosen = *formats[i];
                }
            }
        }
    }
    SDL_free(formats);
    return chosen;
}

// The camera's device, held by one thread at a time (capture_handover.h): a thread whose item was closed lets it go some
// milliseconds after the close, and an open in between would be refused (ABSENT on a machine with a camera). Made once and
// never destroyed, as g_lock.
galaxy::capture::DeviceHandover& g_camera_handover = *new galaxy::capture::DeviceHandover;
constexpr auto kHandoverWait = std::chrono::seconds(2);

bool camera_present(SDL_CameraID id) {
    int count = 0;
    SDL_CameraID* ids = SDL_GetCameras(&count);
    const bool present = ids != nullptr && std::find(ids, ids + count, id) != ids + count;
    SDL_free(ids);
    return present;
}

// The first camera until stop, at its own format nearest the one asked, converted by SDL to RGBA rows top first.
std::int32_t run_camera(Item& item) {
    std::int32_t status = LUMA_E_ABSENT;
    SDL_Camera* camera = nullptr;
    bool holds = false;  // in g_camera_handover, from the claim (or the open after its bound) to the let-go
    std::vector<std::uint8_t> picture;
    const AtEnd close([&] {
        if (camera != nullptr) {
            SDL_CloseCamera(camera);
        }
        if (holds) {
            g_camera_handover.let_go(&item);  // after the device is closed (or its open failed): the next open may have it
        }
    });
    do {
        if (!camera_part(item)) {
            break;
        }
        int count = 0;
        SDL_CameraID* ids = SDL_GetCameras(&count);
        const SDL_CameraID id = ids != nullptr && count > 0 ? ids[0] : 0;
        SDL_free(ids);
        if (id == 0) {
            break;
        }
        // A camera closed just before (the same mod's, opening it again at another size) lets the device go first; the claim
        // is made before the open, so a close during the open makes this thread the one the next open waits for.
        holds = g_camera_handover.claim(&item, item.stop, std::chrono::steady_clock::now() + kHandoverWait);
        if (!holds && leave(item)) {
            break;  // closed before or while it waited: no event follows a close
        }
        SDL_CameraSpec spec = nearest_format(id, item.width, item.height, item.fps);
        spec.format = SDL_PIXELFORMAT_RGBA32;  // bytes R, G, B, A in memory
        camera = SDL_OpenCamera(id, spec.width > 0 ? &spec : nullptr);
        if (camera == nullptr) {
            break;
        }
        if (!holds) {  // the bound passed with a closed holder still there, and the open worked all the same
            g_camera_handover.hold(&item, &item.stop);
            holds = true;
        }
        // The system may ask the player (PipeWire's camera portal): until then no frame comes.
        SDL_CameraPermissionState permission = SDL_CAMERA_PERMISSION_STATE_PENDING;
        while (!leave(item) &&
               (permission = SDL_GetCameraPermissionState(camera)) == SDL_CAMERA_PERMISSION_STATE_PENDING) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (permission != SDL_CAMERA_PERMISSION_STATE_APPROVED) {
            break;  // refused, or closed while asked: ABSENT (no event follows a close)
        }
        if (SDL_CameraSpec given{}; SDL_GetCameraFormat(camera, &given) && given.width > 0 && given.height > 0) {
            size_pictures(item, picture, static_cast<std::size_t>(given.width) * static_cast<std::size_t>(given.height) * 4u);
        }
        status = LUMA_OK;
        device_open(item);
        auto looked = std::chrono::steady_clock::now();
        while (!leave(item)) {
            // An unplugged camera gives blank frames until closed (SDL's zombie, still in its list while open): its removal
            // event is the end, looked for before each frame; its leaving the list too, once a second.
            if (g_removed_cameras.removed(id)) {
                status = LUMA_E_IO;
                break;
            }
            const auto now = std::chrono::steady_clock::now();
            if (now - looked >= std::chrono::seconds(1)) {
                looked = now;
                if (!camera_present(id)) {
                    status = LUMA_E_IO;
                    break;
                }
            }
            SDL_Surface* frame = SDL_AcquireCameraFrame(camera, nullptr);
            if (frame == nullptr) {
                std::this_thread::sleep_for(kPollWait);
                continue;
            }
            const auto width = static_cast<std::uint32_t>(frame->w);
            const auto height = static_cast<std::uint32_t>(frame->h);
            const std::size_t row = static_cast<std::size_t>(width) * 4u;
            if (frame->format == SDL_PIXELFORMAT_RGBA32 && width != 0u && height != 0u && frame->pixels != nullptr &&
                static_cast<std::size_t>(frame->pitch) >= row) {
                {
                    const AtEnd release([&] { SDL_ReleaseCameraFrame(camera, frame); });
                    picture.resize(row * height);  // another size only where the camera changed its own
                    for (std::uint32_t y = 0; y < height; ++y) {
                        std::memcpy(picture.data() + y * row,
                                    static_cast<const std::uint8_t*>(frame->pixels) + static_cast<std::size_t>(y) * frame->pitch,
                                    row);
                    }
                }
                for (std::size_t i = 3u; i < picture.size(); i += 4u) {
                    picture[i] = 255u;  // alpha opaque
                }
                give_picture(item, picture, width, height);
            } else {
                SDL_ReleaseCameraFrame(camera, frame);
            }
        }
    } while (false);
    return status;
}

constexpr bool kHasDevices = true;
#elif defined(NEBULA_CAPTURE_APPLE)

// Apple: AVFoundation (luma_capture_apple.mm) runs the device on this thread and calls back with what it heard or saw, on
// threads of the system's, which nothing thrown may reach: no memory there ends the run.
struct AppleRun {
    Item* item;
    Converter converter;
    std::vector<std::uint8_t> picture;
    bool opened = false;
    std::atomic<std::int32_t> failed{LUMA_OK};

    template <typename F>
    void given(F&& take) noexcept {
        if (failed.load(std::memory_order_acquire) != LUMA_OK) return;
        try {
            if (!opened) {
                opened = true;
                device_open(*item);
            }
            take();
        } catch (const std::bad_alloc&) {
            failed.store(LUMA_E_MEMORY, std::memory_order_release);
        } catch (...) {
            failed.store(LUMA_E_IO, std::memory_order_release);
        }
    }
    std::int32_t ended(std::int32_t status) const noexcept {
        const std::int32_t own = failed.load(std::memory_order_acquire);
        return own != LUMA_OK ? own : status;
    }
};

bool apple_stopped(void* user) {
    const auto* run = static_cast<const AppleRun*>(user);
    return leave(*run->item) || run->failed.load(std::memory_order_acquire) != LUMA_OK;
}

bool list_microphones(std::vector<ListedDevice>&) { return false; }
constexpr bool kListsMicrophones = false;

std::int32_t run_microphone(Item& item) {
    AppleRun run{&item};
    return run.ended(apple::run_microphone(
        item.rate, item.channels, apple_stopped,
        [](void* user, const float* samples, std::size_t frames) {
            auto* run = static_cast<AppleRun*>(user);
            // Already at the mod's rate and channels: the converter only cuts blocks.
            run->given([&] { run->converter.push(*run->item, samples, frames, run->item->channels, run->item->rate); });
        },
        &run));
}

std::int32_t run_camera(Item& item) {
    AppleRun run{&item};
    return run.ended(apple::run_camera(
        item.width, item.height, item.fps, apple_stopped,
        [](void* user, const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height) {
            auto* run = static_cast<AppleRun*>(user);
            run->given([&] {
                const std::size_t bytes = static_cast<std::size_t>(width) * height * 4u;
                if (run->picture.size() != bytes) size_pictures(*run->item, run->picture, bytes);
                std::memcpy(run->picture.data(), rgba, bytes);
                give_picture(*run->item, run->picture, width, height);
            });
        },
        &run));
}

constexpr bool kHasDevices = true;
#else
constexpr bool kHasDevices = false;
constexpr bool kListsMicrophones = false;
bool list_microphones(std::vector<ListedDevice>&) { return false; }
std::int32_t run_microphone(Item&) { return LUMA_E_ABSENT; }
std::int32_t run_camera(Item&) { return LUMA_E_ABSENT; }
#endif

// One run of an item's device: its answer, the device let go. Nothing thrown leaves it (that would end the game): no memory
// is LUMA_E_MEMORY, the mod's ENDED event (M-17).
std::int32_t run_device(Item& item) noexcept {
    std::int32_t status = LUMA_E_IO;
    try {
        status = g_test_device != nullptr ? g_test_device(TestDevice{&item}) : item.camera ? run_camera(item) : run_microphone(item);
    } catch (const std::bad_alloc&) {
        status = LUMA_E_MEMORY;
    } catch (...) {
        status = LUMA_E_IO;
    }
    const std::lock_guard<std::mutex> lock(g_lock);
    item.open = false;
    return status;
}

// An item's thread: its device, run again each time the window comes back, until the mod closes it or it ends by itself.
void device_thread(std::shared_ptr<Item> item) noexcept {
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(g_lock);
            g_shown.wait(lock, [&] { return item->stop.load(std::memory_order_acquire) || !g_hold_devices.load(std::memory_order_acquire); });
            if (item->stop.load(std::memory_order_acquire)) return;
        }
        const std::int32_t status = run_device(*item);
        // Let go before it was had (the system's question to the player puts the app behind it on a phone): asked again.
        if (status == LUMA_E_ABSENT && g_hold_devices.load(std::memory_order_acquire)) continue;
        if (status != LUMA_OK) {
            const std::lock_guard<std::mutex> lock(g_lock);
            end_locked(item.get(), status);
            return;
        }
    }
}

// ---- Deliveries (game thread) --------------------------------------------------------------------------------------

void deliver(LumaEventNode* node) {
    Item* const item = reinterpret_cast<Node*>(node)->item;
    const LumaServiceKernel* kernel = g_kernel.load(std::memory_order_acquire);
    const char* const service = item->camera ? LUMA_CAPTURE_CAMERA_NAME : LUMA_AUDIO_MICROPHONE_NAME;
    std::size_t waiting = 0;
    {
        const std::lock_guard<std::mutex> lock(g_lock);
        item->posted = false;
        if (item->closed) {
            reap_locked();
            return;
        }
        waiting = item->camera ? (item->fresh ? 1u : 0u) : item->ready_count;
        g_delivering = item;
    }
    std::int32_t ended = LUMA_OK;
    // One picture, or the blocks that waited as this began: the device's thread goes on filling and posts the node again
    // for what it adds, so a mod slower than its device never holds the frame.
    for (;; waiting -= waiting != 0u ? 1u : 0u) {
        LumaEvent event{};
        event.size = sizeof(event);
        event.handle = item->handle;
        LumaCaptureCameraFrame frame{};
        {
            const std::lock_guard<std::mutex> lock(g_lock);
            if (item->closed) {
                break;
            }
            if (item->camera && item->fresh && waiting != 0u) {
                item->fresh = false;
                item->shown.swap(item->ready);
                frame.size = sizeof(frame);
                frame.width = item->ready_width;
                frame.height = item->ready_height;
                frame.stride = item->ready_width * 4u;
                frame.time_ns = item->ready_time;
                frame.pixels = item->shown.data();
                event.kind = LUMA_CAPTURE_CAMERA_EVENT_FRAME;
                event.status = std::exchange(item->skipped, false) ? LUMA_E_BUSY : LUMA_OK;
                event.data = &frame;
                event.data_size = sizeof(frame);
            } else if (!item->camera && item->ready_count > 0u && waiting != 0u) {
                const std::size_t block = LUMA_AUDIO_MICROPHONE_BLOCK_FRAMES * item->channels;
                const float* from = item->blocks.data() + item->ready_first * block;
                std::copy(from, from + block, item->handing.begin());
                item->ready_first = (item->ready_first + 1u) % kBlocks;
                item->ready_count--;
                event.kind = LUMA_AUDIO_MICROPHONE_EVENT_SAMPLES;
                event.status = std::exchange(item->lost, false) ? LUMA_E_BUSY : LUMA_OK;
                event.data = item->handing.data();
                event.data_size = block * sizeof(float);
                event.value = LUMA_AUDIO_MICROPHONE_BLOCK_FRAMES;
                event.flags = item->rate;
            } else if (item->ended != LUMA_OK && !item->fresh && item->ready_count == 0u) {
                ended = item->ended;
                item->closed = true;  // its last event
                event.kind = item->camera ? static_cast<std::uint32_t>(LUMA_CAPTURE_CAMERA_EVENT_ENDED)
                                          : static_cast<std::uint32_t>(LUMA_AUDIO_MICROPHONE_EVENT_ENDED);
                event.status = ended;
            } else {
                break;
            }
        }
        if (kernel == nullptr || kernel->call(item->mod, service, item->fn, item->user, &event) != LUMA_OK ||
            ended != LUMA_OK) {
            break;
        }
    }
    const std::lock_guard<std::mutex> lock(g_lock);
    g_delivering = nullptr;
    reap_locked();
}

void drop(LumaEventNode* node) {
    Item* const item = reinterpret_cast<Node*>(node)->item;
    const std::lock_guard<std::mutex> lock(g_lock);
    item->posted = false;
    reap_locked();
}

// ---- The calls (game thread) ---------------------------------------------------------------------------------------

std::int32_t open_item(const LumaMod* mod, const char* where, bool camera, LumaEventFn fn, void* user,
                       LumaHandle* out, const std::shared_ptr<Item>& item) {
    {
        const std::lock_guard<std::mutex> lock(g_lock);
        for (const std::shared_ptr<Item>& other : g_items) {
            if (other->mod == mod && other->camera == camera && !other->closed) {
                report(mod, where, 104u, "1");  // Service.Limit
                return LUMA_E_LIMIT;
            }
        }
    }
    if (!kHasDevices) {
        return LUMA_E_ABSENT;
    }
    item->node.event.mod = mod;
    item->node.event.deliver = deliver;
    item->node.event.drop = drop;
    item->node.item = item.get();
    item->mod = mod;
    if (const char* id = mod_kernel()->mod_id(mod)) item->mod_id = id;
    item->fn = fn;
    item->user = user;
    item->camera = camera;
    try {
        const std::lock_guard<std::mutex> lock(g_lock);
        g_items.reserve(g_items.size() + 1u);
        std::thread(device_thread, item).detach();
        item->handle = g_next_handle.fetch_add(1, std::memory_order_relaxed);
        (void)luma_value_out(mod_kernel(), mod, out, item->handle);
        g_items.push_back(item);
    } catch (...) {
        item->stop.store(true, std::memory_order_release);
        return LUMA_E_MEMORY;
    }
    return LUMA_OK;
}

std::int32_t close_item(const LumaMod* mod, const char* where, bool camera, LumaHandle handle) {
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    const std::lock_guard<std::mutex> lock(g_lock);
    for (const std::shared_ptr<Item>& item : g_items) {
        if (item->mod == mod && item->handle == handle && item->camera == camera && !item->closed) {
            item->closed = true;
            item->stop.store(true, std::memory_order_release);
            g_shown.notify_all();
            reap_locked();
            return LUMA_OK;
        }
    }
    report(mod, where, 102u);  // Service.Handle
    return LUMA_E_HANDLE;
}

std::int32_t open_microphone(const LumaMod* mod, const char* where, std::string device,
                             const LumaAudioMicrophoneDesc* desc_given, LumaEventFn fn, void* user, LumaHandle* out) {
    // The mod's desc, function and out through the kernel (M-029).
    LumaAudioMicrophoneDesc desc_copy{};
    const LumaAudioMicrophoneDesc* const desc = &desc_copy;
    if (galaxy::mod_memory::sized(mod_kernel(), mod, desc_given, &desc_copy) != LUMA_OK) {
        return argument(mod, where, "desc");
    }
    if (desc->size < sizeof(LumaAudioMicrophoneDesc)) {
        return struct_size(mod, where, "LumaAudioMicrophoneDesc", desc->size, sizeof(LumaAudioMicrophoneDesc));
    }
    const std::uint32_t rate = desc->rate == 0u ? 48000u : desc->rate;
    if (rate < 8000u || rate > 192000u) {
        return argument(mod, where, "desc.rate");
    }
    if (desc->channels != 1u && desc->channels != 2u) {
        return argument(mod, where, "desc.channels");
    }
    if (!galaxy::mod_memory::code(mod_kernel(), mod, reinterpret_cast<const void*>(fn))) {
        return argument(mod, where, "fn");
    }
    if (luma_out_ready(mod_kernel(), mod, out) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    try {
        auto item = std::make_shared<Item>();
        item->device = std::move(device);
        item->rate = rate;
        item->channels = desc->channels;
        item->blocks.assign(kBlocks * LUMA_AUDIO_MICROPHONE_BLOCK_FRAMES * desc->channels, 0.0f);
        item->handing.assign(LUMA_AUDIO_MICROPHONE_BLOCK_FRAMES * desc->channels, 0.0f);
        return open_item(mod, where, false, fn, user, out, item);
    } catch (...) {
        return LUMA_E_MEMORY;
    }
}

std::int32_t microphone_open(const LumaMod* mod, const LumaAudioMicrophoneDesc* desc_given, LumaEventFn fn, void* user,
                             LumaHandle* out) noexcept {
    static constexpr const char* where = "audio.microphone.open";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    return open_microphone(mod, where, {}, desc_given, fn, user, out);
}

std::int32_t microphone_open_device(const LumaMod* mod, const char* id, const LumaAudioMicrophoneDesc* desc_given,
                                    LumaEventFn fn, void* user, LumaHandle* out) noexcept {
    static constexpr const char* where = "audio.microphone.open_device";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    try {
        std::string device;
        if (id != nullptr && galaxy::mod_memory::text(mod_kernel(), mod, id, sizeof(LumaAudioMicrophoneDevice::id) - 1u,
                                                      &device) != LUMA_OK) {
            return argument(mod, where, "id");
        }
        if (!device.empty() && !kListsMicrophones && g_test_device == nullptr) {
            return LUMA_E_ABSENT;
        }
        return open_microphone(mod, where, std::move(device), desc_given, fn, user, out);
    } catch (...) {
        return LUMA_E_MEMORY;
    }
}

std::int32_t microphone_devices(const LumaMod* mod, LumaAudioMicrophoneDevice* out, std::uint32_t capacity,
                                std::uint32_t* found) noexcept {
    static constexpr const char* where = "audio.microphone.devices";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    if (luma_out_ready(mod_kernel(), mod, found) != LUMA_OK) {
        return argument(mod, where, "found");
    }
    (void)luma_value_out(mod_kernel(), mod, found, std::uint32_t{0});
    if (out == nullptr && capacity > 0u) {
        return argument(mod, where, "out");
    }
    try {
        // Each entry's size through the kernel (M-029) before the system is asked.
        std::uint32_t sizes[LUMA_AUDIO_MICROPHONE_DEVICES_MOST] = {};
        const std::uint32_t room = std::min(capacity, LUMA_AUDIO_MICROPHONE_DEVICES_MOST);
        for (std::uint32_t i = 0; i < room; ++i) {
            if (luma_struct_size(mod_kernel(), mod, &out[i], &sizes[i]) != LUMA_OK) {
                return argument(mod, where, "out");
            }
            if (sizes[i] < sizeof(LumaAudioMicrophoneDevice)) {
                return struct_size(mod, where, "LumaAudioMicrophoneDevice", sizes[i], sizeof(LumaAudioMicrophoneDevice));
            }
        }
        std::vector<ListedDevice> list;
        if (g_test_list != nullptr) {
            list = *g_test_list;
        } else if (!list_microphones(list)) {
            return LUMA_E_ABSENT;
        }
        const auto count = static_cast<std::uint32_t>(std::min<std::size_t>(list.size(), LUMA_AUDIO_MICROPHONE_DEVICES_MOST));
        for (std::uint32_t i = 0; i < std::min(count, room); ++i) {
            LumaAudioMicrophoneDevice one{};
            one.size = sizeof(one);
            one.is_default = list[i].is_default ? 1u : 0u;
            one.kind = list[i].kind;
            // An id that does not fit would open nothing: left empty. A name is cut at a whole character.
            if (list[i].id.size() < sizeof(one.id)) list[i].id.copy(one.id, sizeof(one.id) - 1u);
            std::size_t cut = std::min(list[i].name.size(), sizeof(one.name) - 1u);
            while (cut > 0u && cut < list[i].name.size() && (static_cast<unsigned char>(list[i].name[cut]) & 0xC0u) == 0x80u) --cut;
            list[i].name.copy(one.name, cut);
            if (luma_struct_out(mod_kernel(), mod, &out[i], sizes[i], one) != LUMA_OK) {
                return argument(mod, where, "out");
            }
        }
        (void)luma_value_out(mod_kernel(), mod, found, count);
        return LUMA_OK;
    } catch (...) {
        return LUMA_E_MEMORY;
    }
}

std::int32_t microphone_close(const LumaMod* mod, LumaHandle microphone) noexcept {
    try {
        return close_item(mod, "audio.microphone.close", false, microphone);
    } catch (...) {
        return LUMA_E_MEMORY;
    }
}

std::int32_t camera_open(const LumaMod* mod, const LumaCaptureCameraDesc* desc_given, LumaEventFn fn, void* user,
                         LumaHandle* out) noexcept {
    static constexpr const char* where = "capture.camera.open";
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    // The mod's desc, function and out through the kernel (M-029).
    LumaCaptureCameraDesc desc_copy{};
    const LumaCaptureCameraDesc* const desc = &desc_copy;
    if (galaxy::mod_memory::sized(mod_kernel(), mod, desc_given, &desc_copy) != LUMA_OK) {
        return argument(mod, where, "desc");
    }
    if (desc->size < sizeof(LumaCaptureCameraDesc)) {
        return struct_size(mod, where, "LumaCaptureCameraDesc", desc->size, sizeof(LumaCaptureCameraDesc));
    }
    if (desc->width > LUMA_CAPTURE_CAMERA_WIDTH_MOST || desc->height > LUMA_CAPTURE_CAMERA_HEIGHT_MOST ||
        (desc->width == 0u) != (desc->height == 0u)) {
        return argument(mod, where, "desc.width");
    }
    if (desc->fps > LUMA_CAPTURE_CAMERA_FPS_MOST) {
        return argument(mod, where, "desc.fps");
    }
    if (!galaxy::mod_memory::code(mod_kernel(), mod, reinterpret_cast<const void*>(fn))) {
        return argument(mod, where, "fn");
    }
    if (luma_out_ready(mod_kernel(), mod, out) != LUMA_OK) {
        return argument(mod, where, "out");
    }
    try {
        auto item = std::make_shared<Item>();
        item->width = desc->width;
        item->height = desc->height;
        item->fps = desc->fps;
        return open_item(mod, where, true, fn, user, out, item);
    } catch (...) {
        return LUMA_E_MEMORY;
    }
}

std::int32_t camera_close(const LumaMod* mod, LumaHandle camera) noexcept {
    try {
        return close_item(mod, "capture.camera.close", true, camera);
    } catch (...) {
        return LUMA_E_MEMORY;
    }
}

// ---- The providers -------------------------------------------------------------------------------------------------

// After the mod's stop: its devices close (their threads end by themselves); nothing is posted for it from now on.
void mod_gone(void*, const LumaMod* mod) {
    const std::lock_guard<std::mutex> lock(g_lock);
    for (const std::shared_ptr<Item>& item : g_items) {
        if (item->mod == mod) {
            item->closed = true;
            item->stop.store(true, std::memory_order_release);
        }
    }
    g_shown.notify_all();
    reap_locked();
}

void mod_end(void*, const LumaMod*) {
    const std::lock_guard<std::mutex> lock(g_lock);
    reap_locked();
}

void registered(void*, const LumaServiceKernel* kernel) {
    g_kernel.store(kernel, std::memory_order_release);
}

const LumaAudioMicrophoneService kMicrophone = {
    {sizeof(LumaAudioMicrophoneService), LUMA_AUDIO_MICROPHONE_MAJOR, LUMA_AUDIO_MICROPHONE_MINOR},
    microphone_open,
    microphone_close,
    microphone_devices,
    microphone_open_device,
};
const LumaCaptureCameraService kCamera = {
    {sizeof(LumaCaptureCameraService), LUMA_CAPTURE_CAMERA_MAJOR, LUMA_CAPTURE_CAMERA_MINOR},
    camera_open,
    camera_close,
};

// Both report only the registry's rows (100-104); the permission is checked when the mod binds.
const LumaServiceProvider kMicrophoneProvider = {
    sizeof(LumaServiceProvider), LUMA_AUDIO_MICROPHONE_NAME, &kMicrophone.base, nullptr, nullptr, 0u, nullptr,
    nullptr, mod_gone, mod_end, registered,
};
const LumaServiceProvider kCameraProvider = {
    sizeof(LumaServiceProvider), LUMA_CAPTURE_CAMERA_NAME, &kCamera.base, nullptr, nullptr, 0u, nullptr,
    nullptr, mod_gone, mod_end, registered,
};
const LumaServiceProvider* const kProviders[] = {&kMicrophoneProvider, &kCameraProvider};

}  // namespace

std::span<const LumaServiceProvider* const> providers(void (*)(const char*)) noexcept {
    return kProviders;
}

std::vector<std::string> absent_permissions() {
    if (kHasDevices) return {};
    return {LUMA_AUDIO_MICROPHONE_NAME, LUMA_CAPTURE_CAMERA_NAME};
}

std::vector<DeviceInUse> devices_in_use() {
    std::vector<DeviceInUse> out;
    const std::lock_guard<std::mutex> lock(g_lock);
    for (const std::shared_ptr<Item>& item : g_items) {
        if (item->open && !item->closed) out.push_back({item->mod_id, item->camera});
    }
    return out;
}

void set_window_hidden(bool hidden, bool player_allows) noexcept {
    const std::lock_guard<std::mutex> lock(g_lock);
    g_hold_devices.store(hidden && !player_allows, std::memory_order_release);
    g_shown.notify_all();
}

bool TestDevice::leave() const noexcept { return luma_capture::leave(*static_cast<const Item*>(item)); }
void TestDevice::opened() const noexcept { device_open(*static_cast<Item*>(item)); }
void TestDevice::heard(const float* samples, std::size_t frames, std::uint32_t channels, std::uint32_t rate) const {
    Converter converter;
    converter.push(*static_cast<Item*>(item), samples, frames, channels, rate);
}

void set_test_device(std::int32_t (*run)(const TestDevice& device)) noexcept { g_test_device = run; }
void set_test_device_list(const std::vector<ListedDevice>* list) noexcept { g_test_list = list; }
const char* TestDevice::id() const noexcept { return static_cast<const Item*>(item)->device.c_str(); }

}  // namespace galaxy::luma_capture
