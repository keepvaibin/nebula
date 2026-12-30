// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Low latency on any GPU (A2.1): the mode a frame runs, which vendor's low latency drives it, and the frame's order of
// calls to it. One pacer drives NVIDIA Reflex (Streamline: streamline_bridge.cpp, vk/streamline_vk.cpp), AMD Anti-Lag 2
// and Intel XeLL alike through a table of three functions, each loaded at run time from the vendor's own module where it
// is installed (none is linked: a PC without one starts as before).
//
// The frame's order, the same for every vendor:
//   begin_frame: the chosen mode applied when it changed (Off, On, Boost; Frame Generation needs low latency, so with it
//                generating Off runs as On), then the just-in-time sleep (the vendor waits until the frame's best start,
//                so input is read as late as the GPU allows) and the simulation-start marker right after it;
//   input_sampled: the input read of this frame (the pad, the mouse, the motion sensors), once a frame;
//   stage: simulation end, render submit start and end, present start; present end closes the frame.
// The renderer's thread drives the frame and the game's marks its input read, under one lock. The sleep is outside it
// (begin_frame_apart): held through it, the game's thread waited out the renderer's sleep at its input read, its step came
// up to a refresh late and the next pictures with it.
// Markers run in every mode (Reflex's statistics and PCL read them with low latency off); the sleep only with it on.

#include <cstdint>
#include <mutex>

namespace galaxy::math {

enum class LatencyMode : std::uint8_t { Off, On, Boost };

enum class LatencyStage : std::uint8_t {
    SimulationStart,
    SimulationEnd,
    RenderSubmitStart,
    RenderSubmitEnd,
    PresentStart,
    PresentEnd,
    InputSample,
};

// The mode a frame runs: the player's, at least On while frames are generated (generation adds a frame of latency that
// only low latency takes back; every vendor's frame generation requires it).
[[nodiscard]] constexpr LatencyMode latency_mode(LatencyMode chosen, bool generating) noexcept {
    return generating && chosen == LatencyMode::Off ? LatencyMode::On : chosen;
}

enum class LatencyVendor : std::uint8_t { None, Reflex, AntiLag2, XeLL };

inline constexpr std::uint32_t kPciNvidia = 0x10DEu;
inline constexpr std::uint32_t kPciAmd = 0x1002u;
inline constexpr std::uint32_t kPciIntel = 0x8086u;

// The adapter's own vendor's low latency where it loaded: Reflex on NVIDIA, Anti-Lag 2 on AMD, XeLL on Intel. None on
// another adapter or when its module is not installed (another vendor's never drives an adapter it was not made for).
[[nodiscard]] constexpr LatencyVendor latency_vendor(std::uint32_t pci_vendor, bool reflex, bool anti_lag2, bool xell) noexcept {
    if (pci_vendor == kPciNvidia && reflex) return LatencyVendor::Reflex;
    if (pci_vendor == kPciAmd && anti_lag2) return LatencyVendor::AntiLag2;
    if (pci_vendor == kPciIntel && xell) return LatencyVendor::XeLL;
    return LatencyVendor::None;
}

[[nodiscard]] constexpr const char* latency_vendor_name(LatencyVendor vendor) noexcept {
    switch (vendor) {
    case LatencyVendor::Reflex: return "NVIDIA Reflex";
    case LatencyVendor::AntiLag2: return "AMD Anti-Lag 2";
    case LatencyVendor::XeLL: return "Intel XeLL";
    case LatencyVendor::None: break;
    }
    return "none";
}

// One vendor's low latency: set_mode applies a mode (false: refused, tried again next frame), sleep waits for the
// frame's best start, mark records a stage of a frame. frame counts presented frames from 0.
struct LatencyBackend {
    void* self = nullptr;
    bool (*set_mode)(void* self, LatencyMode mode) = nullptr;
    void (*sleep)(void* self, std::uint64_t frame) = nullptr;
    void (*mark)(void* self, std::uint64_t frame, LatencyStage stage) = nullptr;

    [[nodiscard]] bool complete() const noexcept { return set_mode != nullptr && sleep != nullptr && mark != nullptr; }
};

class LatencyPacer {
public:
    // Drives `backend` from the next frame on (an incomplete table drives nothing).
    void bind(LatencyVendor vendor, const LatencyBackend& backend) noexcept {
        if (vendor == LatencyVendor::None || !backend.complete()) {
            unbind();
            return;
        }
        vendor_ = vendor;
        backend_ = backend;
        applied_known_ = false;
    }

    void unbind() noexcept {
        vendor_ = LatencyVendor::None;
        backend_ = {};
        applied_known_ = false;
        open_ = false;
        starting_ = false;
    }

