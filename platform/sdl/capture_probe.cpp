// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// nebula_capture_probe: luma_capture.cpp's Linux backend (SDL3's recording and camera, NEBULA_CAPTURE_SDL) against the machine's
// own microphone and camera, as the SDL host runs it: SDL started on the main thread, which pumps its events (the camera's part
// is started there by SDL_RunOnMainThread), the services' calls and deliveries on a game thread of their own, through a kernel
// that stands in for the game module's (luma_service_provider.h). No game files, no renderer. Built by hand on a Linux machine
// with a microphone and a camera (platform/sdl/CMakeLists.txt, target nebula_capture_probe, not part of `all`):
//
//   nebula_capture_probe [--seconds S] [--repeat N] [--busy-main MS] [--close-while-waiting] [--window] mic|camera|all
//
//   mic       the default recording device at 48 kHz mono, 48 kHz stereo and 44.1 kHz mono, S seconds each
//   camera    the first camera at 640 x 480 (and at its own size), S seconds each
//   all       both
//   --repeat N              each device opened and closed N more times (a second each), the threads counted after
//   --busy-main MS          the main thread pumps no events for the first MS milliseconds (a host still loading)
//   --close-while-waiting   a camera closed while its part waits for the main thread: its thread must end by itself
//   --reopen-gap MS         the game frames between a close and the next open (default 100; 0: the next frame)
//   --trace                 each camera event's moment, and SDL's camera removals
//   --window                a window of 320 x 240 is open while it runs (SDL's video on Wayland or X11, as the host's)
//
// SDL's own drivers are chosen as usual (SDL_AUDIO_DRIVER, SDL_CAMERA_DRIVER, SDL_VIDEODRIVER). Each line it prints is one
// measure; the last says PASS or FAIL. Exit 0: every device either gave what it should or ended with LUMA_E_ABSENT where none
// is (an ABSENT is reported, never counted as a pass of the device itself).
#include "galaxy/luma_capture_service.h"

#include <luma_capture.h>
#include <luma_service_provider.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <dirent.h>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

// ---- The kernel the providers are given ------------------------------------------------------------------------------

struct ProbeMod {};  // the one mod; its address is the LumaMod*
ProbeMod g_mod_storage;
const LumaMod* const g_mod = reinterpret_cast<const LumaMod*>(&g_mod_storage);

std::thread::id g_game_thread;
std::mutex g_queue_lock;
std::deque<LumaEventNode*> g_queue;
std::atomic<int> g_reports{0};

const char* mod_id(const LumaMod* mod) { return mod == g_mod ? "capture-probe" : nullptr; }
int32_t mod_order(const LumaMod* mod) { return mod == g_mod ? 0 : -1; }
int32_t granted(const LumaMod* mod, const char*) { return mod == g_mod ? 1 : 0; }
int32_t mod_live(const LumaMod* mod) { return mod == g_mod ? 1 : 0; }
int32_t game_thread() { return std::this_thread::get_id() == g_game_thread ? 1 : 0; }
void report(const LumaMod*, const char* where, uint32_t code, const char* const* args, uint32_t count) {
    g_reports.fetch_add(1);
    std::printf("report %s %u%s%s\n", where, code, count > 0 && args[0] != nullptr ? " " : "",
                count > 0 && args[0] != nullptr ? args[0] : "");
}
int32_t post(LumaEventNode* node) {
    if (node == nullptr || node->mod == nullptr || node->deliver == nullptr) return LUMA_E_ARGUMENT;
    const std::lock_guard<std::mutex> lock(g_queue_lock);
    if (node->state == 0u) {
        node->state = 1u;
        g_queue.push_back(node);
    }
    return LUMA_OK;
}
int32_t call(const LumaMod*, const char*, LumaEventFn fn, void* user, const LumaEvent* event) {
    if (std::this_thread::get_id() != g_game_thread) {
        std::printf("FAULT: an event was given off the game thread\n");
        std::fflush(stdout);
        std::abort();
    }
    fn(user, event);
    return LUMA_OK;
}
void* alloc(const LumaMod*, uint64_t size, uint64_t) { return std::malloc(static_cast<std::size_t>(size)); }
void release(const LumaMod*, void* p) { std::free(p); }
void unknown_mod(const char* where) { std::printf("unknown mod at %s\n", where); }
int32_t call_words(const LumaMod*, const char*, uint32_t, const void*, uintptr_t, uintptr_t) { return LUMA_E_ARGUMENT; }
int32_t copy(const LumaMod*, void* dest, const void* source, uint64_t size) {
    if (size == 0) return LUMA_OK;
    if (dest == nullptr || source == nullptr) return LUMA_E_ARGUMENT;
    std::memcpy(dest, source, static_cast<std::size_t>(size));
    return LUMA_OK;
}
int32_t copy_text(const LumaMod*, const char* text, char* out, uint64_t cap, uint64_t* length) {
    if (text == nullptr || cap == 0) return LUMA_E_ARGUMENT;
    const std::size_t n = std::strlen(text);
    const std::size_t taken = std::min<std::size_t>(n, static_cast<std::size_t>(cap - 1));
    std::memcpy(out, text, taken);
    out[taken] = '\0';
    if (length != nullptr) *length = taken;
    return taken == n ? LUMA_OK : LUMA_E_TOO_LARGE;
}
int32_t mod_code(const LumaMod* mod, const void* fn) { return mod == g_mod && fn != nullptr ? 1 : 0; }

