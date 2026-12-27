// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The display's vblanks on Windows (host_window::vblank_grid): a thread waits on each vblank of the monitor the game
// window is on (IDXGIOutput::WaitForVBlank, any adapter's output) and keeps the grid on galaxy::qpc_now()'s clock.
// The monitor's mode reports a whole number of Hz (239.76 Hz reads 240), so presents timed by it drift against the
// display; the grid is the display's own. Vblanks that do not fit the mode (a variable refresh display shows a vblank
// for each of the game's presents) are no grid and no rate: display_rate.h.

#include "galaxy/render/display_rate.h"
#include "galaxy/render/host_window.h"
#include "galaxy/render/host_window_win32.h"
#include "galaxy/windows_power.h"
#include "galaxy/windows_later.h"
#include "galaxy/platform_time.h"

#include <dxgi.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <thread>

#pragma comment(lib, "dxgi.lib")

namespace galaxy::render::host_window {

namespace {

using Microsoft::WRL::ComPtr;

std::mutex g_mutex;
std::condition_variable g_asked;
std::int64_t g_last_asked = 0;  // nobody for two seconds: the thread sleeps until someone asks
VblankFit g_fit{galaxy::qpc_frequency()};  // the grid of the monitor timed (display_rate.h), its mode known from the start
HMONITOR g_timed = nullptr;    // the monitor g_fit times
std::atomic<bool> g_mode_changed{false};  // Windows said a display's mode changed: read it again (display_mode_changed)
std::atomic<HMONITOR> g_monitor{nullptr};
std::once_flag g_started;
bool g_stop = false;  // under g_mutex: the program ends (VblankThread)

ComPtr<IDXGIOutput> find_output(HMONITOR monitor) {
    ComPtr<IDXGIFactory1> factory;
    if (monitor == nullptr || FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        return {};
    }
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; SUCCEEDED(factory->EnumAdapters1(a, &adapter)); ++a) {
        ComPtr<IDXGIOutput> output;
        // Until an error, of any kind: outside the player's session it is "not currently available", never "not found".
        for (UINT o = 0; SUCCEEDED(adapter->EnumOutputs(o, &output)); ++o) {
            DXGI_OUTPUT_DESC desc{};
            if (SUCCEEDED(output->GetDesc(&desc)) && desc.Monitor == monitor) {
                return output;
            }
        }
    }
    return {};
}

// The monitor's mode's own rate (whole hertz); 0 when Windows does not say.
double monitor_mode_hz(HMONITOR monitor) noexcept {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (monitor == nullptr || !GetMonitorInfoW(monitor, &info) ||
        !EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) || mode.dmDisplayFrequency <= 1u) {
        return 0.0;
    }
    return static_cast<double>(mode.dmDisplayFrequency);
}

void vblank_thread() {
    (void)::galaxy::host::set_thread_stack_guarantee();  // ST4: room left for a stack overflow's report
    ::galaxy::win::set_thread_description(GetCurrentThread(), L"Nebula Vblank");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    const std::int64_t frequency = galaxy::qpc_frequency();
    HMONITOR monitor = nullptr;
    ComPtr<IDXGIOutput> output;
    std::int64_t mode_read = 0;               // when the mode was read last
    std::int64_t mode_pause = frequency / 4;  // the least time to the next read on a doubt, longer while the mode stays
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(g_mutex);
            g_asked.wait(lock, [frequency] { return g_stop || galaxy::qpc_now() - g_last_asked < frequency * 2; });
            if (g_stop) return;
        }
        if (const HMONITOR wanted = g_monitor.load(std::memory_order_relaxed); wanted != monitor || !output) {
            monitor = wanted;
            output = find_output(monitor);
            const double mode_hz = monitor_mode_hz(monitor);
            mode_read = galaxy::qpc_now();
            mode_pause = frequency / 4;
            const std::lock_guard<std::mutex> lock(g_mutex);
            g_fit.restart(mode_hz);
            g_timed = monitor;
        }
        if (!output || FAILED(output->WaitForVBlank())) {
            output.Reset();
            std::unique_lock<std::mutex> lock(g_mutex);
            if (g_asked.wait_for(lock, std::chrono::milliseconds(250), [] { return g_stop; })) return;
            continue;
        }
        const std::int64_t now = galaxy::qpc_now();
        bool doubt = false;
        {
            const std::lock_guard<std::mutex> lock(g_mutex);
            if (g_stop) return;
            doubt = g_fit.wake(now);
            // The wakes do not fit the mode: another mode since it was read (the query reaches the driver: seldom), or a
            // display that follows the pictures, whose mode stays.
            if (!g_mode_changed.load(std::memory_order_acquire) && (!doubt || now - mode_read < mode_pause)) continue;
        }
        g_mode_changed.store(false, std::memory_order_release);
        const double mode_hz = monitor_mode_hz(monitor);
        const bool another = mode_hz > 1.0 && mode_hz != g_fit.mode_hz();
        if (doubt && !another && mode_pause == frequency / 4) {
            // Once for a mode, so a player's log says why the pictures run on the pacer's clock.
            std::cerr << "[display] the vblanks do not come at the mode's " << g_fit.mode_hz()
                      << " Hz (a variable refresh display follows the pictures): the mode's rate stands, no vblank grid until they do\n";
        }
        mode_read = now;
        mode_pause = another ? frequency / 4 : doubt ? std::min(2 * mode_pause, 4 * frequency) : mode_pause;
        if (another) {
            const std::lock_guard<std::mutex> lock(g_mutex);
            g_fit.restart(mode_hz);
            monitor_changed.store(true, std::memory_order_release);  // the renderers read the display again
        }
    }
}

