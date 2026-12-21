// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Which of Streamline's plugins a start loads, on either renderer (streamline_bridge.cpp, vk/streamline_vk.cpp), and
// whether its proxies stand in for the game's swap chain and queue. DLSS super resolution and Ray Reconstruction load
// whenever they are installed: the player switches them in the menu. Reflex low latency and the PCL latency markers
// load whenever installed too, on either renderer and with or without Frame Generation (A2.1): on Direct3D 12 Reflex sets
// the device's sleep mode (nothing stands in for the swap chain); on Vulkan it runs through VK_NV_low_latency2 on a swap
// chain made through Streamline's hooks, which the device takes for Reflex alone too (vk/streamline_vk.cpp). Each frame
// sleeps to its best start under the player's mode and marks its stages, microseconds a frame. DLSS
// Frame Generation (sl.dlss_g.dll with nvngx_dlssg.dll) loads only when the game starts with it chosen
// (RenderConfig::frame_generation 1, as the menu says: "it loads when the game starts with it on") and Reflex and PCL
// are there (it requires them). Loaded, it costs every frame whether it generates or not: its swap chain proxy stands
// between the game and the present (RT off measured 1165 frames a second with it loaded and idle, 1798 without).
// Without it the game's own swap chain and queue are used.

namespace galaxy::render::streamline_plugins {

struct Installed {
    bool dlss = false;     // sl.dlss.dll with nvngx_dlss.dll
    bool dlss_g = false;   // sl.dlss_g.dll with nvngx_dlssg.dll
    bool reflex = false;   // sl.reflex.dll
    bool pcl = false;      // sl.pcl.dll
    bool dlss_rr = false;  // sl.dlss_d.dll with nvngx_dlssd.dll
};

struct Load {
    bool dlss = false;
    bool dlss_g = false;
    bool reflex = false;
    bool pcl = false;
    bool dlss_rr = false;
    friend constexpr bool operator==(const Load&, const Load&) = default;
};

// RenderConfig::frame_generation: 0 off, 1 DLSS Frame Generation, 2 FSR 3's own (no Streamline plugin).
inline constexpr unsigned kFrameGenerationDlss = 1u;
[[nodiscard]] constexpr bool wants_dlss_g(unsigned frame_generation) noexcept { return frame_generation == kFrameGenerationDlss; }

// The plugins to load: DLSS always (it is why Streamline starts; its plugin is found by Streamline itself), Ray
// Reconstruction where installed, Reflex and PCL where installed (on either renderer, generating or not), Frame
// Generation only where chosen and it, Reflex and PCL installed.
enum class Api : unsigned char { D3D12, Vulkan };
[[nodiscard]] constexpr Load plugins_to_load(Api api, unsigned frame_generation, const Installed& installed) noexcept {
    Load load;
    load.dlss = true;
    load.dlss_rr = installed.dlss_rr;
    load.dlss_g = wants_dlss_g(frame_generation) && installed.dlss_g && installed.reflex && installed.pcl;
    (void)api;  // both renderers load the same plugins; Frame Generation's own needs differ in their files alone
    const bool latency = installed.reflex && installed.pcl;
    load.reflex = latency;
    load.pcl = latency;
    return load;
}

// Streamline's proxies interpose the swap chain and the queue whenever it starts (DLSS always loads): manual hooking
// needs the common plugin's presentCommon each frame, with or without Frame Generation (A-003).
[[nodiscard]] constexpr bool interposes_swap_chain(const Load& load) noexcept { return load.dlss; }

}  // namespace galaxy::render::streamline_plugins
