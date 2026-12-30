// svc.display's host side (galaxy/render/display_outputs.h) against a stand-in for a system's windows.
#include "galaxy/render/display_outputs.h"

#include <atomic>
#include <cstdio>
#include <chrono>
#include <cstring>
#include <iostream>
#include <thread>

#include "luma_display.h"

namespace {

using namespace galaxy::display;

int failures = 0;
void check(bool good, const char* what) {
    if (!good) {
        ++failures;
        std::cerr << "FAIL: " << what << '\n';
    }
}

NebulaOutputScreen screen(std::uint64_t id, bool primary, std::uint32_t width = 1920u, std::uint32_t height = 1080u) {
    NebulaOutputScreen s{};
    s.id = id;
    s.width = width;
    s.height = height;
    s.hz = 60.0f;
    s.dpi_scale = 1.0f;
    s.primary = primary ? 1u : 0u;
    std::snprintf(s.name, sizeof(s.name), "%s", primary ? "main" : "second");
    return s;
}

struct Fake final : Backend {
    std::vector<NebulaOutputScreen> now{screen(1u, true)};
    bool windows = true;
    unsigned asked = 0u, opened = 0u, changed = 0u, destroyed = 0u;
    std::uint64_t serial = 0u;
    NebulaOutputDesc desc{};
    NebulaOutputScreen on{};
    std::vector<NebulaOutputScreen> screens(bool) override {
        ++asked;
        return now;
    }
    bool has_windows() const noexcept override { return windows; }
    void open(std::uint32_t, std::uint64_t s, const NebulaOutputDesc& d, const NebulaOutputScreen& where) override {
        ++opened;
        serial = s;
        desc = d;
        on = where;
    }
    void change(std::uint32_t, std::uint64_t, const NebulaOutputDesc& d) override {
        ++changed;
        desc = d;
    }
    void destroy(std::uint32_t, std::uint64_t) override { ++destroyed; }
};

std::vector<NebulaOutputEvent> taken(Manager& m) {
    std::vector<NebulaOutputEvent> all;
    for (NebulaOutputEvent e{}; m.take_event(e);) all.push_back(e);
    return all;
}

NebulaOutputDesc window(std::uint32_t w = 640u, std::uint32_t h = 480u) {
    NebulaOutputDesc d{};
    d.kind = NEBULA_OUTPUT_WINDOW;
    d.width = w;
    d.height = h;
    return d;
}

int native_a = 0, native_b = 0;

NebulaOutputEvent touch(std::uint32_t kind, std::uint32_t finger, float x = 0.5f) {
    NebulaOutputEvent e{};
    e.kind = kind;
    e.finger = finger;
    e.x = x;
    return e;
}

void open_and_close() {
    Fake system;
    Manager m;
    check(m.open(window()) == NEBULA_OUTPUT_NO_WINDOWS, "no backend: no windows");
    m.set_backend(&system, true);
    check(!m.any() && system.asked == 0u, "nothing is asked before a mod does");
    const int out = m.open(window());
    check(out == 0 && m.any() && system.opened == 1u && system.on.id == 1u, "a window opens on the game's own screen");
    Target t{};
    check(!m.target(0u, t), "no surface yet");
    NebulaOutputState state{};
    check(m.state(0u, state) && state.showing == 0u && state.width == 0u, "not showing yet");
    m.surface_ready(0u, system.serial, {&native_a, 640u, 480u}, system.on);
    check(m.state(0u, state) && state.showing == 1u && state.width == 640u && state.height == 480u, "it shows");
    const auto events = taken(m);
    check(events.size() == 2u && events[0].kind == LUMA_DISPLAY_EVENT_SURFACE_RESTORED && events[1].kind == LUMA_DISPLAY_EVENT_RESIZED &&
              events[1].value == ((std::uint64_t{640u} << 32u) | 480u),
          "its surface and size are told");
    check(m.target(0u, t) && t.surface.native == &native_a && t.serial != 0u, "the renderer has its surface");
    m.presented(0u, t.serial);
    check(m.state(0u, state) && state.pictures == 1u, "a picture counts");
    check(m.to_release(0u) == 0u, "nothing to let go while it is open");
    m.close(0u);
    check(system.destroyed == 0u && m.any(), "the window stays until the renderer let go");
    check(!m.state(0u, state) && !m.target(0u, t), "its handle has ended");
    check(m.to_release(0u) == t.serial, "the renderer is to let go");
    m.released(0u, t.serial);
    check(system.destroyed == 1u && !m.any() && m.to_release(0u) == 0u, "then the window goes");
    // Never given to the renderer: gone at once.
    check(m.open(window()) == 0, "the place is free again");
    m.surface_ready(0u, system.serial, {&native_a, 640u, 480u}, system.on);
    m.close(0u);
    check(system.destroyed == 2u && !m.any(), "a surface never drawn on goes at once");
    // Closed while the system makes it.
    check(m.open(window()) == 0, "opens again");
    const std::uint64_t old = system.serial;
    m.close(0u);
    check(system.destroyed == 3u, "closed before it was up");
    check(m.open(window()) == 0, "and again");
    m.surface_ready(0u, old, {&native_b, 1u, 1u}, system.on);
    check(m.state(0u, state) && state.showing == 0u && system.destroyed == 4u, "an old window's surface is not the new one's");
    m.failed(0u, system.serial);
    const auto end = taken(m);
    check(!end.empty() && end.back().kind == LUMA_DISPLAY_EVENT_CLOSED && !m.any() && system.destroyed == 4u, "one that could not be made ends");
}

void screens_and_places() {
    Fake system;
    Manager m;
    m.set_backend(&system, true);
    NebulaOutputDesc second{};
    second.kind = NEBULA_OUTPUT_SECONDARY;
    check(m.open(second) == NEBULA_OUTPUT_NO_SCREEN, "no second screen");
    m.screens_changed({screen(1u, true), screen(7u, false, 1280u, 720u), screen(9u, false)});
    auto events = taken(m);
    check(events.size() == 2u && events[0].kind == LUMA_DISPLAY_EVENT_CONNECTED && events[0].value == 7u && events[1].value == 9u &&
              events[0].output == kOutputs,
          "two screens came");
    NebulaOutputScreen list[2]{};
    check(m.screens(list, 2u) == 3u && list[1].id == 7u, "all are counted, as many as fit are given");
    second.screen = 1u;
    check(m.open(second) == NEBULA_OUTPUT_NO_SCREEN, "the game's own screen is never given away");
    second.screen = 0u;
    check(m.open(second) == 0 && system.on.id == 7u, "the first free second screen");
    second.screen = 7u;
    check(m.open(second) == NEBULA_OUTPUT_BUSY, "a screen is one output's");
    second.screen = 0u;
    check(m.open(second) == 1 && system.on.id == 9u, "the next free one");
    check(m.open(second) == NEBULA_OUTPUT_BUSY, "none free");
    check(m.open(window(0u, 0u)) == 2 && system.desc.width == 960u && system.desc.height == 540u, "a window without a size takes half the screen");
    check(m.open(window()) == NEBULA_OUTPUT_MOST_OPEN, "three at most");
    check(!m.change(0u, window()), "a second screen has no title");
    check(m.change(2u, window(800u, 600u)) && system.changed == 1u && system.desc.width == 800u, "a window's size changes");
    m.screens_changed({screen(1u, true), screen(9u, false)});
    events = taken(m);
    check(events.size() == 1u && events[0].kind == LUMA_DISPLAY_EVENT_DISCONNECTED && events[0].value == 7u, "a screen went");
    system.windows = false;
    m.close(2u);
    check(m.open(window()) == NEBULA_OUTPUT_NO_WINDOWS, "a system without windows");
    m.close_all(0u);
    check(!m.any(), "all closed");
}

void surface_comes_and_goes() {
    Fake system;
    Manager m;
    m.set_backend(&system, true);
    (void)m.open(window());
    m.surface_ready(0u, system.serial, {&native_a, 640u, 480u}, system.on);
    Target t{};
    check(m.target(0u, t), "drawn on");
    m.pointer(0u, system.serial, touch(LUMA_DISPLAY_EVENT_TOUCH_DOWN, 3u));
    (void)taken(m);
    // The system takes the surface back as the call returns: it waits for the renderer.
    std::atomic<bool> back{false};
    std::thread system_thread([&] {
        m.surface_lost(0u, system.serial, 60000u);
        back = true;
    });
    while (m.to_release(0u) == 0u) std::this_thread::yield();
    check(!back, "the system waits while the renderer holds the surface");
    check(!m.target(0u, t), "nothing is drawn on it any more");
    m.released(0u, m.to_release(0u));
    system_thread.join();
    check(m.any() && system.destroyed == 0u, "the output stays");
    auto events = taken(m);
    check(events.size() == 2u && events[0].kind == LUMA_DISPLAY_EVENT_TOUCH_UP && events[0].finger == 3u &&
              (events[0].flags & NEBULA_OUTPUT_POINTER_CANCELLED) != 0u && events[1].kind == LUMA_DISPLAY_EVENT_SURFACE_LOST,
          "its finger is taken away, then the loss is told");
    const std::uint64_t before = t.serial;
    m.surface_ready(0u, system.serial, {&native_b, 640u, 480u}, system.on);
    check(m.target(0u, t) && t.serial != before && t.surface.native == &native_b, "another surface has another serial");
    // Lost and back before the renderer looked.
    (void)taken(m);
    m.surface_lost(0u, system.serial, 0u);
    m.surface_ready(0u, system.serial, {&native_a, 640u, 480u}, system.on);
    check(m.to_release(0u) == 0u && m.target(0u, t) && t.surface.native == &native_a, "back at once: the renderer meets the new one");
    m.hidden(0u, system.serial, true);
    check(!m.target(0u, t) && m.to_release(0u) == 0u, "minimized: not drawn, and its swap chain stays");
    m.hidden(0u, system.serial, false);
    check(m.target(0u, t), "shown again");
    m.closed_by_player(0u, system.serial);
    events = taken(m);
    check(!events.empty() && events.back().kind == LUMA_DISPLAY_EVENT_CLOSED && system.destroyed == 0u, "the player closed it");
    m.released(0u, m.to_release(0u));
    check(system.destroyed == 1u && !m.any(), "and it goes");
}

void sizes_and_pointers() {
    Fake system;
    Manager m;
    m.set_backend(&system, true);
    (void)m.open(window());
    const std::uint64_t s = system.serial;
    m.surface_ready(0u, s, {&native_a, 640u, 480u}, system.on);
    Target t{};
    (void)m.target(0u, t);
    const std::uint64_t surface = t.serial;
    (void)taken(m);
    for (std::uint32_t w = 641u; w <= 700u; ++w) m.resized(0u, s, w, 500u);
    auto events = taken(m);
    check(events.size() == 1u && events[0].value == ((std::uint64_t{700u} << 32u) | 500u), "a drag tells its newest size alone");
    check(m.target(0u, t) && t.serial == surface && t.surface.width == 700u, "a new size is the same surface");
    NebulaOutputScreen dense = system.on;
    dense.dpi_scale = 2.0f;
    m.moved(0u, s, dense);
    events = taken(m);
    check(events.size() == 1u && events[0].kind == LUMA_DISPLAY_EVENT_RESIZED, "a new scale is told as a size");

    for (std::uint32_t f = 0u; f < 12u; ++f) m.pointer(0u, s, touch(LUMA_DISPLAY_EVENT_TOUCH_DOWN, f));
    m.pointer(0u, s, touch(LUMA_DISPLAY_EVENT_TOUCH_MOVE, 1u, 0.1f));
    m.pointer(0u, s, touch(LUMA_DISPLAY_EVENT_TOUCH_MOVE, 2u, 0.2f));
    m.pointer(0u, s, touch(LUMA_DISPLAY_EVENT_TOUCH_MOVE, 1u, 0.3f));
    m.pointer(0u, s, touch(LUMA_DISPLAY_EVENT_TOUCH_MOVE, 11u, 0.3f));
    m.pointer(0u, s, touch(LUMA_DISPLAY_EVENT_TOUCH_UP, 1u));
    m.pointer(0u, s, touch(LUMA_DISPLAY_EVENT_TOUCH_UP, 11u));
    events = taken(m);
    unsigned downs = 0u, moves = 0u, ups = 0u;
    float last = 0.0f;
    for (const auto& e : events) {
        downs += e.kind == LUMA_DISPLAY_EVENT_TOUCH_DOWN;
        ups += e.kind == LUMA_DISPLAY_EVENT_TOUCH_UP;
        if (e.kind == LUMA_DISPLAY_EVENT_TOUCH_MOVE) {
            ++moves;
            last = e.finger == 1u ? e.x : last;
        }
    }
    check(downs == LUMA_DISPLAY_TOUCHES_MOST && moves == 2u && ups == 1u && last == 0.3f, "ten fingers, each move the newest, an eleventh nobody's");

    NebulaOutputEvent mouse{};
    mouse.kind = LUMA_DISPLAY_EVENT_MOUSE_UP;
    mouse.value = LUMA_DISPLAY_BUTTON_PRIMARY;
    m.pointer(0u, s, mouse);
    check(taken(m).empty(), "a button pressed elsewhere is not let go here");
    mouse.kind = LUMA_DISPLAY_EVENT_MOUSE_DOWN;
    m.pointer(0u, s, mouse);
    mouse.kind = LUMA_DISPLAY_EVENT_MOUSE_WHEEL;
    mouse.value = 0u;
    mouse.wheel_y = 1.0f;
    m.pointer(0u, s, mouse);
    m.pointer(0u, s, mouse);
    events = taken(m);
    check(events.size() == 2u && events[1].wheel_y == 2.0f && events[1].buttons == LUMA_DISPLAY_BUTTON_PRIMARY, "wheels add up");
    m.pointer(0u, s + 100u, mouse);
    check(taken(m).empty(), "an older window's pointer is nobody's");

    // A game that takes nothing: the queue stays bounded and the end is still told.
    for (unsigned i = 0u; i < 6000u; ++i) {
        mouse.kind = (i & 1u) != 0u ? LUMA_DISPLAY_EVENT_MOUSE_WHEEL : LUMA_DISPLAY_EVENT_MOUSE_DOWN;
        mouse.value = LUMA_DISPLAY_BUTTON_MIDDLE;
        m.pointer(0u, s, mouse);
    }
    m.closed_by_player(0u, s);
    events = taken(m);
    check(events.size() < 2u * kEventsKept + 32u && events.back().kind == LUMA_DISPLAY_EVENT_CLOSED, "a full queue keeps the end");
    std::uint64_t serial = 0u;
    check(m.output_of(&native_a, serial) == 0u && serial == s && m.output_of(&native_b, serial) == kOutputs, "a window's output is found");
}

}  // namespace

int main() {
    open_and_close();
    screens_and_places();
    surface_comes_and_goes();
    sizes_and_pointers();
    if (failures == 0) std::cout << "display outputs: all pass\n";
    return failures == 0 ? 0 : 1;
}