const LumaServiceKernel kKernel = {
    sizeof(LumaServiceKernel), mod_id, mod_order, granted, mod_live, game_thread, report, post, call, alloc, release,
    unknown_mod, call_words, copy, copy, copy_text, mod_code,
};

// The game thread: runs `work` (opens and closes) while delivering the queue every 16 ms, as frames do.
void deliver_queue() {
    std::deque<LumaEventNode*> now;
    {
        const std::lock_guard<std::mutex> lock(g_queue_lock);
        now.swap(g_queue);
        for (LumaEventNode* node : now) node->state = 0u;
    }
    for (LumaEventNode* node : now) node->deliver(node);
}

void frames_for(std::chrono::milliseconds span) {
    const auto end = Clock::now() + span;
    while (Clock::now() < end) {
        deliver_queue();
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
}

int thread_count() {
    int n = 0;
    if (DIR* dir = opendir("/proc/self/task")) {
        while (const dirent* entry = readdir(dir)) {
            if (entry->d_name[0] != '.') ++n;
        }
        closedir(dir);
    }
    return n;
}

const LumaAudioMicrophoneService* g_mic = nullptr;
const LumaCaptureCameraService* g_camera = nullptr;
bool g_ok = true;
int g_absent = 0;
int g_reopen_gap_ms = 100;  // --reopen-gap: the game frames between a close and the next open

void fail(const char* what) {
    g_ok = false;
    std::printf("FAIL: %s\n", what);
}

// ---- The microphone ------------------------------------------------------------------------------------------------

struct MicSeen {
    LumaHandle handle = 0;
    int blocks = 0, shape_bad = 0, busy = 0, non_finite = 0, ended = 0;
    int32_t ended_status = LUMA_OK;
    double peak = 0.0, sum_squares = 0.0;
    std::uint64_t samples = 0;
    std::uint32_t rate = 0, channels = 0;
    Clock::time_point opened{}, first{};
};

void on_mic(void* user, const LumaEvent* event) {
    auto* seen = static_cast<MicSeen*>(user);
    if (event->handle != seen->handle) return;
    if (event->kind == LUMA_AUDIO_MICROPHONE_EVENT_SAMPLES) {
        if (seen->blocks++ == 0) seen->first = Clock::now();
        if (event->status == LUMA_E_BUSY) seen->busy++;
        const std::size_t count = LUMA_AUDIO_MICROPHONE_BLOCK_FRAMES * seen->channels;
        if (event->value != LUMA_AUDIO_MICROPHONE_BLOCK_FRAMES || event->flags != seen->rate ||
            event->data_size != count * sizeof(float) || event->data == nullptr) {
            seen->shape_bad++;
            return;
        }
        const auto* pcm = static_cast<const float*>(event->data);
        for (std::size_t i = 0; i < count; ++i) {
            if (!std::isfinite(pcm[i])) {
                seen->non_finite++;
                continue;
            }
            seen->peak = std::max(seen->peak, static_cast<double>(std::fabs(pcm[i])));
            seen->sum_squares += static_cast<double>(pcm[i]) * pcm[i];
            seen->samples++;
        }
    } else if (event->kind == LUMA_AUDIO_MICROPHONE_EVENT_ENDED) {
        seen->ended++;
        seen->ended_status = event->status;
    }
}

void mic_run(std::uint32_t rate, std::uint32_t channels, int seconds) {
    MicSeen seen;
    seen.rate = rate;
    seen.channels = channels;
    LumaAudioMicrophoneDesc desc = {sizeof(desc), rate, channels, 0u};
    seen.opened = Clock::now();
    const int32_t status = g_mic->open(g_mod, &desc, on_mic, &seen, &seen.handle);
    if (status != LUMA_OK) {
        std::printf("mic %u Hz %u ch: open %d\n", rate, channels, status);
        fail("the microphone's open");
        return;
    }
    frames_for(std::chrono::seconds(seconds));
    const int32_t closed = g_mic->close(g_mod, seen.handle);
    frames_for(std::chrono::milliseconds(g_reopen_gap_ms));  // nothing may come after the close
    const double expected = static_cast<double>(rate) * seconds / LUMA_AUDIO_MICROPHONE_BLOCK_FRAMES;
    const double rms = seen.samples != 0 ? std::sqrt(seen.sum_squares / static_cast<double>(seen.samples)) : 0.0;
    const double latency = seen.blocks != 0 ? std::chrono::duration<double, std::milli>(seen.first - seen.opened).count() : -1.0;
    std::printf("mic %u Hz %u ch: blocks=%d (%.0f expected in %d s) first_block_ms=%.1f shape_bad=%d busy=%d non_finite=%d "
                "peak=%.5f rms=%.6f ended=%d status=%d close=%d\n",
                rate, channels, seen.blocks, expected, seconds, latency, seen.shape_bad, seen.busy, seen.non_finite, seen.peak, rms,
                seen.ended, seen.ended_status, closed);
    if (seen.ended != 0 && seen.ended_status == LUMA_E_ABSENT && seen.blocks == 0) {
        g_absent++;
        std::printf("mic %u Hz %u ch: ABSENT (no recording device, or the system refused it)\n", rate, channels);
        return;
    }
    if (closed != LUMA_OK) fail("the microphone's close");
    if (seen.blocks < expected * 0.8 || seen.blocks > expected * 1.2 + 4) fail("the microphone's blocks are not its rate's");
    if (seen.shape_bad != 0) fail("a block of the wrong shape");
    if (seen.non_finite != 0) fail("a sample that is NaN or infinite");
    if (seen.ended != 0) fail("the microphone ended by itself");
    if (seen.peak <= 0.0) fail("the microphone gave only zeros (muted, or no signal)");
    if (seen.peak > 1.5) fail("samples far past full scale");
}

// ---- The camera ----------------------------------------------------------------------------------------------------

struct CameraSeen {
    LumaHandle handle = 0;
    int frames = 0, shape_bad = 0, busy = 0, ended = 0, blank = 0;
    int32_t ended_status = LUMA_OK;
    std::uint32_t width = 0, height = 0;
    double spread = 0.0;  // the luma's standard deviation of the last frame
    double mean = 0.0;
    Clock::time_point opened{}, first{};
    std::uint64_t last_time = 0;
    int time_backwards = 0;
};

bool g_trace = false;  // --trace: each event's moment
Clock::time_point g_start = Clock::now();
double since_start_ms() { return std::chrono::duration<double, std::milli>(Clock::now() - g_start).count(); }

void on_camera(void* user, const LumaEvent* event) {
    auto* seen = static_cast<CameraSeen*>(user);
    if (event->handle != seen->handle) return;
    if (g_trace) std::printf("%9.1f ms: camera event %u status %d\n", since_start_ms(), event->kind, event->status);
    if (event->kind == LUMA_CAPTURE_CAMERA_EVENT_FRAME) {
        if (seen->frames++ == 0) seen->first = Clock::now();
        if (event->status == LUMA_E_BUSY) seen->busy++;
        const auto* frame = static_cast<const LumaCaptureCameraFrame*>(event->data);
        if (frame == nullptr || event->data_size != sizeof(LumaCaptureCameraFrame) || frame->size != sizeof(*frame) ||
            frame->width == 0 || frame->height == 0 || frame->stride != frame->width * 4u || frame->pixels == nullptr) {
            seen->shape_bad++;
            return;
        }
        if (frame->time_ns < seen->last_time) seen->time_backwards++;
        seen->last_time = frame->time_ns;
        seen->width = frame->width;
        seen->height = frame->height;
        double sum = 0.0, squares = 0.0;
        std::size_t n = 0;
        bool alpha_bad = false;
        for (std::uint32_t y = 0; y < frame->height; y += 4) {
            const std::uint8_t* row = frame->pixels + static_cast<std::size_t>(y) * frame->stride;
            for (std::uint32_t x = 0; x < frame->width; x += 4) {
                const std::uint8_t* p = row + x * 4u;
                const double luma = 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
                sum += luma;
                squares += luma * luma;
                alpha_bad |= p[3] != 255u;
                ++n;
            }
        }
        seen->mean = sum / static_cast<double>(n);
        seen->spread = std::sqrt(std::max(0.0, squares / static_cast<double>(n) - seen->mean * seen->mean));
        if (seen->spread < 1.0 || alpha_bad) seen->blank++;
    } else if (event->kind == LUMA_CAPTURE_CAMERA_EVENT_ENDED) {
        seen->ended++;
        seen->ended_status = event->status;
    }
}

void camera_run(std::uint32_t width, std::uint32_t height, std::uint32_t fps, int seconds, bool expect_frames = true) {
    CameraSeen seen;
    LumaCaptureCameraDesc desc = {sizeof(desc), width, height, fps};
    seen.opened = Clock::now();
    const int32_t status = g_camera->open(g_mod, &desc, on_camera, &seen, &seen.handle);
    if (status != LUMA_OK) {
        std::printf("camera %ux%u@%u: open %d\n", width, height, fps, status);
        fail("the camera's open");
        return;
    }
    frames_for(std::chrono::seconds(seconds));
    const int32_t closed = g_camera->close(g_mod, seen.handle);
    frames_for(std::chrono::milliseconds(g_reopen_gap_ms));
    const double latency = seen.frames != 0 ? std::chrono::duration<double, std::milli>(seen.first - seen.opened).count() : -1.0;
    std::printf("camera asked %ux%u@%u: frames=%d in %d s first_frame_ms=%.0f size=%ux%u shape_bad=%d busy=%d blank=%d "
                "luma_mean=%.1f luma_spread=%.1f time_backwards=%d ended=%d status=%d close=%d\n",
                width, height, fps, seen.frames, seconds, latency, seen.width, seen.height, seen.shape_bad, seen.busy, seen.blank,
                seen.mean, seen.spread, seen.time_backwards, seen.ended, seen.ended_status, closed);
    if (seen.ended != 0 && seen.ended_status == LUMA_E_ABSENT && seen.frames == 0) {
        g_absent++;
        std::printf("camera: ABSENT (no camera, or the system refused it)\n");
        if (expect_frames) fail("no camera frames where a camera was expected");
        return;
    }
    if (!expect_frames) return;
    if (closed != LUMA_OK) fail("the camera's close");
    if (seen.frames < seconds * 5) fail("fewer than 5 camera frames a second");
    if (seen.shape_bad != 0) fail("a frame of the wrong shape");
    if (seen.frames > 0 && seen.blank == seen.frames) fail("every frame blank (no picture)");
    if (seen.time_backwards != 0) fail("a frame's time went backwards");
    if (seen.ended != 0) fail("the camera ended by itself");
    if (width != 0 && seen.width != 0 && (seen.width * seen.height == 0)) fail("a frame of no size");
}

// ---- The run -------------------------------------------------------------------------------------------------------

struct Options {
    int seconds = 3;
    int repeat = 5;
    int busy_main_ms = 0;
    bool close_while_waiting = false;
    bool window = false;
    bool mic = false;
    bool camera = false;
};

void game(const Options& o, std::atomic<bool>& done) {
    g_game_thread = std::this_thread::get_id();
    for (const LumaServiceProvider* provider : galaxy::luma_capture::providers(nullptr)) {
        provider->registered(provider->user, &kKernel);
        if (std::strcmp(provider->name, LUMA_AUDIO_MICROPHONE_NAME) == 0) {
            g_mic = reinterpret_cast<const LumaAudioMicrophoneService*>(provider->table);
        } else if (std::strcmp(provider->name, LUMA_CAPTURE_CAMERA_NAME) == 0) {
            g_camera = reinterpret_cast<const LumaCaptureCameraService*>(provider->table);
        }
    }
    const int threads_at_start = thread_count();
    std::printf("threads at the start: %d\n", threads_at_start);
    if (o.close_while_waiting && g_camera != nullptr) {
        // Opened while the main thread pumps nothing (--busy-main), closed before it does: the thread ends by itself.
        CameraSeen seen;
        LumaCaptureCameraDesc desc = {sizeof(desc), 640u, 480u, 0u};
        const int32_t status = g_camera->open(g_mod, &desc, on_camera, &seen, &seen.handle);
        frames_for(std::chrono::milliseconds(200));
        const int32_t closed = g_camera->close(g_mod, seen.handle);
        frames_for(std::chrono::milliseconds(300));
        std::printf("camera closed while its part waited: open=%d close=%d frames=%d ended=%d\n", status, closed, seen.frames,
                    seen.ended);
        if (status != LUMA_OK || closed != LUMA_OK || seen.frames != 0 || seen.ended != 0) fail("a camera closed while waiting");
    }
    if (o.mic && g_mic != nullptr) {
        mic_run(48000u, 1u, o.seconds);
        mic_run(48000u, 2u, o.seconds);
        mic_run(44100u, 1u, o.seconds);
        for (int i = 0; i < o.repeat; ++i) mic_run(48000u, 1u, 1);
    }
    if (o.camera && g_camera != nullptr) {
        camera_run(640u, 480u, 0u, o.seconds);
        camera_run(0u, 0u, 0u, o.seconds);
        camera_run(1280u, 720u, 30u, o.seconds);
        for (int i = 0; i < o.repeat; ++i) camera_run(640u, 480u, 0u, 1);
    }
    // Every device thread ends by itself after its close (they are detached): back to the threads of the start.
    const auto deadline = Clock::now() + std::chrono::seconds(5);
    int threads = thread_count();
    while (threads > threads_at_start && Clock::now() < deadline) {
        frames_for(std::chrono::milliseconds(50));
        threads = thread_count();
    }
    std::printf("threads at the end: %d (at the start %d)\n", threads, threads_at_start);
    if (threads > threads_at_start) fail("device threads still running 5 s after their close");
    done.store(true);
    SDL_Event wake{};
    wake.type = SDL_EVENT_USER;
    SDL_PushEvent(&wake);
}

}  // namespace

