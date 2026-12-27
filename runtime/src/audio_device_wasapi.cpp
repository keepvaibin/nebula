#define _CRT_SECURE_NO_WARNINGS  // getenv
// Windows' sound output (audio_device.h): WASAPI shared mode, event driven, on one MMCSS thread that also runs the game's
// sound (the render callback). The default endpoint is followed; with none, the host's clock pulls the sound and the
// endpoint is tried again each second. The thread is the device's: its destructor stops and joins it.
// AU1: the system's open of an endpoint (a stuck Bluetooth or virtual driver) never holds the game. The device is
// handed back after kOpenWaitMs whether the first open has ended or not, and while any open takes longer than that the
// clock thread pulls the sound (PullClock) until it ends; the device thread renders again only once the clock thread
// has stopped. A device destroyed during an open that does not end within kOpenWaitMs leaves that thread to end by
// itself (it renders nothing more); the state they share lives until it does.
#include "galaxy/audio_device.h"
#include "galaxy/lost_streams.h"
#include "galaxy/windows_later.h"
#include "galaxy/audio_pacing.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "galaxy/windows_api.h"
#include "galaxy/windows_power.h"
#include <audioclient.h>
#include <audiopolicy.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <mutex>

namespace galaxy::host {
namespace {

using Microsoft::WRL::ComPtr;

// The buffer when the system offers no low-latency stream, or when the fill needs more periods than a low-latency
// stream's buffer holds (FillPolicy::wants_bigger_buffer): four 10 ms periods.
constexpr REFERENCE_TIME kBufferDuration = 400000;  // 40 ms
// No endpoint: the clock pulls this many times a second.
constexpr std::int64_t kClockStepsPerSecond = 200;
// AU1: how long an endpoint's open may take before the clock pulls the sound, and the device's start and stop wait.
constexpr DWORD kOpenWaitMs = 2000;
// Tests: the next gOpenDelayCount opens of an endpoint each take gOpenDelayMs longer (a stuck driver).
std::atomic<std::uint32_t> gOpenDelayMs{0u};
std::atomic<std::uint32_t> gOpenDelayCount{0u};
// Tests: every live device's change event, so a test can raise what the system raises when the default output changes (a
// controller's speaker that Windows makes the default, GH/89). Kept by each core from its making to its end.
std::mutex gChangeEventsLock;
std::vector<HANDLE> gChangeEvents;

[[nodiscard]] std::int64_t now_ns() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void set_mmcss() {
    using SetFn = HANDLE(WINAPI*)(LPCWSTR, LPDWORD);
    using PriorityFn = BOOL(WINAPI*)(HANDLE, int);
    HMODULE avrt = LoadLibraryW(L"avrt.dll");
    if (avrt == nullptr) {
        return;
    }
    const auto set = reinterpret_cast<SetFn>(GetProcAddress(avrt, "AvSetMmThreadCharacteristicsW"));
    const auto priority = reinterpret_cast<PriorityFn>(GetProcAddress(avrt, "AvSetMmThreadPriority"));
    if (set == nullptr) {
        return;
    }
    DWORD index = 0;
    HANDLE task = set(L"Pro Audio", &index);
    if (task != nullptr && priority != nullptr) {
        constexpr int kAvrtPriorityCritical = 2;
        priority(task, kAvrtPriorityCritical);
    }
}

// The endpoint the stream is open on, or being opened on (IMMDevice::GetId); empty: none.
struct OpenEndpoint {
    std::mutex lock;
    std::wstring id;

