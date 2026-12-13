// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "galaxy/ui/graphics_rules.h"
#include "galaxy/ui/settings_model.h"
#include <array>
#include <utility>

namespace galaxy::ui {

struct TexturePackSummary {
    std::uint64_t textures = 0;
    std::uint64_t levels = 0;
    bool indexed = false;
    std::vector<std::string> dolphin;  // tex1_ files outside the mods (not converted)
    std::vector<std::string> unknown;  // files naming none of the game's textures
};

struct GraphicsPageState {
    Capabilities can;                 // what this device runs, and why not (graphics_rules.h)
    std::vector<unsigned> upscalers;  // the ones the UPSCALING row lists, by RenderConfig::upscaler
    std::pair<unsigned, unsigned> output_size;  // the window, or the display in full screen
    float render_fraction = 1.0f;     // of it, as the renderer draws the draft's scene
    bool dlss_supported = false;
    bool dlss_installed = false;
    bool xess_supported = false;
    bool xess_installed = false;
    bool temporal_upscaling = false;
    bool curved_surfaces_offered = false;
    bool dynamic_resolution_offered = false;
    bool ray_tracing_rounded = false;  // the settings file's own ray tracing levels became the nearest preset
    // The most MSAA samples the renderer's scene target takes (RenderFeatureCaps::msaa_max_samples), 1 for none: the
    // MSAA row offers no more. 8 before a renderer reports one.
    unsigned msaa_max_samples = 8;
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

}  // namespace galaxy::ui
