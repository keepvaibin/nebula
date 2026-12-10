// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "galaxy/ui/settings_model.h"
#include <array>

namespace galaxy::ui {

struct TexturePackSummary {
    std::uint64_t textures = 0;
    std::uint64_t levels = 0;
    bool indexed = false;
    std::vector<std::string> dolphin;  // tex1_ files outside the mods (not converted)
    std::vector<std::string> unknown;  // files naming none of the game's textures
};

struct GraphicsPageState {
    std::vector<unsigned> upscalers;
    unsigned render_percent = 100;
    bool dlss_supported = false;
    bool dlss_installed = false;
    bool xess_supported = false;
    bool xess_installed = false;
    bool temporal_upscaling = false;
    bool spatial_upscaling = false;
    bool curved_surfaces_offered = false;
    bool dynamic_resolution_offered = false;
    bool ray_tracing_offered = false;  // the device can trace (ray_tracing_offered())
    bool ray_reconstruction_offered = false;  // DLSS Ray Reconstruction is installed and supported
    bool nrd_offered = false;                 // this build holds NRD (rt/rt_denoiser.h DenoiserCaps::nrd_built)
    // The most MSAA samples the renderer's scene target takes (RenderFeatureCaps::msaa_max_samples), 1 for none: the
    // MSAA row offers no more. 8 before a renderer reports one.
    unsigned msaa_max_samples = 8;
    // Why an upscaler the list holds cannot run on this device (the UPSCALING row's "(NEEDS ...)", P-362), by
    // RenderConfig::upscaler; null where it runs.
    std::array<const char*, 7> upscaler_needs{};
    bool folders_open = true;  // the platform shows a folder's files (host_window::folders_open)
    double measured_fps = 0;
    // The pictures have missed their slots for a sustained time with the resolution as low as it goes (the picture
    // arbiter, present_clock.h g_target_missed): TARGET FRAME RATE says what to change.
    bool target_missed = false;
    FrameRateCaps frame_rates;
    std::string anti_aliasing_text;
    TexturePackSummary texture_packs;
};

enum class GraphicsFolder { TextureDumps, Movies };

// The host outlives the rows and supplies device facts and desktop actions.
class GraphicsPageHost {
public:
    virtual ~GraphicsPageHost() = default;
    virtual GraphicsPageState query(const RenderConfig& render) const = 0;
    virtual void open_folder(GraphicsFolder folder) const = 0;
};

std::vector<SettingsRow> graphics_page(const RenderConfig& render, const GraphicsPageHost& host);
unsigned lighting_mode(const RenderConfig& render);

}  // namespace galaxy::ui