    void set(std::wstring now) {
        const std::lock_guard<std::mutex> hold(lock);
        id = std::move(now);
    }
    [[nodiscard]] bool is_another(LPCWSTR other) {
        const std::lock_guard<std::mutex> hold(lock);
        return !id.empty() && other != nullptr && id != other;
    }
};

// Default endpoint changes and a lost device set the event; what another device does (a microphone, a controller's headset
// jack, a monitor that sleeps) does not.
class EndpointWatch final : public IMMNotificationClient {
public:
    EndpointWatch(HANDLE changed, std::shared_ptr<OpenEndpoint> open) : changed_(changed), open_(std::move(open)) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --references_;
        if (left == 0u) {
            delete this;
        }
        return left;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (id == __uuidof(IUnknown) || id == __uuidof(IMMNotificationClient)) {
            *out = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && role == eConsole) {
            SetEvent(changed_);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR id, DWORD) override {
        if (!open_->is_another(id)) {
            SetEvent(changed_);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

private:
    std::atomic<ULONG> references_{1};
    HANDLE changed_;
    std::shared_ptr<OpenEndpoint> open_;
};

// The device's state, shared by the device and its threads: a device thread left in a stuck open keeps it (AU1).
class WasapiCore final : public std::enable_shared_from_this<WasapiCore> {
public:
    using Render = AudioDevice::Render;

    WasapiCore() {
        ready_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        changed_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        {
            std::lock_guard guard(gChangeEventsLock);
            gChangeEvents.push_back(changed_);
        }
        samples_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        out_of_open_ = CreateEventW(nullptr, TRUE, TRUE, nullptr);
        open_began_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }

    ~WasapiCore() {
        {
            std::lock_guard guard(gChangeEventsLock);
            std::erase(gChangeEvents, changed_);
        }
        for (const HANDLE handle : {ready_, changed_, samples_, stop_, out_of_open_, open_began_}) {
            CloseHandle(handle);
        }
    }

    WasapiCore(const WasapiCore&) = delete;
    WasapiCore& operator=(const WasapiCore&) = delete;

    // The threads start; returns when the first open has ended, or after kOpenWaitMs (the clock pulls meanwhile).
    void begin() {
        const std::shared_ptr<WasapiCore> self = shared_from_this();
        clock_thread_ = std::thread([self] { self->clock_main(); });
        thread_ = std::thread([self] { self->thread_main(); });
        if (WaitForSingleObject(ready_, kOpenWaitMs) != WAIT_OBJECT_0) {
            std::fprintf(stderr, "[audio] the sound device did not open in %lu ms: the sound runs on the clock until it does\n",
                         static_cast<unsigned long>(kOpenWaitMs));
        }
    }

    // The threads are told to stop (each leaves any wait at once) and joined; the device thread, when it is in an open
    // that does not end within kOpenWaitMs, is left to end by itself: it renders nothing more.
    void stop() {
        {
            std::lock_guard<std::mutex> lock(start_lock_);
            stopping_ = true;
        }
        SetEvent(stop_);
        start_wake_.notify_all();
        if (clock_thread_.joinable()) {
            clock_thread_.join();
        }
        if (!thread_.joinable()) {
            return;
        }
        if (WaitForSingleObject(out_of_open_, kOpenWaitMs) == WAIT_OBJECT_0) {
            thread_.join();
            return;
        }
        std::fprintf(stderr, "[audio] the sound device's open has not ended in %lu ms: its thread is left to end by itself\n",
                     static_cast<unsigned long>(kOpenWaitMs));
        thread_.detach();
        // What the host gave is let go here, not when the thread ends: it never calls it again (stopping_ is seen first).
        Render render;
        {
            std::lock_guard<std::mutex> lock(start_lock_);
            render.swap(render_);
            has_render_.store(false, std::memory_order_release);
        }
    }

    [[nodiscard]] std::uint32_t rate() const { return rate_.load(std::memory_order_relaxed); }

    [[nodiscard]] std::uint32_t queued_frames() const { return queued_.load(std::memory_order_relaxed); }

    [[nodiscard]] OutputReport report() const {
        OutputReport out;
        out.rate = rate_.load(std::memory_order_relaxed);
        out.channels = channels_.load(std::memory_order_relaxed);
        out.buffer_frames = buffer_report_.load(std::memory_order_relaxed);
        out.period_frames = period_report_.load(std::memory_order_relaxed);
        out.fill_frames = fill_report_.load(std::memory_order_relaxed);
        out.underruns = underruns_.load(std::memory_order_relaxed);
        out.changes = changes_.load(std::memory_order_acquire);
        out.opens = opens_.load(std::memory_order_relaxed);
        return out;
    }

    void start(Render render) {
        {
            std::lock_guard<std::mutex> lock(start_lock_);
            render_ = std::move(render);
            has_render_.store(render_ != nullptr, std::memory_order_release);
        }
        start_wake_.notify_all();
    }

    void set_paused(bool paused) { paused_.store(paused, std::memory_order_relaxed); }

    [[nodiscard]] std::span<const Speaker> speakers() const noexcept {
        return std::span<const Speaker>(speakers_.data(), speaker_count_);
    }

    [[nodiscard]] std::uint8_t reported() const noexcept { return reported_.load(std::memory_order_relaxed); }

    // The stream is opened again when what it would open changes: the device's whole mask, or the front pair.
    void set_all_speakers(bool on) {
        if (all_.exchange(on, std::memory_order_relaxed) != on &&
            (reported_.load(std::memory_order_relaxed) & ~galaxy::audio::kSpeakersFront) != 0u) {
            SetEvent(changed_);
        }
    }

private:
    // The 18 speaker positions a channel mask names (SPEAKER_FRONT_LEFT to SPEAKER_TOP_BACK_RIGHT); the reserved bits
    // and SPEAKER_ALL name no channel.
    static constexpr DWORD kNamedSpeakers = galaxy::audio::kNamedChannelMask;

    // The channels of a channel mask, in the order the device takes them: the mask's bit order, each named from its
    // bit (galaxy::audio::speakers_of_channel_mask, tested in speaker_law_tests.cpp). Never while the clock thread may pull
    // the sound (an open under way): a render reads them.
    void set_speakers(DWORD mask) {
        speaker_count_ = static_cast<std::uint32_t>(
            galaxy::audio::speakers_of_channel_mask(mask, std::span<Speaker>(speakers_.data(), speakers_.size())));
    }

    // The speakers a mask names, as kinds (the device's report).
    [[nodiscard]] static std::uint8_t kinds_of(DWORD mask) noexcept {
        std::array<Speaker, 18> named{};
        const std::size_t count = galaxy::audio::speakers_of_channel_mask(mask, std::span<Speaker>(named.data(), named.size()));
        return galaxy::audio::speaker_kinds(std::span<const Speaker>(named.data(), count));
    }

    bool activate(IMMDevice* device) {
        return SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                          reinterpret_cast<void**>(client_.ReleaseAndGetAddressOf())));
    }

