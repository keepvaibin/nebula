// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// vendor_latency.h: the pacer AMD's and Intel's low latency share. The renderer's thread drives the frame and the game's
// marks the input read: one lock keeps the pacer whole between them.
#include "galaxy/render/vendor_latency.h"

#include "galaxy/render/present_clock.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/variable_refresh.h"

#include <mutex>

namespace galaxy::render::vendor_latency {

namespace {

std::mutex g_lock;
galaxy::math::LatencyPacer g_pacer;

}  // namespace

void bind(galaxy::math::LatencyVendor vendor, const galaxy::math::LatencyBackend& backend) noexcept {
    const std::lock_guard<std::mutex> lock(g_lock);
    g_pacer.bind(vendor, backend);
}

void unbind() noexcept {
    const std::lock_guard<std::mutex> lock(g_lock);
    g_pacer.unbind();
}

galaxy::math::LatencyVendor vendor() noexcept {
    const std::lock_guard<std::mutex> lock(g_lock);
    return g_pacer.vendor();
}

bool begin_frame(galaxy::math::LatencyMode chosen, bool generating) noexcept {
    return galaxy::math::begin_frame_apart(g_lock, g_pacer, chosen, generating, may_sleep(generating));
}

bool stage(galaxy::math::LatencyStage stage) noexcept {
    const std::lock_guard<std::mutex> lock(g_lock);
    if (!g_pacer.bound() || !g_pacer.open()) return false;
    g_pacer.stage(stage);
    return true;
}

void input_sampled() noexcept {
    const std::lock_guard<std::mutex> lock(g_lock);
    g_pacer.input_sampled();
}

bool marker(unsigned index) noexcept {
    const std::lock_guard<std::mutex> lock(g_lock);
    if (!g_pacer.bound()) return false;
    if (index != 0u && index <= static_cast<unsigned>(galaxy::math::LatencyStage::PresentEnd)) {
        g_pacer.stage(static_cast<galaxy::math::LatencyStage>(index));  // nothing outside a frame begin_frame opened
    }
    return true;
}

bool may_sleep(bool generating) noexcept {
    return galaxy::math::latency_sleeps(get_render_config().vsync_interval, g_variable_refresh.load(std::memory_order_relaxed), generating,
                                        g_step_paced.load(std::memory_order_relaxed));
}

bool sleep(bool generating) noexcept { return begin_frame(chosen_mode(), generating); }

galaxy::math::LatencyMode chosen_mode() noexcept {
    switch (get_render_config().chosen.reflex) {
    case ReflexMode::On: return galaxy::math::LatencyMode::On;
    case ReflexMode::Boost: return galaxy::math::LatencyMode::Boost;
    case ReflexMode::Off: break;
    }
    return galaxy::math::LatencyMode::Off;
}

const char* status_text(bool reflex) noexcept {
    if (reflex) return "NVIDIA Reflex is running (Off, On or On + Boost)";
    switch (vendor()) {
    case galaxy::math::LatencyVendor::AntiLag2: return "AMD Anti-Lag 2 is running (Off or On; Boost is On)";
    case galaxy::math::LatencyVendor::XeLL: return "Intel XeLL is running (Off or On; Boost is On)";
    case galaxy::math::LatencyVendor::Reflex:
    case galaxy::math::LatencyVendor::None: break;
    }
    return "Low latency needs NVIDIA Reflex, AMD Anti-Lag 2 or Intel XeLL for this GPU";
}

}  // namespace galaxy::render::vendor_latency
