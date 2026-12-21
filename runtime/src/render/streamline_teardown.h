// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Streamline's end, in the one order that is safe, for both renderers (streamline_bridge.cpp, vk/streamline_vk.cpp).
//
// slShutdown unloads the plugins (sl.reflex, sl.pcl, sl.dlss...), and the functions taken from them go with their code.
// Two threads besides the renderer's call those functions: the game's marks the input read (PCL's controller input
// sample), and the settings ask for DLSS's smallest render width. A lost device ends Streamline while the game plays on,
// so every such call is shut out, and one already running waited for, BEFORE the plugins go. The other order ended the
// game: 0xC0000005 on the game's thread, executing an address in no module (dl-1 to dl-3).

#include "galaxy/input/input_sample_hook.h"
#include "galaxy/math/latency_policy.h"

#include <atomic>
#include <mutex>
#include <utility>

namespace galaxy::render::streamline_common {

// Plugin functions other threads may call: they run only while the door is open, and closing it waits for the one inside.
class PluginDoor {
public:
    void open() noexcept {
        const std::lock_guard<std::mutex> turn(turn_);
        const std::lock_guard<std::mutex> lock(lock_);
        open_.store(true);
    }
    // Shut first, then wait: whoever asks from here on is turned away at once, so the lock is free as soon as the one
    // inside is done. Shut under the lock alone, a thread that asks again and again took it back each time (a waiting
    // thread has no turn on Windows), and the end of Streamline waited for minutes.
    void close() noexcept {
        const std::lock_guard<std::mutex> turn(turn_);  // no open() undoes it while it waits
        open_.store(false);
        const std::lock_guard<std::mutex> lock(lock_);
    }
    // call()'s answer, or `closed` when the plugins are gone or not yet here.
    template <typename Answer, typename Call>
    [[nodiscard]] Answer ask(Answer closed, Call&& call) {
        if (!open_.load()) {
            return closed;
        }
        const std::lock_guard<std::mutex> lock(lock_);  // and asked again inside: it may have shut meanwhile
        return open_.load() ? std::forward<Call>(call)() : closed;
    }

private:
    std::mutex turn_;  // open() and close(), one after the other
    std::mutex lock_;  // the caller inside
    std::atomic<bool> open_{false};
};

// `forget` drops the plugin functions the pacer's lock guards; `unload` is slShutdown. Its answer is returned.
template <typename Forget, typename Unload>
auto take_down(std::mutex& pacer_lock, galaxy::math::LatencyPacer& pacer, PluginDoor& door, Forget&& forget, Unload&& unload) {
    galaxy::input::install_input_sampled(nullptr);
    {
        // An input read that took the hook before it went is inside this lock, or finds the pacer unbound after it.
        const std::lock_guard<std::mutex> lock(pacer_lock);
        pacer.unbind();
        std::forward<Forget>(forget)();
    }
    door.close();
    return std::forward<Unload>(unload)();
}

}  // namespace galaxy::render::streamline_common