    // The shortest period the audio engine offers for this format (IAudioClient3), where the system and driver have it. Only
    // the mix format's own rate and channels qualify; otherwise the plain stream.
    bool initialize_low_latency(IMMDevice* device, WAVEFORMATEX* format) {
        ComPtr<IAudioClient3> client;
        if (FAILED(device->Activate(__uuidof(IAudioClient3), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(client.GetAddressOf())))) {
            return false;
        }
        UINT32 standard = 0u, fundamental = 0u, least = 0u, most = 0u;
        if (FAILED(client->GetSharedModeEnginePeriod(format, &standard, &fundamental, &least, &most)) || least == 0u ||
            FAILED(client->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK, least, format, nullptr))) {
            return false;
        }
        client_ = client;
        return true;
    }

    bool initialize(IMMDevice* device, DWORD rate, DWORD mask, bool low_latency) {
        mask &= kNamedSpeakers;
        const WORD channels = static_cast<WORD>(std::popcount(mask));
        WAVEFORMATEXTENSIBLE format{};
        format.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        format.Format.nChannels = channels;
        format.Format.nSamplesPerSec = rate;
        format.Format.wBitsPerSample = 32;
        format.Format.nBlockAlign = static_cast<WORD>(channels * 4u);
        format.Format.nAvgBytesPerSec = rate * channels * 4u;
        format.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
        format.Samples.wValidBitsPerSample = 32;
        format.dwChannelMask = mask;
        format.SubFormat = GUID{0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};  // IEEE float
        if (low_latency && initialize_low_latency(device, &format.Format)) {
            opened_mask_ = mask;
            return true;
        }
        if (!activate(device)) {
            return false;
        }
        const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                            AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        if (FAILED(client_->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, kBufferDuration, 0, &format.Format, nullptr))) {
            return false;
        }
        opened_mask_ = mask;
        return true;
    }

