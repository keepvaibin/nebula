#pragma once

// svc.display's host side (docs/modding/reference/services/display.md): the second screens and windows a mod opens,
// "outputs". One Manager for every system; a Backend makes the windows and surfaces of one of them
// (display_backend_*.cpp, host_window_sdl.cpp, host_window_apple.mm, ios_host.mm, DisplayOutputs.kt).
//
// Threads. The game thread opens, closes, reads and takes events; none of its calls waits. The backend tells what became
// of a window from whatever thread its system calls it on. The render thread takes each output's surface for its swap
// chain (target) and says when it has let go of it (released).
//
// A surface ends in two steps, so nothing presents into a window that is gone and nothing waits for the graphics card:
// the output is told to go (close, surface_lost, closed_by_player), the renderer puts its swap chain behind the frames in
// flight and calls released, and only then the backend is told to destroy (Backend::destroy).
//
// Nothing runs before the first call of a mod: no thread, no listener, no window. any() is one relaxed load.

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

#include "nebula_game_api.h"

namespace galaxy::display {

inline constexpr std::uint32_t kOutputs = NEBULA_OUTPUTS_MOST;
// Events the game has not taken: a game that stopped (a breakpoint, a load) loses the oldest moves first, and past twice
// this many everything new but an output's end.
inline constexpr std::size_t kEventsKept = 1024u;

// What a swap chain is made on. `native`: the HWND, the CAMetalLayer, the ANativeWindow or the SDL_Window.
struct Surface {
    void* native = nullptr;
    std::uint32_t width = 0u, height = 0u;  // the picture's pixels
    bool operator==(const Surface&) const = default;
};

// An output as the render thread sees it.
struct Target {
    Surface surface;
    std::uint32_t output = 0u;
    std::uint64_t serial = 0u;  // another surface (or another output in the same place) has another one; a new size has not
};

// One system's windows. Every call comes from the game thread or, `destroy` alone, the render thread, with no lock of the
// Manager's held; none may wait for the window. `serial` names the output's surface: what the backend says of an older one
// is passed over.
class Backend {
public:
    virtual ~Backend() = default;
    // The system's screens now, the game's own first. `watch`: from now on Manager::screens_changed is called when they change.
    virtual std::vector<NebulaOutputScreen> screens(bool watch) = 0;
    [[nodiscard]] virtual bool has_windows() const noexcept = 0;
    // The output's window or its view on `screen`, made on the system's own thread; then Manager::surface_ready or failed.
    virtual void open(std::uint32_t output, std::uint64_t serial, const NebulaOutputDesc& desc, const NebulaOutputScreen& screen) = 0;
    // A window's title, size (0, 0: as it is) and flags.
    virtual void change(std::uint32_t output, std::uint64_t serial, const NebulaOutputDesc& desc) = 0;
    // Its window goes: the renderer has let go of its surface.
    virtual void destroy(std::uint32_t output, std::uint64_t serial) = 0;
};

class Manager {
public:
    // The system's backend, once, before the game runs (null: none, every open is refused). `renders`: whether a
    // renderer runs that calls target and released.
    void set_backend(Backend* backend, bool renders) noexcept;
    // Called, with no lock held, when the render thread has something to look at soon: a surface to take or to let go of.
    void set_wake(void (*wake)() noexcept) noexcept { wake_.store(wake, std::memory_order_release); }

    // ---- The game thread ----
    std::uint32_t screens(NebulaOutputScreen* out, std::uint32_t capacity);
    std::int32_t open(const NebulaOutputDesc& desc);
    void close(std::uint32_t output);
    [[nodiscard]] bool state(std::uint32_t output, NebulaOutputState& out);
    [[nodiscard]] bool change(std::uint32_t output, const NebulaOutputDesc& desc);
    [[nodiscard]] bool take_event(NebulaOutputEvent& out);
    // Every output goes (the program's end); waits up to `limit_ms` for the renderer to let go of them.
    void close_all(std::uint32_t limit_ms);

    // ---- The render thread ----
    // An output is open or its swap chain is still to be let go.
    [[nodiscard]] bool any() const noexcept { return any_.load(std::memory_order_relaxed); }
    // The surface `output` shows on now; false: none (not up yet, lost, closing).
    [[nodiscard]] bool target(std::uint32_t output, Target& out) const;
    // The serial of a surface of `output` the renderer is to let go of, once given out by target; 0: none.
    [[nodiscard]] std::uint64_t to_release(std::uint32_t output) const;
    // The renderer holds nothing of that surface any more, nor will.
    void released(std::uint32_t output, std::uint64_t serial);
    void presented(std::uint32_t output, std::uint64_t serial) noexcept;

