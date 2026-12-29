// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The watchdog's names of waits (galaxy/thread_wait.h): a thread held in a named wait is read by another, a wait inside a
// wait gives the outer name back, a thread with no slot names nothing, and the line says all of it.
#include "galaxy/thread_wait.h"

#include <cstdio>
#include <cstring>
#include <future>
#include <string>
#include <thread>

namespace {

bool expect(bool condition, const char* message) {
    if (!condition) std::fprintf(stderr, "FAILED: %s\n", message);
    return condition;
}

bool is(const std::atomic<const char*>& slot, const char* name) {
    const char* const now = slot.load();
    return name == nullptr ? now == nullptr : now != nullptr && std::strcmp(now, name) == 0;
}

}  // namespace

int main() {
    using namespace galaxy;
    bool ok = true;
    std::promise<void> inside, let_go;
    std::thread game([&] {
        t_thread_wait_slot = &g_game_thread_wait;
        const NamedWait outer("a place in the render queue");
        {
            const NamedWait inner("a texture's staged levels");
            inside.set_value();
            let_go.get_future().wait();
        }
        ok &= expect(is(g_game_thread_wait, "a place in the render queue"), "after the inner wait: the outer one's name");
    });
    inside.get_future().wait();
    ok &= expect(is(g_game_thread_wait, "a texture's staged levels"), "another thread reads the wait the game thread is held in");
    {
        const NamedWait other("not a named thread's");
        ok &= expect(is(g_game_thread_wait, "a texture's staged levels") && is(g_render_thread_wait, nullptr),
                     "a thread with no slot names nothing");
    }
    let_go.set_value();
    game.join();
    ok &= expect(is(g_game_thread_wait, nullptr), "no wait left behind");

    ok &= expect(no_frame_line(10.0, 16488u, nullptr, 9.9, "vkQueuePresentKHR") ==
                     "the game thread has made no frame for 10 s (frame 16488); it is inside: the game's own code, or a wait not "
                     "named here; processor time since that frame: 9.9 s; the render thread is inside: vkQueuePresentKHR",
                 "the line with no named game wait");
    ok &= expect(no_frame_line(30.0, 7u, "the frame wait", -1.0, nullptr) ==
                     "the game thread has made no frame for 30 s (frame 7); it is inside: the frame wait; the render thread is "
                     "inside: no named wait",
                 "the line with no processor time known");
    if (ok) std::puts("thread_wait_tests: ok");
    return ok ? 0 : 1;
}