    // An open of the default endpoint, bounded for the game (AU1): while it takes longer than kOpenWaitMs the clock
    // thread pulls the sound; it has stopped pulling when this returns. False, nothing opened, once the device stops.
    bool open_endpoint(IMMDeviceEnumerator* endpoints) {
        ResetEvent(out_of_open_);
        if (stopping()) {
            SetEvent(out_of_open_);
            return false;
        }
        SetEvent(open_began_);
        for (std::uint32_t left = gOpenDelayCount.load(); left != 0u;) {
            if (gOpenDelayCount.compare_exchange_weak(left, left - 1u)) {
                Sleep(gOpenDelayMs.load(std::memory_order_relaxed));
                break;
            }
        }
        const bool open = open_endpoint_now(endpoints);
        {
            // The clock thread's pull in progress ends before this thread renders: it pulls only under clock_render_,
            // and sees out_of_open_ set before its next one.
            SetEvent(out_of_open_);
            std::lock_guard<std::mutex> handover(clock_render_);
        }
        if (open) {
            set_speakers(opened_mask_);
            channels_.store(static_cast<std::uint32_t>(speaker_count_), std::memory_order_relaxed);
            publish_fill();
        }
        return open;
    }

    bool open_endpoint_now(IMMDeviceEnumerator* endpoints) {
        constexpr DWORD kStereo = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
        opened_mask_ = kStereo;
        ComPtr<IMMDevice> device;
        if (FAILED(endpoints->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || !activate(device.Get())) {
            return false;
        }
        // Another endpoint than the last (headphones for the speakers): the last one's fill floor and its need of the
        // larger buffer are its own, not this one's.
        std::wstring id;
        LPWSTR name = nullptr;
        if (SUCCEEDED(device->GetId(&name)) && name != nullptr) {
            id = name;
            CoTaskMemFree(name);
        }
        open_->set(id);
        if (id != endpoint_id_) {
            endpoint_id_ = id;
            larger_buffer_ = false;
            fill_.forget();
        }
        // The mix format is asked of a plain client; initialize() chooses the stream.
        WAVEFORMATEX* mix = nullptr;
        if (FAILED(client_->GetMixFormat(&mix)) || mix == nullptr) {
            return false;
        }
        // The device's report: the mix format's channel mask (a plain format of two channels or fewer is the front pair).
        const DWORD device_rate = mix->nSamplesPerSec;
        const DWORD rate = stream_rate(device_rate);
        const DWORD device_mask = mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE
                                      ? reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(mix)->dwChannelMask & kNamedSpeakers
                                      : kStereo;
        CoTaskMemFree(mix);
        const bool front = (device_mask & kStereo) == kStereo;
        reported_.store(front ? kinds_of(device_mask) : galaxy::audio::kSpeakersFront, std::memory_order_relaxed);
        // Every speaker when a placed layout asks for them; else the front pair, the rest silent.
        const DWORD mask = all_.load(std::memory_order_relaxed) && front && device_mask != kStereo ? device_mask : kStereo;
        // The low-latency stream takes the device's own rate only; the plain one converts.
        const bool low_latency = !larger_buffer_ && rate == device_rate;
        if (!initialize(device.Get(), rate, mask, low_latency)) {
            if (mask == kStereo || !activate(device.Get()) || !initialize(device.Get(), rate, kStereo, low_latency)) {
                return false;
            }
        }
        REFERENCE_TIME period = 0;
        if (FAILED(client_->GetBufferSize(&buffer_frames_)) || FAILED(client_->GetDevicePeriod(&period, nullptr)) ||
            FAILED(client_->SetEventHandle(samples_)) ||
            FAILED(client_->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(renderer_.ReleaseAndGetAddressOf())))) {
            return false;
        }
        std::uint32_t period_frames = static_cast<std::uint32_t>(period * rate / 10000000);
        ComPtr<IAudioClient3> client3;
        UINT32 engine_format_period = 0u;
        WAVEFORMATEX* current = nullptr;
        if (SUCCEEDED(client_.As(&client3)) && SUCCEEDED(client3->GetCurrentSharedModeEnginePeriod(&current, &engine_format_period)) &&
            engine_format_period != 0u) {
            period_frames = engine_format_period;
        }
        CoTaskMemFree(current);
        fill_.open(std::max(period_frames, 1u), buffer_frames_, rate);
        ramp_.set_rate(rate);
        rate_.store(rate, std::memory_order_relaxed);
        buffer_report_.store(buffer_frames_, std::memory_order_relaxed);
        period_report_.store(std::max(period_frames, 1u), std::memory_order_relaxed);
        opens_.fetch_add(1u, std::memory_order_relaxed);
        return true;
    }

