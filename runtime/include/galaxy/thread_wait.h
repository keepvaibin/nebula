// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the game thread and the render thread are inside where a wait can last for ever, for the watchdog's line
// (host_main.cpp): a phone leaves no dump, so the log is all there is to find a stop by (GitHub report 152).
#pragma once

#include <atomic>
#include <cstdio>
#include <string>

namespace galaxy {

inline std::atomic<const char*> g_game_thread_wait{nullptr};
inline std::atomic<const char*> g_render_thread_wait{nullptr};
// The calling thread's slot: g_game_thread_wait or g_render_thread_wait on those two, none on any other.
inline thread_local std::atomic<const char*>* t_thread_wait_slot = nullptr;

// Names a wait while it lasts; a wait inside a wait has its own name, then the outer one's again. `what` is a literal.
class NamedWait {
public:
    explicit NamedWait(const char* what) noexcept
        : slot_(t_thread_wait_slot), outer_(slot_ != nullptr ? slot_->exchange(what, std::memory_order_acq_rel) : nullptr) {}
    NamedWait(const NamedWait&) = delete;
    NamedWait& operator=(const NamedWait&) = delete;
    ~NamedWait() {
        if (slot_ != nullptr) slot_->store(outer_, std::memory_order_release);
    }

private:
    std::atomic<const char*>* slot_;
    const char* outer_;
};

// The watchdog's line about a game thread that makes no frame. `game_cpu_s`: the processor time it has used since its last
// frame (negative: not known), which tells a loop from a wait. A null wait: none with a name.
inline std::string no_frame_line(double seconds, unsigned frame, const char* game_wait, double game_cpu_s,
                                 const char* render_wait) {
    char text[384];
    const int written = std::snprintf(text, sizeof(text), "the game thread has made no frame for %.0f s (frame %u); it is inside: %s",
                                      seconds, frame, game_wait != nullptr ? game_wait : "the game's own code, or a wait not named here");
    std::string line(text, written > 0 ? static_cast<std::size_t>(written) < sizeof(text) ? written : sizeof(text) - 1 : 0);
    if (game_cpu_s >= 0.0) {
        std::snprintf(text, sizeof(text), "; processor time since that frame: %.1f s", game_cpu_s);
        line += text;
    }
    line += "; the render thread is inside: ";
    line += render_wait != nullptr ? render_wait : "no named wait";
    return line;
}

}  // namespace galaxy
