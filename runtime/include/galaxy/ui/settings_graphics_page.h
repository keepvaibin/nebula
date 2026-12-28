// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "galaxy/ui/graphics_rules.h"
#include "galaxy/ui/settings_model.h"
#include <array>
#include <cstdint>
#include <utility>

namespace galaxy::ui {

struct TexturePackSummary {
    std::uint64_t textures = 0;
    std::uint64_t levels = 0;
    bool indexed = false;
    std::vector<std::string> dolphin;  // tex1_ files outside the mods (not converted)
    std::vector<std::string> unknown;  // files naming none of the game's textures
};

// Ray tracing applied and the renderer not yet tracing (rt_stage.h rt_readiness): what the preset row says meanwhile.
// Preparing: its passes or the raster's visibility forms are being made beside the frames. NextLoad: passes the cache does
// not hold are made at the next scene load, nothing being compiled in play (Direct3D 12).
enum class RtStart : std::uint8_t { Running, Preparing, NextLoad };
// What the renderer says of the applied setting's upscaler (D-29). Expected: nothing yet, or the draft asks for another one, so
// the row names what this device would run. Running: the last scene went through `upscaler_seen`. Preparing: it is being made
// and the picture is enlarged without it. Failed: it could not be made, or refused the scene.
enum class UpscalerStart : std::uint8_t { Expected, Running, Preparing, Failed };

struct GraphicsPageState {
    Capabilities can;                 // what this device runs, and why not (graphics_rules.h)
    std::vector<unsigned> upscalers;  // the ones the UPSCALING row lists, by RenderConfig::upscaler
    render::Extent output_size;       // the window, or the display in full screen; none before one is known
    render::DeviceDefaults device;    // what the NORMAL preset goes back to
    render::SceneExtents sizes;       // the draft's internal resolution and scene on it, as the renderer would make them
    bool dlss_supported = false;
    bool dlss_installed = false;
    bool xess_supported = false;
    bool xess_installed = false;
    // A part of DLSS this NVIDIA RTX GPU would run whose files are not all there (a folder from before Ray
    // Reconstruction, or with DLSS alone): its choice is listed with "(DOWNLOAD)", and choosing it asks to download only
    // what is missing. dlss_downloaded: the download ended this session, and what it brings runs after a restart.
    bool rr_download = false;           // DENOISER's RAY RECONSTRUCTION
    bool dlss_frames_download = false;  // INTERPOLATION's DLSS FRAME GENERATION
    bool dlss_downloaded = false;
    bool temporal_upscaling = false;
    bool curved_surfaces_offered = false;
    bool dynamic_resolution_offered = false;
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
    RtStart rt_start = RtStart::Running;
    UpscalerStart upscaler_start = UpscalerStart::Expected;
    unsigned upscaler_seen = 0;  // with Running: the engine of the picture on the screen, by RenderConfig::upscaler
};

enum class GraphicsFolder { TextureDumps, Movies };

// The host outlives the rows and supplies device facts and desktop actions.
class GraphicsPageHost {
public:
    virtual ~GraphicsPageHost() = default;
    virtual GraphicsPageState query(const RenderConfig& render) const = 0;
    virtual void open_folder(GraphicsFolder folder) const = 0;
    // The change one row last made to another row's choice (graphics_rules.h GraphicsLink): said by the rows while it
    // holds, undone by a step past it. The menu forgets it whenever its draft starts over (opened, Cancel, Apply).
    mutable GraphicsLink link{};
    void forget_link() const noexcept { link = {}; }
};

std::vector<SettingsRow> graphics_page(const RenderConfig& render, const GraphicsPageHost& host);

// Whether these choices trace rays and clean them with the built-in denoiser (NVIDIA NRD, galaxy/nrd_library.h): as the renderer
// chooses (rt/rt_denoiser.h select_denoiser_tier), neither DLSS Ray Reconstruction nor MetalFX's own.
[[nodiscard]] constexpr bool built_in_denoiser_runs(const render::RenderConfig& render, const Capabilities& can) noexcept {
    if (look_run(render, can) != render::Look::RayTraced) return false;
    if (render.chosen.rt_denoiser == render::RtDenoiser::BuiltIn) return true;
    const unsigned engine = upscaler_run(render, can);
    return !(engine == kEngineDlss && can.ray_reconstruction.runs) && !(engine == kEngineMetalFx && can.metalfx_denoiser);
}

// The temporal upscaler a configuration runs (engine numbering: 2 FSR 3, 3 DLSS, 4 XeSS, 5 SGSR 2, 6 MetalFX's temporal
// scaler; 0 none), given which of them run here: DLSS or XeSS that cannot gives way to FSR 3.1, as the renderers do
// (render_config.h temporal_upscaler_run), so the page that hides anti-aliasing under a temporal upscaler hides it then too
// (D-29: it showed the rows, and said no temporal upscaler ran, while FSR 3.1 ran in DLSS's place).
[[nodiscard]] constexpr unsigned temporal_upscaler_runs(unsigned upscaler, bool sgsr2, bool metalfx, bool fsr3, bool dlss,
                                                        bool xess) noexcept {
    if (upscaler == 5u) return sgsr2 ? 5u : 0u;
    if (upscaler == 6u) return metalfx ? 6u : 0u;
    return render::temporal_upscaler_run(upscaler, fsr3, dlss, xess);
}
// The same, once the renderer spoke of the applied setting (UpscalerStart): one that failed does not run, so the rows it hides
// are back; one that runs is the one seen (a spatial scaler, 1 or 6 without MetalFX's temporal one, is not a temporal one).
[[nodiscard]] constexpr unsigned temporal_upscaler_now(unsigned expected, UpscalerStart start, unsigned seen) noexcept {
    if (start == UpscalerStart::Failed || (start == UpscalerStart::Running && seen == 1u)) return 0u;
    return start == UpscalerStart::Running && seen >= 2u && seen <= 5u ? seen : expected;
}
// The engine whose render-scale rule sizes the scene: the one configured where FSR 3.1 stands in for it ("at the same render
// size"), the one that runs otherwise, the configured one where none runs.
[[nodiscard]] constexpr unsigned render_scale_engine(unsigned upscaler, unsigned runs) noexcept {
    return runs == 0u || (runs == 2u && upscaler != 2u) ? upscaler : runs;
}

}  // namespace galaxy::ui
