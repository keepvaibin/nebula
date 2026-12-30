#include "galaxy/render/display_outputs.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <utility>

#include "luma_display.h"

namespace galaxy::display {
namespace {

static_assert(kOutputs == LUMA_DISPLAYS_MOST);
static_assert(int{NEBULA_OUTPUT_SECONDARY} == LUMA_DISPLAY_SECONDARY && int{NEBULA_OUTPUT_WINDOW} == LUMA_DISPLAY_WINDOW);
static_assert(int{NEBULA_OUTPUT_RESIZABLE} == LUMA_DISPLAY_RESIZABLE && int{NEBULA_OUTPUT_BORDERLESS} == LUMA_DISPLAY_BORDERLESS &&
              int{NEBULA_OUTPUT_ON_TOP} == LUMA_DISPLAY_ON_TOP);
static_assert(NEBULA_OUTPUT_NAME_MOST == LUMA_DISPLAY_TITLE_MOST);

[[nodiscard]] bool is_move(const NebulaOutputEvent& e) noexcept {
    return e.kind == LUMA_DISPLAY_EVENT_TOUCH_MOVE || e.kind == LUMA_DISPLAY_EVENT_PEN_MOVE ||
           e.kind == NEBULA_OUTPUT_EVENT_MOUSE_MOVE || e.kind == NEBULA_OUTPUT_EVENT_PEN_HOVER;
}

[[nodiscard]] bool is_pointer(std::uint32_t kind) noexcept {
    return kind >= LUMA_DISPLAY_EVENT_TOUCH_DOWN;
}

// The end of something the game must hear of, however full the queue is.
[[nodiscard]] bool is_end(std::uint32_t kind) noexcept {
    return kind == LUMA_DISPLAY_EVENT_CLOSED || kind == LUMA_DISPLAY_EVENT_SURFACE_LOST || kind == LUMA_DISPLAY_EVENT_TOUCH_UP ||
           kind == LUMA_DISPLAY_EVENT_MOUSE_UP || kind == LUMA_DISPLAY_EVENT_PEN_UP || kind == LUMA_DISPLAY_EVENT_DISCONNECTED;
}

[[nodiscard]] bool same_screen(const NebulaOutputScreen& a, const NebulaOutputScreen& b) noexcept {
    return a.id == b.id && a.width == b.width && a.height == b.height && a.hz == b.hz && a.dpi_scale == b.dpi_scale &&
           a.orientation == b.orientation && std::equal(std::begin(a.safe), std::end(a.safe), std::begin(b.safe));
}

[[nodiscard]] std::uint64_t packed(std::uint32_t width, std::uint32_t height) noexcept {
    return std::uint64_t{width} << 32u | height;
}

}  // namespace

Manager& outputs() noexcept {
    static Manager manager;
    return manager;
}

#if !defined(NEBULA_DISPLAY_BACKEND)
Backend* system_backend() {
    return nullptr;
}
#endif

void Manager::set_backend(Backend* backend, bool renders) noexcept {
    const std::lock_guard<std::mutex> lock(lock_);
    backend_ = backend;
    renders_ = renders;
}

void Manager::refresh_any() noexcept {
    any_.store(std::any_of(outputs_.begin(), outputs_.end(), [](const Output& o) { return o.phase != Phase::Free; }),
               std::memory_order_relaxed);
}

Manager::Output* Manager::named(std::uint32_t output, std::uint64_t serial) {
    if (output >= kOutputs || outputs_[output].phase == Phase::Free || outputs_[output].serial != serial) {
        return nullptr;
    }
    return &outputs_[output];
}

void Manager::say(NebulaOutputEvent event) {
    if (events_.size() >= kEventsKept && !is_end(event.kind)) {
        const auto old = std::find_if(events_.begin(), events_.end(), is_move);
        if (old != events_.end()) {
            events_.erase(old);
        } else if (events_.size() >= 2u * kEventsKept) {
            return;
        }
    }
    events_.push_back(event);
}

void Manager::say(std::uint32_t kind, std::uint32_t output, std::uint64_t value) {
    NebulaOutputEvent event{};
    event.kind = kind;
    event.output = output;
    event.value = value;
    say(event);
}

// ---- The game thread ----

std::uint32_t Manager::screens(NebulaOutputScreen* out, std::uint32_t capacity) {
    Backend* backend = nullptr;
    {
        const std::lock_guard<std::mutex> lock(lock_);
        backend = backend_;
        if (screens_known_ || backend == nullptr) {
            const auto count = static_cast<std::uint32_t>(screens_.size());
            std::copy_n(screens_.begin(), std::min(count, capacity), out);
            return count;
        }
    }
    // The first question: from here on the backend tells of every change.
    std::vector<NebulaOutputScreen> now = backend->screens(true);
    const std::lock_guard<std::mutex> lock(lock_);
    if (!screens_known_) {
        screens_known_ = true;
        screens_ = std::move(now);
    }
    const auto count = static_cast<std::uint32_t>(screens_.size());
    std::copy_n(screens_.begin(), std::min(count, capacity), out);
    return count;
}

std::int32_t Manager::open(const NebulaOutputDesc& desc) {
    (void)screens(nullptr, 0u);
    NebulaOutputDesc wanted = desc;
    NebulaOutputScreen screen{};
    Backend* backend = nullptr;
    std::uint32_t output = kOutputs;
    std::uint64_t serial = 0u;
    {
        const std::lock_guard<std::mutex> lock(lock_);
        backend = backend_;
        if (backend == nullptr || !renders_ || (desc.kind == NEBULA_OUTPUT_WINDOW && !backend->has_windows())) {
            return NEBULA_OUTPUT_NO_WINDOWS;
        }
        const bool second = desc.kind == NEBULA_OUTPUT_SECONDARY;
        const auto taken = [this](std::uint64_t id) {
            return std::any_of(outputs_.begin(), outputs_.end(), [id](const Output& o) {
                return o.phase != Phase::Free && o.phase != Phase::Closing && o.desc.kind == NEBULA_OUTPUT_SECONDARY && o.screen.id == id;
            });
        };
        const NebulaOutputScreen* found = nullptr;
        bool any_second = false;
        for (const NebulaOutputScreen& s : screens_) {
            if (desc.screen != 0u ? s.id != desc.screen : (s.primary != 0u) == second) {
                continue;
            }
            if (second && s.primary != 0u) {
                continue;  // the game's own is never given away
            }
            any_second = true;
            if (second && taken(s.id)) {
                continue;
            }
            found = &s;
            break;
        }
        if (found == nullptr) {
            return any_second ? NEBULA_OUTPUT_BUSY : NEBULA_OUTPUT_NO_SCREEN;
        }
        for (std::uint32_t i = 0; i < kOutputs && output == kOutputs; ++i) {
            output = outputs_[i].phase == Phase::Free ? i : kOutputs;
        }
        if (output == kOutputs) {
            return NEBULA_OUTPUT_MOST_OPEN;
        }
        screen = *found;
        wanted.screen = screen.id;
        wanted.title[NEBULA_OUTPUT_NAME_MOST - 1u] = '\0';
        if (wanted.width == 0u || wanted.height == 0u) {
            wanted.width = std::max(LUMA_DISPLAY_SIDE_LEAST, screen.width / 2u);
            wanted.height = std::max(LUMA_DISPLAY_SIDE_LEAST, screen.height / 2u);
        }
        Output& o = outputs_[output];
        o = Output{};
        o.phase = Phase::Opening;
        o.desc = wanted;
        o.screen = screen;
        o.made = true;
        serial = o.serial = ++next_serial_;
        held_[output] = Held{};
        refresh_any();
    }
    std::fprintf(stderr, "[display] output %u opens: %s %ux%u on \"%s\"\n", output,
                 wanted.kind == NEBULA_OUTPUT_SECONDARY ? "second screen" : "window",
                 wanted.kind == NEBULA_OUTPUT_SECONDARY ? screen.width : wanted.width,
                 wanted.kind == NEBULA_OUTPUT_SECONDARY ? screen.height : wanted.height, screen.name);
    backend->open(output, serial, wanted, screen);
    return static_cast<std::int32_t>(output);
}

bool Manager::begin_close(std::uint32_t output, Output& o) {
    o.phase = Phase::Closing;
    o.focused = false;
    held_[output] = Held{};
    if (o.drawn) {
        return false;  // released says when
    }
    const bool destroy = o.made;
    o = Output{};
    refresh_any();
    released_cv_.notify_all();
    return destroy;
}

void Manager::close(std::uint32_t output) {
    Backend* backend = nullptr;
    std::uint64_t serial = 0u;
    {
        const std::lock_guard<std::mutex> lock(lock_);
        if (output >= kOutputs || outputs_[output].phase == Phase::Free || outputs_[output].phase == Phase::Closing) {
            return;
        }
        // What still waits of it is nobody's now.
        std::erase_if(events_, [output](const NebulaOutputEvent& e) { return e.output == output; });
        serial = outputs_[output].serial;
        backend = begin_close(output, outputs_[output]) ? backend_ : nullptr;
    }
    std::fprintf(stderr, "[display] output %u closes\n", output);
    if (backend != nullptr) {
        backend->destroy(output, serial);
    }
    wake();
}

void Manager::close_all(std::uint32_t limit_ms) {
    for (std::uint32_t i = 0; i < kOutputs; ++i) {
        close(i);
    }
    std::unique_lock<std::mutex> lock(lock_);
    (void)released_cv_.wait_for(lock, std::chrono::milliseconds(limit_ms), [this] {
        return std::all_of(outputs_.begin(), outputs_.end(), [](const Output& o) { return o.phase == Phase::Free; });
    });
}

bool Manager::state(std::uint32_t output, NebulaOutputState& out) {
    const std::lock_guard<std::mutex> lock(lock_);
    if (output >= kOutputs || outputs_[output].phase == Phase::Free || outputs_[output].phase == Phase::Closing) {
        return false;
    }
    const Output& o = outputs_[output];
    out = NebulaOutputState{};
    out.kind = o.desc.kind;
    out.width = o.surface.width;
    out.height = o.surface.height;
    out.hz = o.screen.hz;
    out.dpi_scale = o.screen.dpi_scale;
    out.orientation = o.screen.orientation;
    if (o.desc.kind == NEBULA_OUTPUT_SECONDARY) {
        std::copy(std::begin(o.screen.safe), std::end(o.screen.safe), std::begin(out.safe));
    }
    out.showing = o.phase == Phase::Live && !o.hidden ? 1u : 0u;
    out.focused = o.focused ? 1u : 0u;
    out.screen = o.screen.id;
    out.pictures = o.pictures;
    return true;
}

bool Manager::change(std::uint32_t output, const NebulaOutputDesc& desc) {
    Backend* backend = nullptr;
    NebulaOutputDesc wanted{};
    std::uint64_t serial = 0u;
    {
        const std::lock_guard<std::mutex> lock(lock_);
        if (output >= kOutputs || outputs_[output].phase == Phase::Free || outputs_[output].phase == Phase::Closing ||
            outputs_[output].desc.kind != NEBULA_OUTPUT_WINDOW) {
            return false;
        }
        Output& o = outputs_[output];
        wanted = desc;
        wanted.kind = o.desc.kind;
        wanted.screen = o.desc.screen;
        wanted.title[NEBULA_OUTPUT_NAME_MOST - 1u] = '\0';
        o.desc = wanted;
        serial = o.serial;
        backend = backend_;
    }
    backend->change(output, serial, wanted);
    return true;
}

bool Manager::take_event(NebulaOutputEvent& out) {
    const std::lock_guard<std::mutex> lock(lock_);
    if (events_.empty()) {
        return false;
    }
    out = events_.front();
    events_.pop_front();
    return true;
}

// ---- The render thread ----

bool Manager::target(std::uint32_t output, Target& out) const {
    const std::lock_guard<std::mutex> lock(lock_);
    if (output >= kOutputs || outputs_[output].phase != Phase::Live || outputs_[output].hidden ||
        outputs_[output].surface.width == 0u || outputs_[output].surface.height == 0u) {
        return false;
    }
    const Output& o = outputs_[output];
    out = {o.surface, output, o.surface_serial};
    const_cast<Output&>(o).drawn = true;
    return true;
}

std::uint64_t Manager::to_release(std::uint32_t output) const {
    const std::lock_guard<std::mutex> lock(lock_);
    const Output& o = outputs_[output];
    return o.drawn && (o.phase == Phase::Closing || o.phase == Phase::Lost) ? o.surface_serial : 0u;
}

void Manager::released(std::uint32_t output, std::uint64_t serial) {
    Backend* backend = nullptr;
    std::uint64_t backend_serial = 0u;
    {
        const std::lock_guard<std::mutex> lock(lock_);
        Output& o = outputs_[output];
        if (o.phase == Phase::Free || o.surface_serial != serial) {
            return;
        }
        o.drawn = false;
        if (o.phase == Phase::Closing) {
            backend_serial = o.serial;
            backend = o.made ? backend_ : nullptr;
            o = Output{};
            refresh_any();
        }
        released_cv_.notify_all();
    }
    if (backend != nullptr) {
        backend->destroy(output, backend_serial);
    }
}

void Manager::presented(std::uint32_t output, std::uint64_t serial) noexcept {
    const std::lock_guard<std::mutex> lock(lock_);
    if (outputs_[output].phase == Phase::Live && outputs_[output].surface_serial == serial) {
        ++outputs_[output].pictures;
    }
}

// ---- The backend ----

void Manager::screens_changed(std::vector<NebulaOutputScreen> now) {
    const std::lock_guard<std::mutex> lock(lock_);
    const std::vector<NebulaOutputScreen> before = std::exchange(screens_, std::move(now));
    screens_known_ = true;
    const auto has = [](const std::vector<NebulaOutputScreen>& all, std::uint64_t id) {
        return std::any_of(all.begin(), all.end(), [id](const NebulaOutputScreen& s) { return s.id == id; });
    };
    for (const NebulaOutputScreen& s : before) {
        if (!has(screens_, s.id)) {
            say(LUMA_DISPLAY_EVENT_DISCONNECTED, kOutputs, s.id);
        }
    }
    for (const NebulaOutputScreen& s : screens_) {
        if (!has(before, s.id)) {
            say(LUMA_DISPLAY_EVENT_CONNECTED, kOutputs, s.id);
        }
    }
}

void Manager::surface_ready(std::uint32_t output, std::uint64_t serial, const Surface& surface, const NebulaOutputScreen& screen) {
    Backend* backend = nullptr;
    {
        const std::lock_guard<std::mutex> lock(lock_);
        Output* const o = named(output, serial);
        if (o == nullptr) {
            // Closed while it was made.
            backend = backend_;
        } else if (o->phase != Phase::Closing) {
            o->phase = Phase::Live;
            o->hidden = false;
            o->surface = surface;
            o->screen = screen;
            o->surface_serial = ++next_serial_;
            // What the renderer holds of the surface before is under another serial: it lets go of that by itself as it
            // meets the new one.
            say(LUMA_DISPLAY_EVENT_SURFACE_RESTORED, output);
            say(LUMA_DISPLAY_EVENT_RESIZED, output, packed(surface.width, surface.height));
        }
    }
    if (backend != nullptr) {
        backend->destroy(output, serial);
    }
}

void Manager::failed(std::uint32_t output, std::uint64_t serial) {
    const std::lock_guard<std::mutex> lock(lock_);
    Output* const o = named(output, serial);
    if (o == nullptr || o->phase == Phase::Closing) {
        return;
    }
    o->made = false;
    (void)begin_close(output, *o);
    say(LUMA_DISPLAY_EVENT_CLOSED, output);
    std::fprintf(stderr, "[display] output %u could not be made\n", output);
}

void Manager::resized(std::uint32_t output, std::uint64_t serial, std::uint32_t width, std::uint32_t height) {
    const std::lock_guard<std::mutex> lock(lock_);
    Output* const o = named(output, serial);
    if (o == nullptr || o->phase != Phase::Live || (o->surface.width == width && o->surface.height == height)) {
        return;
    }
    o->surface.width = width;
    o->surface.height = height;
    if (width == 0u || height == 0u) {
        return;  // minimized: hidden says the rest
    }
    // A drag resizes many times a step: the newest size is the one told.
    for (NebulaOutputEvent& e : events_) {
        if (e.kind == LUMA_DISPLAY_EVENT_RESIZED && e.output == output) {
            e.value = packed(width, height);
            return;
        }
    }
    say(LUMA_DISPLAY_EVENT_RESIZED, output, packed(width, height));
}

void Manager::moved(std::uint32_t output, std::uint64_t serial, const NebulaOutputScreen& screen) {
    const std::lock_guard<std::mutex> lock(lock_);
    Output* const o = named(output, serial);
    if (o == nullptr || o->phase == Phase::Closing || same_screen(o->screen, screen)) {
        return;
    }
    const bool look = o->screen.dpi_scale != screen.dpi_scale || o->screen.orientation != screen.orientation;
    o->screen = screen;
    if (look && o->phase == Phase::Live) {
        say(LUMA_DISPLAY_EVENT_RESIZED, output, packed(o->surface.width, o->surface.height));
    }
}

void Manager::let_pointers_go(std::uint32_t output) {
    Held held = std::exchange(held_[output], Held{});
    for (NebulaOutputEvent finger : held.fingers) {
        finger.kind = LUMA_DISPLAY_EVENT_TOUCH_UP;
        finger.flags = NEBULA_OUTPUT_POINTER_CANCELLED;
        say(finger);
    }
    for (std::uint32_t button = 1u; button <= LUMA_DISPLAY_BUTTON_FORWARD; button <<= 1u) {
        if ((held.buttons & button) != 0u) {
            held.buttons &= ~button;
            NebulaOutputEvent up{};
            up.kind = LUMA_DISPLAY_EVENT_MOUSE_UP;
            up.output = output;
            up.value = button;
            up.buttons = held.buttons;
            up.flags = NEBULA_OUTPUT_POINTER_CANCELLED;
            say(up);
        }
    }
    if (held.inside) {
        NebulaOutputEvent out{};
        out.kind = NEBULA_OUTPUT_EVENT_MOUSE_MOVE;
        out.output = output;
        say(out);
    }
    if (held.pen_down) {
        held.pen.kind = LUMA_DISPLAY_EVENT_PEN_UP;
        held.pen.flags = NEBULA_OUTPUT_POINTER_CANCELLED;
        say(held.pen);
    } else if (held.pen_near) {
        NebulaOutputEvent out{};
        out.kind = NEBULA_OUTPUT_EVENT_PEN_HOVER;
        out.output = output;
        say(out);
    }
}

void Manager::hidden(std::uint32_t output, std::uint64_t serial, bool is) {
    const std::lock_guard<std::mutex> lock(lock_);
    Output* const o = named(output, serial);
    if (o == nullptr || o->phase != Phase::Live || o->hidden == is) {
        return;
    }
    o->hidden = is;
    if (is) {
        let_pointers_go(output);
    }
    say(is ? LUMA_DISPLAY_EVENT_SURFACE_LOST : LUMA_DISPLAY_EVENT_SURFACE_RESTORED, output);
}

void Manager::surface_lost(std::uint32_t output, std::uint64_t serial, std::uint32_t limit_ms) {
    std::unique_lock<std::mutex> lock(lock_);
    Output* const o = named(output, serial);
    if (o == nullptr || (o->phase != Phase::Live && o->phase != Phase::Closing)) {
        return;
    }
    const std::uint64_t surface = o->surface_serial;
    if (o->phase == Phase::Live) {
        const bool told = o->hidden;
        o->phase = Phase::Lost;
        o->hidden = false;
        let_pointers_go(output);
        if (!told) {
            say(LUMA_DISPLAY_EVENT_SURFACE_LOST, output);
        }
        lock.unlock();
        wake();
        lock.lock();
    }
    if (limit_ms != 0u) {
        (void)released_cv_.wait_for(lock, std::chrono::milliseconds(limit_ms), [&] {
            const Output& now = outputs_[output];
            return now.serial != serial || now.surface_serial != surface || !now.drawn;
        });
    }
}

void Manager::closed_by_player(std::uint32_t output, std::uint64_t serial) {
    Backend* backend = nullptr;
    {
        const std::lock_guard<std::mutex> lock(lock_);
        Output* const o = named(output, serial);
        if (o == nullptr || o->phase == Phase::Closing) {
            return;
        }
        let_pointers_go(output);
        backend = begin_close(output, *o) ? backend_ : nullptr;
        say(LUMA_DISPLAY_EVENT_CLOSED, output);
    }
    std::fprintf(stderr, "[display] output %u closed by the player\n", output);
    if (backend != nullptr) {
        backend->destroy(output, serial);
    }
    wake();
}

void Manager::focus(std::uint32_t output, std::uint64_t serial, bool has) {
    const std::lock_guard<std::mutex> lock(lock_);
    Output* const o = named(output, serial);
    if (o == nullptr || o->phase == Phase::Closing || o->focused == has) {
        return;
    }
    o->focused = has;
    say(LUMA_DISPLAY_EVENT_FOCUS_CHANGED, output, has ? 1u : 0u);
}

void Manager::inject(const NebulaOutputEvent& event) {
    std::uint64_t serial = 0u;
    {
        const std::lock_guard<std::mutex> lock(lock_);
        if (event.output >= kOutputs) {
            return;
        }
        serial = outputs_[event.output].serial;
    }
    pointer(event.output, serial, event);
}

void Manager::pointer(std::uint32_t output, std::uint64_t serial, NebulaOutputEvent event) {
    const std::lock_guard<std::mutex> lock(lock_);
    Output* const o = named(output, serial);
    if (o == nullptr || o->phase != Phase::Live || !is_pointer(event.kind)) {
        return;
    }
    event.output = output;
    Held& held = held_[output];
    const auto finger = std::find_if(held.fingers.begin(), held.fingers.end(),
                                     [&](const NebulaOutputEvent& f) { return f.finger == event.finger; });
    switch (event.kind) {
    case LUMA_DISPLAY_EVENT_TOUCH_DOWN:
        if (finger != held.fingers.end() || held.fingers.size() >= LUMA_DISPLAY_TOUCHES_MOST) {
            return;  // an eleventh finger is nobody's, down to up
        }
        held.fingers.push_back(event);
        break;
    case LUMA_DISPLAY_EVENT_TOUCH_MOVE:
        if (finger == held.fingers.end()) {
            return;
        }
        *finger = event;
        break;
    case LUMA_DISPLAY_EVENT_TOUCH_UP:
        if (finger == held.fingers.end()) {
            return;
        }
        held.fingers.erase(finger);
        break;
    case LUMA_DISPLAY_EVENT_MOUSE_DOWN:
        held.buttons |= static_cast<std::uint32_t>(event.value);
        held.inside = true;
        break;
    case LUMA_DISPLAY_EVENT_MOUSE_UP:
        if ((held.buttons & static_cast<std::uint32_t>(event.value)) == 0u) {
            return;  // pressed elsewhere
        }
        held.buttons &= ~static_cast<std::uint32_t>(event.value);
        break;
    case NEBULA_OUTPUT_EVENT_MOUSE_MOVE:
        held.inside = (event.flags & NEBULA_OUTPUT_POINTER_INSIDE) != 0u;
        break;
    case LUMA_DISPLAY_EVENT_PEN_DOWN:
        held.pen_down = held.pen_near = true;
        held.pen = event;
        break;
    case LUMA_DISPLAY_EVENT_PEN_MOVE:
        if (!held.pen_down) {
            return;
        }
        held.pen = event;
        break;
    case LUMA_DISPLAY_EVENT_PEN_UP:
        if (!held.pen_down) {
            return;
        }
        held.pen_down = false;
        break;
    case NEBULA_OUTPUT_EVENT_PEN_HOVER:
        held.pen_near = (event.flags & NEBULA_OUTPUT_POINTER_INSIDE) != 0u;
        break;
    default:
        break;
    }
    if ((event.kind >= LUMA_DISPLAY_EVENT_MOUSE_DOWN && event.kind <= LUMA_DISPLAY_EVENT_MOUSE_WHEEL) || event.kind == NEBULA_OUTPUT_EVENT_MOUSE_MOVE) {
        event.buttons = held.buttons;
    }
    // The same pointer's move still waiting, with nothing else of this output after it but other pointers' moves.
    if (is_move(event) || event.kind == LUMA_DISPLAY_EVENT_MOUSE_WHEEL) {
        for (auto e = events_.rbegin(); e != events_.rend(); ++e) {
            if (e->output != output) {
                continue;
            }
            if (e->kind == event.kind && e->finger == event.finger) {
                event.wheel_x += e->kind == LUMA_DISPLAY_EVENT_MOUSE_WHEEL ? e->wheel_x : 0.0f;
                event.wheel_y += e->kind == LUMA_DISPLAY_EVENT_MOUSE_WHEEL ? e->wheel_y : 0.0f;
                *e = event;
                return;
            }
            if (!is_move(*e)) {
                break;
            }
        }
    }
    say(event);
}

std::uint32_t Manager::output_of(const void* native, std::uint64_t& serial) const {
    if (!any() || native == nullptr) {
        return kOutputs;
    }
    const std::lock_guard<std::mutex> lock(lock_);
    for (std::uint32_t i = 0; i < kOutputs; ++i) {
        if (outputs_[i].phase != Phase::Free && outputs_[i].surface.native == native) {
            serial = outputs_[i].serial;
            return i;
        }
    }
    return kOutputs;
}

}  // namespace galaxy::display
