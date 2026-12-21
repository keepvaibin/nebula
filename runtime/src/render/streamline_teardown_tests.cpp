// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Streamline's end while other threads call its plugins (streamline_teardown.h): no call runs once they are unloaded.
#include "streamline_teardown.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

namespace {

using galaxy::math::LatencyBackend;
using galaxy::math::LatencyMode;
using galaxy::math::LatencyPacer;
using galaxy::math::LatencyStage;
using galaxy::math::LatencyVendor;
using galaxy::render::streamline_common::PluginDoor;

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

// A plugin whose code can go: a call that runs, or is still running, after that is the crash.
struct Plugin {
    std::atomic<bool> loaded{true};
    std::atomic<unsigned> calls{0u}, after_unload{0u};
    std::atomic<bool> inside{false};

    void call() {
        inside = true;
        ++calls;
        if (!loaded) ++after_unload;
        std::this_thread::sleep_for(std::chrono::microseconds(200));  // a call takes a while, as on a busy processor
        if (!loaded) ++after_unload;
        inside = false;
    }
};

Plugin* g_plugin = nullptr;
std::mutex g_pacer_lock;
LatencyPacer g_pacer;

bool set_mode(void*, LatencyMode) { return true; }
void sleep_frame(void*, std::uint64_t) {}
void mark(void*, std::uint64_t, LatencyStage stage) {
    if (stage == LatencyStage::InputSample) g_plugin->call();
}

void input_sampled() noexcept {
    const std::lock_guard<std::mutex> lock(g_pacer_lock);
    g_pacer.input_sampled();
}

struct Counts {
    unsigned calls = 0u, after_unload = 0u;
};

// One life: the game's thread reads its input and the settings ask for a width, while the renderer ends Streamline.
template <typename End>
Counts life(End&& end) {
    Plugin plugin;
    g_plugin = &plugin;
    PluginDoor door;
    door.open();
    {
        const std::lock_guard<std::mutex> lock(g_pacer_lock);
        g_pacer.bind(LatencyVendor::Reflex, LatencyBackend{&plugin, &set_mode, &sleep_frame, &mark});
    }
    galaxy::input::install_input_sampled(&input_sampled);
    std::atomic<bool> stop{false};
    std::thread game([&] {
        while (!stop) {
            {
                const std::lock_guard<std::mutex> lock(g_pacer_lock);
                g_pacer.begin_frame(LatencyMode::On, false);
            }
            galaxy::input::note_input_sampled();
            const std::lock_guard<std::mutex> lock(g_pacer_lock);
            g_pacer.stage(LatencyStage::PresentEnd);
        }
    });
    std::thread settings([&] {
        while (!stop) {
            (void)door.ask(0u, [&] {
                plugin.call();
                return 1u;
            });
            std::this_thread::yield();
        }
    });
    while (plugin.calls < 8u) std::this_thread::yield();
    end(door, plugin);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));  // the game plays on over the unloaded plugins
    stop = true;
    game.join();
    settings.join();
    galaxy::input::install_input_sampled(nullptr);
    {
        const std::lock_guard<std::mutex> lock(g_pacer_lock);
        g_pacer.unbind();
    }
    return {plugin.calls, plugin.after_unload};
}

void no_call_after_the_plugins_went() {
    for (unsigned turn = 0u; turn < 40u; ++turn) {
        bool forgot_before_unload = false, forgot = false;
        const Counts counts = life([&](PluginDoor& door, Plugin& plugin) {
            const int answer = galaxy::render::streamline_common::take_down(
                g_pacer_lock, g_pacer, door, [&] { forgot = true; },
                [&] {
                    forgot_before_unload = forgot;
                    plugin.loaded = false;
                    return 7;
                });
            check(answer == 7, "the unload's answer comes back");
        });
        check(forgot_before_unload, "the functions are forgotten before the plugins go");
        if (counts.after_unload != 0u) {
            check(false, "no call runs in an unloaded plugin");
            return;
        }
    }
}

// The order before: the plugins first, the callers shut out after. The stand-in must see the crash there, or the test
// above proves nothing.
void the_old_order_is_seen() {
    unsigned seen = 0u;
    for (unsigned turn = 0u; turn < 40u && seen == 0u; ++turn) {
        seen += life([&](PluginDoor& door, Plugin& plugin) {
                    plugin.loaded = false;
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    galaxy::input::install_input_sampled(nullptr);
                    {
                        const std::lock_guard<std::mutex> lock(g_pacer_lock);
                        g_pacer.unbind();
                    }
                    door.close();
                }).after_unload;
    }
    check(seen != 0u, "the old order calls into an unloaded plugin");
}

void a_closed_door_answers() {
    PluginDoor door;
    check(door.ask(5u, [] { return 1u; }) == 5u, "shut before it opened");
    door.open();
    check(door.ask(5u, [] { return 1u; }) == 1u, "open");
    door.close();
    check(door.ask(5u, [] { return 1u; }) == 5u, "shut again");
}

// A caller inside holds up close() alone: whoever asks meanwhile is turned away at once, not made to wait for the lock
// (and close() then never waits behind one who asks again and again).
void a_closing_door_turns_callers_away() {
    PluginDoor door;
    door.open();
    std::atomic<bool> inside{false}, leave{false}, closed{false}, answered{false};
    std::thread caller([&] {
        (void)door.ask(0u, [&] {
            inside = true;
            while (!leave) std::this_thread::yield();
            return 1u;
        });
    });
    while (!inside) std::this_thread::yield();
    std::thread closing([&] {
        door.close();
        closed = true;
    });
    // One asker after another: whoever asked before the door shut waits for the lock, as it should.
    std::vector<std::thread> asking;
    for (unsigned i = 0u; i < 50u && !answered; ++i) {
        asking.emplace_back([&] {
            if (door.ask(5u, [] { return 1u; }) == 5u && !leave) answered = true;
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    check(answered, "a closing door answers at once, whoever is inside");
    check(!closed, "and the close still waits for the caller inside");
    leave = true;
    caller.join();
    closing.join();
    for (std::thread& asker : asking) asker.join();
    check(closed && door.ask(5u, [] { return 1u; }) == 5u, "then it is shut");
}

std::string text_of(const char* path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

// Each renderer's end goes through take_down, and calls slShutdown nowhere else once its functions are handed out.
void both_renderers_take_it() {
    for (const char* path : {GALAXY_STREAMLINE_D3D12_CPP, GALAXY_STREAMLINE_VK_CPP}) {
        const std::string text = text_of(path);
        const std::size_t end = text.find("void shutdown() noexcept {");
        const std::size_t down = text.find("streamline_common::take_down(", end == std::string::npos ? 0u : end);
        const std::size_t unload = text.find("g_api.shutdown()");
        check(end != std::string::npos && down != std::string::npos, "a renderer's shutdown uses take_down");
        check(unload != std::string::npos && unload > down && text.find("g_api.shutdown()", unload + 1u) == std::string::npos,
              "slShutdown runs inside take_down alone");
        check(text.find("g_door.ask(") != std::string::npos, "the settings' question goes through the door");
    }
}

}  // namespace

int main() {
    a_closed_door_answers();
    a_closing_door_turns_callers_away();
    no_call_after_the_plugins_went();
    the_old_order_is_seen();
    both_renderers_take_it();
    if (failures != 0) {
        std::printf("streamline teardown tests FAILED (%d)\n", failures);
        return 1;
    }
    std::puts("streamline teardown tests passed");
    return 0;
}
