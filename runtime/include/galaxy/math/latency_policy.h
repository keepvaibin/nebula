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
// Markers run in every mode (Reflex's statistics and PCL read them with low latency off); the sleep only with it on.

#include <cstdint>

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
    }

    [[nodiscard]] LatencyVendor vendor() const noexcept { return vendor_; }
    [[nodiscard]] bool bound() const noexcept { return vendor_ != LatencyVendor::None; }
    [[nodiscard]] std::uint64_t frame() const noexcept { return frame_; }
    [[nodiscard]] LatencyMode applied() const noexcept { return applied_; }
    [[nodiscard]] bool open() const noexcept { return open_; }

    // The frame's start: the mode, the sleep, the simulation's start (once a frame: a second call before the present
    // changes nothing).
    void begin_frame(LatencyMode chosen, bool generating) noexcept {
        if (!bound() || open_) {
            return;
        }
        const LatencyMode wanted = latency_mode(chosen, generating);
        if (!applied_known_ || wanted != applied_) {
            if (backend_.set_mode(backend_.self, wanted)) {
                applied_ = wanted;
                applied_known_ = true;
            }
        }
        if (applied_known_ && applied_ != LatencyMode::Off) {
            backend_.sleep(backend_.self, frame_);
        }
        backend_.mark(backend_.self, frame_, LatencyStage::SimulationStart);
        open_ = true;
        input_marked_ = false;
    }

    // The frame's input read: marked once, inside an open frame.
    void input_sampled() noexcept {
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
    std::uint64_t frame_ = 0u;
};

}  // namespace galaxy::math