    // ---- The backend, any thread ----
    void screens_changed(std::vector<NebulaOutputScreen> now);
    void surface_ready(std::uint32_t output, std::uint64_t serial, const Surface& surface, const NebulaOutputScreen& screen);
    // It could not be made: the output ends (EVENT_CLOSED).
    void failed(std::uint32_t output, std::uint64_t serial);
    void resized(std::uint32_t output, std::uint64_t serial, std::uint32_t width, std::uint32_t height);
    // It is on another screen, or its screen is set up anew.
    void moved(std::uint32_t output, std::uint64_t serial, const NebulaOutputScreen& screen);
    // Out of sight (minimized) without its surface gone.
    void hidden(std::uint32_t output, std::uint64_t serial, bool is);
    // Its surface goes and the output stays, to get another (surface_ready with the same serial). Waits up to `limit_ms`
    // for the renderer to have let go of it (0: not): a system that takes the surface back as the call returns.
    void surface_lost(std::uint32_t output, std::uint64_t serial, std::uint32_t limit_ms);
    // The player closed the window: the output ends.
    void closed_by_player(std::uint32_t output, std::uint64_t serial);
    void focus(std::uint32_t output, std::uint64_t serial, bool has);
    // One of the pointers' events (LUMA_DISPLAY_EVENT_TOUCH_* to PEN_*, NEBULA_OUTPUT_EVENT_MOUSE_MOVE, _PEN_HOVER); its
    // `output` is set here. A second move of the same pointer still waiting takes the place of the first; wheels add up.
    void pointer(std::uint32_t output, std::uint64_t serial, NebulaOutputEvent event);
    // A test's pointer event on `event.output` as it now is (nebula_host_extension.h display_event), taken as `pointer`.
    void inject(const NebulaOutputEvent& event);
    // The output of the window `native` is, or kOutputs.
    [[nodiscard]] std::uint32_t output_of(const void* native, std::uint64_t& serial) const;

private:
    enum class Phase : std::uint8_t {
        Free,
        Opening,  // the backend makes it
        Live,
        Lost,     // no surface; the backend gives another when there is one
        Closing,  // the mod's handle has ended; its window goes once the renderer let go
    };
    struct Output {
        Phase phase = Phase::Free;
        bool hidden = false;
        bool focused = false;
        bool drawn = false;      // the renderer may hold its surface (target gave it out)
        bool made = false;       // the backend has something to destroy
        NebulaOutputDesc desc{};
        NebulaOutputScreen screen{};
        Surface surface{};
        std::uint64_t serial = 0u;         // this output's, for the backend
        std::uint64_t surface_serial = 0u;  // the surface's, for the renderer
        std::uint64_t pictures = 0u;
    };
    // Under lock_.
    [[nodiscard]] Output* named(std::uint32_t output, std::uint64_t serial);
    void say(NebulaOutputEvent event);
    void say(std::uint32_t kind, std::uint32_t output, std::uint64_t value = 0u);
    void let_pointers_go(std::uint32_t output);
    // The output's end begins; true when the backend may destroy it at once.
    [[nodiscard]] bool begin_close(std::uint32_t output, Output& o);
    void refresh_any() noexcept;
    void wake() const noexcept {
        if (void (*const call)() noexcept = wake_.load(std::memory_order_acquire); call != nullptr) {
            call();
        }
    }

    mutable std::mutex lock_;
    std::condition_variable released_cv_;
    Backend* backend_ = nullptr;
    bool renders_ = false;
    std::array<Output, kOutputs> outputs_{};
    std::vector<NebulaOutputScreen> screens_;
    bool screens_known_ = false;
    std::uint64_t next_serial_ = 0u;
    std::deque<NebulaOutputEvent> events_;
    // The fingers and buttons down on each output, let go when it loses its surface or ends.
    struct Held {
        std::vector<NebulaOutputEvent> fingers;
        std::uint32_t buttons = 0u;
        bool inside = false, pen_near = false, pen_down = false;
        NebulaOutputEvent pen{};
    };
    std::array<Held, kOutputs> held_{};
    std::atomic<bool> any_{false};
    std::atomic<void (*)() noexcept> wake_{nullptr};
};

[[nodiscard]] Manager& outputs() noexcept;
// This system's, made at the first call; null where there is none (a build without NEBULA_DISPLAY_BACKEND).
[[nodiscard]] Backend* system_backend();

}  // namespace galaxy::display
