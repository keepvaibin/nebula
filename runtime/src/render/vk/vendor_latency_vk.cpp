// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// vendor_latency.h on Vulkan: AMD Anti-Lag 2 through VK_AMD_anti_lag (enabled by vk_context.cpp where the driver has it).
// vkAntiLagUpdateAMD at the input stage waits for the frame's best start; at the present stage it tells the driver the
// frame is about to be shown. Intel's XeLL has no Vulkan form: an Intel adapter on Vulkan runs without low latency.
#include "galaxy/render/vendor_latency.h"

#include <volk.h>

#include <iostream>

namespace galaxy::render::vendor_latency {

namespace {

using galaxy::math::LatencyMode;
using galaxy::math::LatencyStage;
using galaxy::math::LatencyVendor;

struct AntiLagVk {
    VkDevice device = VK_NULL_HANDLE;
    PFN_vkAntiLagUpdateAMD update = nullptr;
    bool on = false;
};
AntiLagVk g_anti_lag;

void update(const AntiLagVk& a, VkAntiLagModeAMD mode, const VkAntiLagPresentationInfoAMD* stage) {
    VkAntiLagDataAMD data{VK_STRUCTURE_TYPE_ANTI_LAG_DATA_AMD};
    data.mode = mode;
    data.maxFPS = 0u;  // no cap: the game's own frame rate setting caps
    data.pPresentationInfo = stage;
    a.update(a.device, &data);
}

bool set_mode(void* self, LatencyMode mode) {
    auto* a = static_cast<AntiLagVk*>(self);
    a->on = mode != LatencyMode::Off;  // Boost runs as On: Anti-Lag 2 has none
    if (!a->on) {
        update(*a, VK_ANTI_LAG_MODE_OFF_AMD, nullptr);
    }
    std::cerr << "[latency] AMD Anti-Lag 2 " << (a->on ? "on" : "off") << '\n';
    return true;
}

void sleep_frame(void* self, std::uint64_t frame) {
    const auto* a = static_cast<AntiLagVk*>(self);
    VkAntiLagPresentationInfoAMD stage{VK_STRUCTURE_TYPE_ANTI_LAG_PRESENTATION_INFO_AMD};
    stage.stage = VK_ANTI_LAG_STAGE_INPUT_AMD;
    stage.frameIndex = frame;
    update(*a, VK_ANTI_LAG_MODE_ON_AMD, &stage);
}

void mark(void* self, std::uint64_t frame, LatencyStage stage_of) {
    const auto* a = static_cast<AntiLagVk*>(self);
    if (!a->on || stage_of != LatencyStage::PresentStart) {
        return;  // the driver takes the input stage (the sleep) and the present stage alone
    }
    VkAntiLagPresentationInfoAMD stage{VK_STRUCTURE_TYPE_ANTI_LAG_PRESENTATION_INFO_AMD};
    stage.stage = VK_ANTI_LAG_STAGE_PRESENT_AMD;
    stage.frameIndex = frame;
    update(*a, VK_ANTI_LAG_MODE_ON_AMD, &stage);
}

}  // namespace

bool attach_vulkan(void* device, std::uint32_t pci_vendor, bool anti_lag_enabled) noexcept {
    detach_vulkan();
    const auto vk_device = static_cast<VkDevice>(device);
    if (vk_device == VK_NULL_HANDLE || galaxy::math::latency_vendor(pci_vendor, false, anti_lag_enabled, false) != LatencyVendor::AntiLag2) {
        if (pci_vendor == galaxy::math::kPciAmd) {
            std::cerr << "[latency] AMD Anti-Lag 2: this driver has no VK_AMD_anti_lag\n";
        }
        return false;
    }
    const auto fn = reinterpret_cast<PFN_vkAntiLagUpdateAMD>(vkGetDeviceProcAddr(vk_device, "vkAntiLagUpdateAMD"));
    if (fn == nullptr) {
        std::cerr << "[latency] AMD Anti-Lag 2: vkAntiLagUpdateAMD is missing\n";
        return false;
    }
    g_anti_lag = AntiLagVk{vk_device, fn, false};
    bind(LatencyVendor::AntiLag2, galaxy::math::LatencyBackend{&g_anti_lag, &set_mode, &sleep_frame, &mark});
    std::cerr << "[latency] AMD Anti-Lag 2 ready\n";
    return true;
}

void detach_vulkan() noexcept {
    if (g_anti_lag.device != VK_NULL_HANDLE) {
        unbind();
        update(g_anti_lag, VK_ANTI_LAG_MODE_OFF_AMD, nullptr);
        g_anti_lag = AntiLagVk{};
    }
}

}  // namespace galaxy::render::vendor_latency