    // The fill and its under-runs for report(); the log says them from the host's own report, never this thread.
    void publish_fill() {
        fill_report_.store(fill_.fill(), std::memory_order_relaxed);
        underruns_.store(fill_.underruns(), std::memory_order_relaxed);
        changes_.fetch_add(1u, std::memory_order_release);
    }

    [[nodiscard]] bool stopping() const { return WaitForSingleObject(stop_, 0) == WAIT_OBJECT_0; }

    void close_endpoint() {
        if (client_ != nullptr) {
            client_->Stop();
        }
        renderer_.Reset();
        client_.Reset();
        open_->set({});
        set_speakers(SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT);
    }

    // The fill needs more periods than this stream's buffer holds: the endpoint is opened again with the larger buffer
    // (once; a larger buffer that still holds too few is kept, at its most).
    [[nodiscard]] bool needs_larger_buffer() {
        if (larger_buffer_ || !fill_.wants_bigger_buffer()) {
            return false;
        }
        larger_buffer_ = true;
        return true;
    }

    // Until the endpoint fails, the default changes, the fill outgrows the buffer or the device stops; the fill never
    // blocks on the device: only the render callback's own locks can hold this thread. The sound rises from silence at
    // the start, after an under-run and when a pause ends, and falls to silence when a pause begins (GainRamp): one
    // more wake's sound is made for the fall, so the mixer moves on by that wake (a few milliseconds) into the pause.
    void play() {
        const std::uint32_t first_frames = fill_.fill();
        const auto channels = static_cast<std::uint32_t>(speaker_count_);
        std::vector<float> first(static_cast<std::size_t>(first_frames) * channels);
        ramp_.from_silence();
        bool paused = paused_.load(std::memory_order_relaxed);
        if (paused) {
            ramp_.toward(false);
        } else {
            render_(first.data(), first_frames, rate_.load(std::memory_order_relaxed));
            ramp_.apply(first.data(), first_frames, channels);
        }
        BYTE* data = nullptr;
        if (FAILED(renderer_->GetBuffer(first_frames, &data))) {
            return;
        }
        std::memcpy(data, first.data(), first.size() * sizeof(float));
        if (FAILED(renderer_->ReleaseBuffer(first_frames, paused ? AUDCLNT_BUFFERFLAGS_SILENT : 0)) || FAILED(client_->Start())) {
            return;
        }
        fill_.started(now_ns());
        const HANDLE waits[3] = {samples_, changed_, stop_};
        for (;;) {
            const DWORD woke = WaitForMultipleObjects(3, waits, FALSE, 500);
            if (woke == WAIT_OBJECT_0 + 1u || woke == WAIT_OBJECT_0 + 2u) {
                return;
            }
            UINT32 padding = 0;
            if (FAILED(client_->GetCurrentPadding(&padding))) {
                return;
            }
            // A late wake or an empty device: this machine cannot keep to the fill, so more of it (FillPolicy).
            const std::int64_t wake = now_ns();
            if (fill_.wake(wake, padding) != FillPolicy::Change::None || padding == 0u) {
                publish_fill();
            }
            if (padding == 0u && !paused) {
                ramp_.from_silence();  // the device ran dry: what comes next starts after a gap
            }
            if (needs_larger_buffer()) {
                return;
            }
            const std::uint32_t fill = fill_.fill();
            if (padding >= fill) {
                continue;
            }
            queued_.store(padding, std::memory_order_relaxed);
            const UINT32 frames = fill - padding;
            if (FAILED(renderer_->GetBuffer(frames, &data))) {
                return;
            }
            // Paused: once the sound has fallen to nothing the device plays silence, and the mixer, the game's sound and a
            // movie's place stand still.
            const bool now_paused = paused_.load(std::memory_order_relaxed);
            if (now_paused != paused) {
                paused = now_paused;
                if (paused) {
                    ramp_.toward(false);
                } else {
                    ramp_.from_silence();
                }
            }
            if (paused && ramp_.silent()) {
                if (FAILED(renderer_->ReleaseBuffer(frames, AUDCLNT_BUFFERFLAGS_SILENT))) {
                    return;
                }
                continue;
            }
            render_(reinterpret_cast<float*>(data), frames, rate_.load(std::memory_order_relaxed));
            ramp_.apply(reinterpret_cast<float*>(data), frames, channels);
            if (FAILED(renderer_->ReleaseBuffer(frames, 0))) {
                return;
            }
            if (fill_.rendered(wake, now_ns()) != FillPolicy::Change::None) {
                publish_fill();
            }
            if (needs_larger_buffer()) {
                return;
            }
        }
    }

