// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Low latency on AMD and Intel adapters (A2.1, galaxy/math/latency_policy.h): AMD Anti-Lag 2 and Intel XeLL as vendors
// of the one pacer, beside NVIDIA Reflex, which Streamline binds (streamline_bridge.cpp, vk/streamline_vk.cpp). The
// adapter's PCI vendor picks which: Anti-Lag 2 on AMD (Direct3D 12: the AMD driver's own amdxc64.dll; Vulkan:
// VK_AMD_anti_lag), XeLL on Intel (Direct3D 12 alone: libxell.dll from the XeSS folder, its signature checked). Neither
// is linked: each is found at run time, and an adapter without its vendor's module runs as before, with no low latency
// and no error.
//
// The renderer calls the same four places for every vendor: begin_frame before the frame reads its input (the vendor's
// sleep, then the simulation's start), input_sampled when the pads are read, stage at each later point, unbind before
// the device goes. Streamline's markers and sleep fall through to here when Reflex is not bound
// (streamline::marker, streamline::reflex_sleep).

#include "galaxy/math/latency_policy.h"

#include <cstdint>

namespace galaxy::render::vendor_latency {

// Drives `backend` as `vendor` from the next frame on; None or an incomplete table unbinds. Any thread.
void bind(galaxy::math::LatencyVendor vendor, const galaxy::math::LatencyBackend& backend) noexcept;
void unbind() noexcept;
[[nodiscard]] galaxy::math::LatencyVendor vendor() noexcept;
[[nodiscard]] inline bool bound() noexcept { return vendor() != galaxy::math::LatencyVendor::None; }

// The frame's start under the player's mode (RenderConfig::chosen.reflex: Off, On, Boost); false when no vendor is
// bound here.
bool begin_frame(galaxy::math::LatencyMode chosen, bool generating) noexcept;
// A later stage of the frame begin_frame opened; false when none is open here.
bool stage(galaxy::math::LatencyStage stage) noexcept;
// The frame's input read (the host's pads): marked once a frame.
void input_sampled() noexcept;
// Streamline's marker `index` (streamline::Marker: simulation start to present end, in LatencyStage's order) when Reflex
// is not bound: the simulation's start is begin_frame's own, every later one a stage. False when no vendor is bound here.
bool marker(unsigned index) noexcept;
// Streamline's sleep when Reflex is not bound: begin_frame under the player's mode. False when no vendor is bound here.
bool sleep(bool generating) noexcept;
// Whether a vendor's low latency (Reflex too) may sleep at this frame's start: not while the game's step clock holds it on a
// fixed display with VSync (galaxy/math/latency_policy.h latency_sleeps).
[[nodiscard]] bool may_sleep(bool generating) noexcept;
// The player's mode from the config (Off, On, Boost), as every vendor reads it.
[[nodiscard]] galaxy::math::LatencyMode chosen_mode() noexcept;

// What the Graphics page and the System page say of the adapter's low latency: the vendor's name and its modes, or why
// there is none. `reflex`: Streamline's Reflex runs.
[[nodiscard]] const char* status_text(bool reflex) noexcept;

// Vulkan (`device`: the renderer's VkDevice): Anti-Lag 2 on an AMD adapter (`pci_vendor`: VkPhysicalDeviceProperties::
// vendorID) whose device was made with VK_AMD_anti_lag (`anti_lag_enabled`: vk::Context::anti_lag). True when bound.
// detach_vulkan before the device is destroyed.
bool attach_vulkan(void* device, std::uint32_t pci_vendor, bool anti_lag_enabled) noexcept;
void detach_vulkan() noexcept;

#if defined(_WIN32)
// Direct3D 12 (`device`: an ID3D12Device*, the renderer's own, not Streamline's proxy): Anti-Lag 2 on an AMD adapter, XeLL
// on an Intel one (`pci_vendor`: DXGI_ADAPTER_DESC1::VendorId). Nothing on another adapter. True when one is bound.
// detach_d3d12 before the device is released.
bool attach_d3d12(void* device, std::uint32_t pci_vendor) noexcept;
void detach_d3d12() noexcept;
#endif

}  // namespace galaxy::render::vendor_latency