    [[nodiscard]] LatencyVendor vendor() const noexcept { return vendor_; }
    [[nodiscard]] bool bound() const noexcept { return vendor_ != LatencyVendor::None; }
    [[nodiscard]] std::uint64_t frame() const noexcept { return frame_; }
    [[nodiscard]] LatencyMode applied() const noexcept { return applied_; }
    [[nodiscard]] bool open() const noexcept { return open_; }

    // The vendor's sleep of a frame whose start was prepared; nothing where the frame has none.
    struct Sleep {
        void (*call)(void* self, std::uint64_t frame) = nullptr;
        void* self = nullptr;
        std::uint64_t frame = 0u;
        void operator()() const noexcept {
            if (call != nullptr) call(self, frame);
        }
    };

    // The frame's start: the mode, the sleep, the simulation's start (once a frame: a second call before the present
    // changes nothing). `may_sleep`: false where the game's step clock holds the frame's start already.
    void begin_frame(LatencyMode chosen, bool generating, bool may_sleep = true) noexcept {
        const Sleep sleep = prepare(chosen, generating, may_sleep);
        sleep();
        start();
    }

    // Its first half: the mode, and the sleep the caller makes before start().
    [[nodiscard]] Sleep prepare(LatencyMode chosen, bool generating, bool may_sleep) noexcept {
        if (!bound() || open_) {
            return {};
        }
        starting_ = true;
        input_early_ = false;
        const LatencyMode wanted = latency_mode(chosen, generating);
        if (!applied_known_ || wanted != applied_) {
            if (backend_.set_mode(backend_.self, wanted)) {
                applied_ = wanted;
                applied_known_ = true;
            }
        }
        return applied_known_ && applied_ != LatencyMode::Off && may_sleep ? Sleep{backend_.sleep, backend_.self, frame_} : Sleep{};
    }

    // Its second half: the simulation's start, and an input read that came during the sleep.
    void start() noexcept {
        if (!bound() || open_ || !starting_) {
            return;
        }
        starting_ = false;
        backend_.mark(backend_.self, frame_, LatencyStage::SimulationStart);
        open_ = true;
        input_marked_ = false;
        if (input_early_) {
            input_sampled();
        }
    }

    // The frame's input read: marked once, inside an open frame.
    void input_sampled() noexcept {
        input_early_ = starting_;
        if (!bound() || !open_ || input_marked_) {
            return;
        }
        backend_.mark(backend_.self, frame_, LatencyStage::InputSample);
        input_marked_ = true;
    }

    // A later stage of the open frame; present end closes it and counts it.
    void stage(LatencyStage stage) noexcept {
        if (!bound() || !open_ || stage == LatencyStage::SimulationStart || stage == LatencyStage::InputSample) {
            return;
        }
        backend_.mark(backend_.self, frame_, stage);
        if (stage == LatencyStage::PresentEnd) {
            open_ = false;
            ++frame_;
        }
    }

private:
    LatencyVendor vendor_ = LatencyVendor::None;
    LatencyBackend backend_{};
    LatencyMode applied_ = LatencyMode::Off;
    bool applied_known_ = false;
    bool open_ = false;
    bool input_marked_ = false;
    bool starting_ = false;     // between prepare and start: the sleep
    bool input_early_ = false;  // the input was read in it
    std::uint64_t frame_ = 0u;
};

// A frame's start on a pacer that other threads mark under `lock`: the sleep is made with the lock let go. False when no
// vendor is bound.
template <class Lock>
bool begin_frame_apart(Lock& lock, LatencyPacer& pacer, LatencyMode chosen, bool generating, bool may_sleep) noexcept {
    LatencyPacer::Sleep sleep;
    {
        const std::lock_guard<Lock> held(lock);
        if (!pacer.bound()) {
            return false;
        }
        sleep = pacer.prepare(chosen, generating, may_sleep);
    }
    sleep();
    const std::lock_guard<Lock> held(lock);
    pacer.start();
    return true;
}

// Whether the vendor may sleep at a frame's start. Not while the game's own step clock holds the start of the frame on a
// display of a fixed refresh with VSync (`paced`: the steps are locked to its refreshes and their work fits): the queue is
// empty then, so the sleep has no latency to take, and slept beside the step's own wait the picture missed its refresh.
// Pictures the driver makes itself (frame generation) are paced by the vendor's sleep: it stays.
[[nodiscard]] constexpr bool latency_sleeps(unsigned vsync_interval, bool variable_refresh, bool generating, bool paced) noexcept {
    return generating || vsync_interval == 0u || variable_refresh || !paced;
}

}  // namespace galaxy::math