    // No endpoint: the host's clock pulls the sound (PullClock: the rate's frames each second, whatever the waits'
    // grain), and after a second the default endpoint is tried again; the stop ends it at once, and a change unless the
    // endpoint was opened too often already (`hurried`).
    void wait_for_endpoint(bool hurried) {
        const std::uint32_t rate = rate_.load(std::memory_order_relaxed);
        clock_out_.resize(static_cast<std::size_t>(PullClock::most_frames(rate)) * 2u);
        const HANDLE waits[2] = {stop_, changed_};
        PullClock clock;
        const std::int64_t began = now_ns();
        clock.start(began, rate);
        std::int64_t next = began;
        while (next - began < PullClock::kSecondNs) {
            next += PullClock::kSecondNs / kClockStepsPerSecond;
            const std::int64_t wait_ns = next - now_ns();
            const DWORD wait_ms = wait_ns > 0 ? static_cast<DWORD>((wait_ns + 999'999) / 1'000'000) : 0u;
            if (WaitForMultipleObjects(hurried ? 1u : 2u, waits, FALSE, wait_ms) != WAIT_TIMEOUT) {
                return;
            }
            const std::uint32_t frames = clock.take(now_ns());
            if (frames != 0u && !paused_.load(std::memory_order_relaxed)) {
                render_(clock_out_.data(), frames, rate);
            }
        }
    }

    // AU1: an open that has taken kOpenWaitMs: the clock pulls the sound at the last rate until it ends (or the device
    // stops). Each pull under clock_render_, after checking the open has not ended.
    void clock_main() {
        (void)::galaxy::host::set_thread_stack_guarantee();  // ST4: room left for a stack overflow's report
        ::galaxy::win::set_thread_description(GetCurrentThread(), L"Nebula Host Audio Clock");
        const HANDLE began[2] = {open_began_, stop_};
        const HANDLE ended[2] = {out_of_open_, stop_};
        std::vector<float> out;
        for (;;) {
            if (WaitForMultipleObjects(2, began, FALSE, INFINITE) != WAIT_OBJECT_0) {
                return;
            }
            const DWORD first = WaitForMultipleObjects(2, ended, FALSE, kOpenWaitMs);
            if (first == WAIT_OBJECT_0) {
                continue;  // the open ended in time
            }
            if (first != WAIT_TIMEOUT) {
                return;
            }
            const std::uint32_t rate = rate_.load(std::memory_order_relaxed);
            out.resize(static_cast<std::size_t>(PullClock::most_frames(rate)) * 2u);
            PullClock clock;
            std::int64_t next = now_ns();
            clock.start(next, rate);
            bool told = false;
            for (;;) {
                next += PullClock::kSecondNs / kClockStepsPerSecond;
                const std::int64_t wait_ns = next - now_ns();
                const DWORD wait_ms = wait_ns > 0 ? static_cast<DWORD>((wait_ns + 999'999) / 1'000'000) : 0u;
                const DWORD woke = WaitForMultipleObjects(2, ended, FALSE, wait_ms);
                if (woke == WAIT_OBJECT_0 + 1u) {
                    return;
                }
                if (woke == WAIT_OBJECT_0) {
                    break;
                }
                std::lock_guard<std::mutex> lock(clock_render_);
                if (WaitForSingleObject(out_of_open_, 0) == WAIT_OBJECT_0) {
                    break;
                }
                const std::uint32_t frames = clock.take(now_ns());
                if (frames != 0u && !paused_.load(std::memory_order_relaxed) && has_render_.load(std::memory_order_acquire)) {
                    if (!told) {
                        std::fprintf(stderr, "[audio] an open of the sound device has taken %lu ms: the clock pulls the sound\n",
                                     static_cast<unsigned long>(kOpenWaitMs));
                        told = true;
                    }
                    render_(out.data(), frames, rate);
                }
            }
        }
    }

    void thread_main() {
        set_audio_thread_name();
        const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        set_mmcss();
        // The game's sound is mixed and ticked here: it keeps full speed when the process asks for efficiency (EcoQoS,
        // the window behind another or idle), so its clocks do not run late.
        galaxy::host::set_current_thread_efficiency(false);
        ComPtr<IMMDeviceEnumerator> endpoints;
        CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&endpoints));
        ComPtr<EndpointWatch> watch;
        if (endpoints != nullptr) {
            watch.Attach(new EndpointWatch(changed_, open_));
            if (FAILED(endpoints->RegisterEndpointNotificationCallback(watch.Get()))) {
                watch.Reset();
            }
        }
        bool open = endpoints != nullptr && open_endpoint(endpoints.Get());
        SetEvent(ready_);
        bool started = false;
        {
            std::unique_lock<std::mutex> lock(start_lock_);
            start_wake_.wait(lock, [this] { return render_ != nullptr || stopping_; });
            started = !stopping_;
        }
        while (started && !stopping()) {
            if (open) {
                play();
                close_endpoint();
                // A stream that fails as it starts, or a default that changes to and fro, for ever: the clock pulls for a second.
                if (!stopping() && pace_.hurried(now_ns() / 1'000'000)) {
                    wait_for_endpoint(true);
                }
            } else {
                wait_for_endpoint(pace_.hurried(now_ns() / 1'000'000));
            }
            if (stopping()) {
                break;
            }
            pace_.opened(now_ns() / 1'000'000);
            open = endpoints != nullptr && open_endpoint(endpoints.Get());
            if (!open) {
                close_endpoint();
            }
        }
        close_endpoint();
        if (watch != nullptr) {
            endpoints->UnregisterEndpointNotificationCallback(watch.Get());
        }
        watch.Reset();
        endpoints.Reset();
        if (com) {
            CoUninitialize();
        }
    }

    HANDLE ready_{};
    HANDLE changed_{};
    HANDLE samples_{};
    HANDLE stop_{};
    HANDLE out_of_open_{};  // manual: set while no open is running
    HANDLE open_began_{};   // auto: an open began
    std::thread thread_;
    std::thread clock_thread_;
    std::mutex clock_render_;  // held by the clock thread through each pull
    std::mutex start_lock_;
    std::condition_variable start_wake_;
    bool stopping_ = false;  // under start_lock_
    Render render_;
    std::atomic<bool> has_render_{false};
    FillPolicy fill_;
    OpenPace pace_;
    GainRamp ramp_;
    std::wstring endpoint_id_;      // the endpoint last opened (IMMDevice::GetId)
    std::shared_ptr<OpenEndpoint> open_ = std::make_shared<OpenEndpoint>();
    DWORD opened_mask_{SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT};  // the stream's channels, named once its open has ended
    bool larger_buffer_ = false;    // that endpoint's fill outgrew a low-latency buffer: kBufferDuration from now on
    std::vector<float> clock_out_;
    std::atomic<std::uint32_t> channels_{2u};
    std::atomic<std::uint32_t> buffer_report_{0u};
    std::atomic<std::uint32_t> period_report_{0u};
    std::atomic<std::uint32_t> fill_report_{0u};
    std::atomic<std::uint64_t> underruns_{0u};
    std::atomic<std::uint64_t> changes_{0u};
    std::atomic<std::uint64_t> opens_{0u};
    std::atomic<std::uint32_t> queued_{0u};
    std::atomic<bool> paused_{false};
    std::atomic<bool> all_{false};
    std::atomic<std::uint8_t> reported_{galaxy::audio::kSpeakersFront};
    std::atomic<std::uint32_t> rate_{48000u};
    std::array<Speaker, 18> speakers_{Speaker::Left, Speaker::Right};
    std::uint32_t speaker_count_{2u};
    ComPtr<IAudioClient> client_;
    ComPtr<IAudioRenderClient> renderer_;
    UINT32 buffer_frames_{};
};

class WasapiDevice final : public AudioDevice {
public:
    WasapiDevice() : core_(std::make_shared<WasapiCore>()) { core_->begin(); }
    ~WasapiDevice() override { core_->stop(); }

    WasapiDevice(const WasapiDevice&) = delete;
    WasapiDevice& operator=(const WasapiDevice&) = delete;

    [[nodiscard]] std::uint32_t rate() const override { return core_->rate(); }
    void start(Render render) override { core_->start(std::move(render)); }
    void set_paused(bool paused) override { core_->set_paused(paused); }
    [[nodiscard]] std::span<const Speaker> speakers() const noexcept override { return core_->speakers(); }
    [[nodiscard]] std::uint8_t reported() const noexcept override { return core_->reported(); }
    void set_all_speakers(bool on) override { core_->set_all_speakers(on); }
    [[nodiscard]] std::uint32_t queued_frames() const override { return core_->queued_frames(); }
    [[nodiscard]] OutputReport report() const override { return core_->report(); }

private:
    std::shared_ptr<WasapiCore> core_;
};

}  // namespace

std::unique_ptr<AudioDevice> open_audio_device() {
    return std::make_unique<WasapiDevice>();
}

namespace detail {
void set_audio_open_delay_for_tests(std::uint32_t milliseconds, std::uint32_t opens) {
    gOpenDelayMs.store(milliseconds, std::memory_order_relaxed);
    gOpenDelayCount.store(opens);
}
void raise_audio_device_change_for_tests() {
    std::lock_guard guard(gChangeEventsLock);
    for (const HANDLE changed : gChangeEvents) {
        SetEvent(changed);
    }
}
}  // namespace detail

void set_audio_thread_name() {
    (void)::galaxy::host::set_thread_stack_guarantee();  // ST4: room left for a stack overflow's report
    ::galaxy::win::set_thread_description(GetCurrentThread(), L"Nebula Host Audio");
}

}  // namespace galaxy::host