int main(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--seconds" && i + 1 < argc) o.seconds = std::max(1, std::atoi(argv[++i]));
        else if (a == "--repeat" && i + 1 < argc) o.repeat = std::max(0, std::atoi(argv[++i]));
        else if (a == "--busy-main" && i + 1 < argc) o.busy_main_ms = std::max(0, std::atoi(argv[++i]));
        else if (a == "--close-while-waiting") o.close_while_waiting = true;
        else if (a == "--reopen-gap" && i + 1 < argc) g_reopen_gap_ms = std::max(0, std::atoi(argv[++i]));
        else if (a == "--window") o.window = true;
        else if (a == "--trace") g_trace = true;
        else if (a == "mic") o.mic = true;
        else if (a == "camera") o.camera = true;
        else if (a == "all") o.mic = o.camera = true;
        else {
            std::fprintf(stderr, "usage: nebula_capture_probe [--seconds S] [--repeat N] [--busy-main MS] [--close-while-waiting] "
                                 "[--reopen-gap MS] [--trace] [--window] mic|camera|all\n");
            return 2;
        }
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    // As the host: SDL's video (the window system), events and audio, on this, the main thread.
    if (!SDL_Init(SDL_INIT_EVENTS | SDL_INIT_AUDIO | (o.window ? SDL_INIT_VIDEO : 0u))) {
        std::printf("SDL_Init: %s\n", SDL_GetError());
        return 2;
    }
    std::printf("SDL %d.%d.%d: video %s, audio %s, recording devices: ", SDL_VERSIONNUM_MAJOR(SDL_GetVersion()),
                SDL_VERSIONNUM_MINOR(SDL_GetVersion()), SDL_VERSIONNUM_MICRO(SDL_GetVersion()),
                SDL_GetCurrentVideoDriver() != nullptr ? SDL_GetCurrentVideoDriver() : "none",
                SDL_GetCurrentAudioDriver() != nullptr ? SDL_GetCurrentAudioDriver() : "none");
    int count = 0;
    if (SDL_AudioDeviceID* devices = SDL_GetAudioRecordingDevices(&count)) {
        for (int i = 0; i < count; ++i) std::printf("%s'%s'", i != 0 ? ", " : "", SDL_GetAudioDeviceName(devices[i]));
        SDL_free(devices);
    }
    std::printf("\n");
    SDL_Window* window = o.window ? SDL_CreateWindow("nebula capture probe", 320, 240, 0) : nullptr;
    if (o.window && window == nullptr) std::printf("SDL_CreateWindow: %s\n", SDL_GetError());
    std::atomic<bool> done{false};
    std::thread game_thread(game, std::cref(o), std::ref(done));
    if (o.busy_main_ms > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(o.busy_main_ms));  // no event pumped meanwhile
    }
    // The host's event wait: blocks until an event or a wake (SDL_RunOnMainThread sends one), as host_window_sdl.cpp's pump.
    while (!done.load()) {
        SDL_Event event;
        if (SDL_WaitEventTimeout(&event, 1000)) {
            if (event.type == SDL_EVENT_CAMERA_DEVICE_APPROVED) std::printf("SDL: the camera's use approved\n");
            if (event.type == SDL_EVENT_CAMERA_DEVICE_DENIED) std::printf("SDL: the camera's use denied\n");
            if (event.type == SDL_EVENT_CAMERA_DEVICE_REMOVED) std::printf("%9.1f ms: SDL: camera removed\n", since_start_ms());
            if (event.type == SDL_EVENT_CAMERA_DEVICE_ADDED && SDL_WasInit(SDL_INIT_CAMERA) != 0u) {
                std::printf("SDL: camera added (driver %s): %s\n",
                            SDL_GetCurrentCameraDriver() != nullptr ? SDL_GetCurrentCameraDriver() : "none",
                            SDL_GetCameraName(event.cdevice.which) != nullptr ? SDL_GetCameraName(event.cdevice.which) : "?");
            }
        }
    }
    game_thread.join();
    if (window != nullptr) SDL_DestroyWindow(window);
    SDL_Quit();
    std::printf("absent devices: %d, reports: %d\n%s\n", g_absent, g_reports.load(), g_ok ? "PASS" : "FAIL");
    return g_ok ? 0 : 1;
}