// The thread's owner (PW12): it ended and joined as the program's statics go, before the mutex, the condition and the
// grid it reads (made before it, so they go after it). A detached thread could still run on them as they were destroyed.
struct VblankThread {
    std::thread thread;
    ~VblankThread() {
        if (!thread.joinable()) return;
        {
            const std::lock_guard<std::mutex> lock(g_mutex);
            g_stop = true;
        }
        g_asked.notify_all();
        thread.join();  // at most a vblank's wait (WaitForVBlank) or a condition's wake
    }
};
VblankThread g_vblank_thread;

}  // namespace

void display_mode_changed() noexcept {
    g_mode_changed.store(true, std::memory_order_release);
}

bool vblank_grid(NativeWindow window, std::int64_t& vblank, std::int64_t& period) noexcept {
    const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    g_monitor.store(monitor, std::memory_order_relaxed);
    try {
        std::call_once(g_started, [] { g_vblank_thread.thread = std::thread(vblank_thread); });
    } catch (...) {
        return false;
    }
    const std::lock_guard<std::mutex> lock(g_mutex);
    const std::int64_t now = galaxy::qpc_now();
    if (now - g_last_asked >= galaxy::qpc_frequency()) {
        g_last_asked = now;
        g_asked.notify_one();
    }
    // Another monitor's vblanks, just after a move to this one, are no grid here.
    return g_fit.grid(vblank, period) && g_timed == monitor;
}

// The monitor's vblanks are timed here: a present's time adds nothing.
void note_present_shown(std::int64_t, bool) noexcept {}

bool vblank_grid_known(std::int64_t& vblank, std::int64_t& period) noexcept {
    const std::lock_guard<std::mutex> lock(g_mutex);
    return g_fit.grid(vblank, period);
}

// The mode's own rate (whole hertz), never the vblanks': a display whose refreshes follow the presents shows their rate.
double display_mode_hz(NativeWindow window) noexcept {
    return monitor_mode_hz(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST));
}

// The mode's rate as the timed vblanks make it exact (239.76 for a mode that says 239), and never theirs alone
// (display_rate.h). The mode is the one the vblanks are timed against; before they are, or after a move or a mode change
// they have not followed yet, the window's own, read now.
double display_refresh_hz(NativeWindow window) noexcept {
    if (!g_mode_changed.load(std::memory_order_acquire)) {
        const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
        const std::lock_guard<std::mutex> lock(g_mutex);
        std::int64_t vblank = 0, period = 0;
        const bool timed = g_fit.grid(vblank, period);
        if (g_timed == monitor && (g_fit.mode_hz() > 1.0 || timed)) {
            return display_rate(g_fit.mode_hz(), timed ? timed_hz(period, galaxy::qpc_frequency()) : 0.0).hz;
        }
    }
    return display_mode_hz(window);
}

}  // namespace galaxy::render::host_window
