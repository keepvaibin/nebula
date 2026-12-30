#pragma once

// The rendering settings (config.ini), set before galaxy::render::initialize() and changed at run time through
// set_render_config(); the render thread takes a snapshot at each frame boundary and applies changes there
// Window dimensions change through the window itself. Settings the renderer
// does not implement are clamped off.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "galaxy/game_step.h"
#include "galaxy/step_lock.h"
#include "galaxy/render/renderer_choice.h"
#include "galaxy/render/variable_refresh.h"
#include "galaxy/ui/commit_token.h"

namespace galaxy::settings {
struct Descriptor;
}  // namespace galaxy::settings

namespace galaxy::render {

inline constexpr float kMinFrameRate = 1.0f;
// The frame-rate setting's Unlimited (config.ini max_fps=unlimited). Only the game's step is fixed (60 a second); the
// pictures between steps have no cap: without VSync, every picture the device makes, each showing the moment it is
// drawn for; with VSync, the display's rate.
inline constexpr float kUnlimitedFrameRate = std::numeric_limits<float>::infinity();
[[nodiscard]] constexpr bool unlimited_frame_rate(float max_fps) noexcept { return max_fps == kUnlimitedFrameRate; }
// The bloom settings' top (percent of the game's and the camera's own strength).
inline constexpr unsigned kMaxBloom = 200;

// ---- The player's graphics choices (the GRAPHICS page's and DISPLAY's, config.ini's look, render_scale, ...). The fields
// of RenderConfig the renderers read follow from them (derive_engine_fields).

// How the picture is made: the console's own material programs; the native lighting; the native lighting traced.
enum class Look : std::uint8_t { Original, Enhanced, RayTraced };
inline constexpr const char* kLookNames[] = {"original", "enhanced", "ray_traced"};
// What enlarges the scene to the output. Auto: the best one the device runs (set_auto_upscaler). Off: a plain resample.
enum class UpscalerChoice : std::uint8_t { Auto, Off, Dlss, Fsr3, Xess, MetalFx, Sgsr2, Fsr1 };
inline constexpr unsigned kUpscalerChoices = 8u;
inline constexpr const char* kUpscalerNames[kUpscalerChoices] = {"auto", "off", "dlss", "fsr3", "xess", "metalfx", "sgsr2", "fsr"};
// The ray tracing presets by their stable ids, as config.ini's rt_preset holds them: 0 to 3 the tracer at four levels (by
// name or id), High by default; and Custom, the player's own six levels (GraphicsChoices::rt_custom_levels), by its name
// alone. Custom is a choice of the preset row and never a part's level: a named preset sets the six parts from
// kRtPresetLevels, Custom from the levels kept. A value the file holds that is none of these reads as High, and a value
// out of range in memory becomes High (settings_keys.inc): never the heaviest.
enum class RtPreset : std::uint8_t { Low, Medium, High, Ultra, Custom };
inline constexpr const char* kRtPresetNames[] = {"low", "medium", "high", "ultra", "custom"};
inline constexpr unsigned kRtNamedPresets = 4u;      // Low to Ultra: the ids a file may hold as a number
inline constexpr unsigned kRtPresetUnknownAs = 2u;   // High
// The six parts the menu sets one by one, in the order of RenderConfig::ray_tracing_levels and the tracer's (core/rt_walk.h
// rt_parts_of_levels): the sun's shadows; the local and glowing lights; the sky and bounce light; the reflections; water,
// glass and crystals; the light in the air. Each 0 off, 1 low, 2 medium, 3 high, 4 ultra.
inline constexpr unsigned kRtParts = 6u;
inline constexpr unsigned kRtPartLevels = 5u;
inline constexpr const char* kRtLevelNames[] = {"off", "low", "medium", "high", "ultra"};
using RtLevels = std::array<std::uint8_t, kRtParts>;
// The one table of what each named preset sets, read by the menu, the files, the renderer's fields and the tests (version
// 3, December 2026): Low the sun at medium, the other parts at low and no light in the air; Medium, High and Ultra every
// part at that level. The tracer's preset words are the same (core/rt_walk.h rt_parts_of_quality).
inline constexpr unsigned kRtPresetTableVersion = 3u;
inline constexpr std::array<RtLevels, kRtNamedPresets> kRtPresetLevels{{
    {2u, 1u, 1u, 1u, 1u, 0u}, {2u, 2u, 2u, 2u, 2u, 2u}, {3u, 3u, 3u, 3u, 3u, 3u}, {4u, 4u, 4u, 4u, 4u, 4u}}};
// The levels a named preset sets; High's for any other value (Custom's are its own: rt_levels_chosen).
[[nodiscard]] constexpr const RtLevels& rt_preset_levels(RtPreset preset) noexcept {
    const unsigned id = static_cast<unsigned>(preset);
    return kRtPresetLevels[id < kRtNamedPresets ? id : kRtPresetUnknownAs];
}
// The named preset whose levels are nearest to `levels`, the lower of two as near: what a log and 2.0.0's
// ray_tracing_quality name for Custom. Never what runs.
template <class Levels>
[[nodiscard]] constexpr RtPreset nearest_rt_preset(const Levels& levels) noexcept {
    unsigned best = 0u;
    unsigned nearest = ~0u;
    for (unsigned preset = 0; preset < kRtNamedPresets; ++preset) {
        unsigned distance = 0u;
        for (unsigned p = 0; p < kRtParts; ++p) {
            const unsigned level = levels[p] < kRtPartLevels ? static_cast<unsigned>(levels[p]) : kRtPartLevels - 1u;
            const unsigned set = kRtPresetLevels[preset][p];
            distance += level > set ? level - set : set - level;
        }
        if (distance < nearest) {
            nearest = distance;
            best = preset;
        }
    }
    return static_cast<RtPreset>(best);
}
// What cleans the traced light's noise. Auto: DLSS Ray Reconstruction where it runs with DLSS, MetalFX's on Apple's
// systems, else the tracer's own filters.
enum class RtDenoiser : std::uint8_t { Auto, RayReconstruction, BuiltIn };
inline constexpr const char* kRtDenoiserNames[] = {"auto", "ray_reconstruction", "built_in"};
enum class FrameGeneration : std::uint8_t { Off, Dlss, Fsr };
inline constexpr const char* kFrameGenerationNames[] = {"off", "dlss", "fsr"};
enum class ReflexMode : std::uint8_t { Off, On, Boost };
inline constexpr const char* kReflexNames[] = {"off", "on", "boost"};
// How a picture reaches the display: at its refresh, at every second refresh, the newest at the next refresh without
// holding the game, or at once (it may tear).
enum class PresentMode : std::uint8_t { Vsync, Half, Fast, Immediate };
inline constexpr const char* kPresentModeNames[] = {"vsync", "half", "fast", "immediate"};

// How far the scenery is drawn. Original: as far as the console drew it, nothing past an actor's distance in the level
// (the game neither keeps it drawn nor flags it, NEBULA_OPTION_CONSOLE_DISTANCE; with ray tracing it is drawn all the
// same). Auto: past it too, thinned by the far scenery governor (detail_governor.h). Unrestricted: all of it, never thinned.
enum class DrawDistance : std::uint8_t { Original, Auto, Unrestricted };
inline constexpr const char* kDrawDistanceNames[] = {"original", "auto", "unrestricted"};

// The size the 2D layer of play is drawn at (hud_extent). Display: the output's. Internal: the internal resolution's.
enum class HudResolution : std::uint8_t { Display, Internal };
inline constexpr const char* kHudResolutionNames[] = {"display", "internal"};

// The scene's size in percent of the output's, each way. Above 100 only without an upscaler.
inline constexpr unsigned kRenderScaleMin = 25u;
inline constexpr unsigned kRenderScaleMax = 200u;
// The steps the menu offers: the upscalers' own modes (ultra performance, performance, balanced, quality, ultra quality) and
// the output's size.
inline constexpr std::array<unsigned, 6> kRenderScaleSteps{33u, 50u, 58u, 67u, 77u, 100u};

struct GraphicsChoices {
    Look look = Look::Original;
    unsigned render_scale = 100u;
    // With DLSS a render scale of 100 is DLAA: every pixel drawn, DLSS for the edges only. Its own choice, because a 100 left
    // over from no upscaler has always run DLSS at its nearest mode and still does.
    bool dlaa = false;
    UpscalerChoice upscaler = UpscalerChoice::Off;
    RtPreset rt_preset = RtPreset::High;
    // The six parts' levels Custom runs (kRtParts' order, kRtLevelNames' values): the last custom profile. Kept while a
    // named preset is chosen, so that choosing Custom again brings them back; a part changed on the menu makes the preset
    // Custom from the levels shown, the other five kept (set_rt_part_level).
    std::uint8_t rt_custom_levels[kRtParts] = {3u, 3u, 3u, 3u, 3u, 3u};
    RtDenoiser rt_denoiser = RtDenoiser::Auto;
    FrameGeneration frame_generation = FrameGeneration::Off;
    ReflexMode reflex = ReflexMode::Off;
#if defined(__APPLE__)
    PresentMode present_mode = PresentMode::Vsync;  // see RenderConfig::vsync_interval
#else
    PresentMode present_mode = PresentMode::Immediate;
#endif
    friend bool operator==(const GraphicsChoices&, const GraphicsChoices&) = default;
};

// The six levels the preset chosen asks for: a named preset's from the table, Custom's own.
[[nodiscard]] constexpr RtLevels rt_levels_chosen(const GraphicsChoices& chosen) noexcept {
    if (chosen.rt_preset != RtPreset::Custom) return rt_preset_levels(chosen.rt_preset);
    RtLevels levels{};
    for (unsigned p = 0; p < kRtParts; ++p) {
        levels[p] = static_cast<std::uint8_t>(chosen.rt_custom_levels[p] < kRtPartLevels ? chosen.rt_custom_levels[p] : kRtPartLevels - 1u);
    }
    return levels;
}
// One part's level changed on its own: the preset becomes Custom, from the levels the preset chosen asked for, the other
// five kept. It stays Custom until a named preset is chosen, whatever the levels come to.
constexpr void set_rt_part_level(GraphicsChoices& chosen, unsigned part, unsigned level) noexcept {
    if (part >= kRtParts) return;
    const RtLevels from = rt_levels_chosen(chosen);
    for (unsigned p = 0; p < kRtParts; ++p) chosen.rt_custom_levels[p] = from[p];
    chosen.rt_custom_levels[part] = static_cast<std::uint8_t>(level < kRtPartLevels ? level : kRtPartLevels - 1u);
    chosen.rt_preset = RtPreset::Custom;
}

// A render scale as the part of the output each way: the steps are the upscalers' exact ratios (67 is 1/1.5, 58 1/1.7,
// 77 1/1.3, 33 1/3), every other value itself.
[[nodiscard]] constexpr float render_scale_fraction(unsigned percent) noexcept {
    switch (percent) {
    case 33u: return 1.0f / 3.0f;
    case 58u: return 1.0f / 1.7f;
    case 67u: return 1.0f / 1.5f;
    case 77u: return 1.0f / 1.3f;
    default: return static_cast<float>(percent) / 100.0f;
    }
}

struct RenderConfig {
    // What the player chose. Every field below marked "derived" follows from it and is what the renderers read.
    GraphicsChoices chosen{};

    // Derived (present_mode). DXGI Present sync interval: 0 off, 1 every vblank, 2 every other vblank. 1 can back-pressure the command
    // stream through DWM and lower the frame rate on some systems.
    // On Apple's systems it is on unless turned off: a Metal layer that is not synchronised puts each picture up the
    // moment it is drawn, part way down a refresh (torn in full screen, uneven in a window), and synchronised it costs
    // no frame rate there (the game's frames already keep the display's vsync).
#if defined(__APPLE__)
    unsigned vsync_interval      = 1;
#else
    unsigned vsync_interval      = 0;
#endif

    // Swap-chain options, read once at start.

    // scene target multisampling (1, 2, 4 or 8), up to what the adapter supports; single-sampled with temporal upscaling.
    unsigned msaa_samples        = 1;

    // Frames per second presented (0: the display's rate, at least 60; kUnlimitedFrameRate: no cap; see
    // present_frame_rate).
    float    max_fps             = static_cast<float>(kGameStepsPerSecond);

    // Mip LOD bias in units of 0.5 LOD levels (0 full detail, 2 quarter), applied to every sampler.
    unsigned texture_lod_bias    = 0;

    // Anisotropic filtering for mipmapped samplers: 1 off, 2/4/8/16 D3D12_SAMPLER_DESC::MaxAnisotropy.
    unsigned anisotropic_filtering = 1;

    // Curved models rounded once when loaded (shapes::refine_curved, curved_surfaces.h).
    bool     curved_surfaces     = true;

    // Derived (look). Lit color channels evaluated per pixel instead of per vertex (the light formulas on the interpolated
    // eye-space position and normal), in specialized triangle pipelines.
    bool     per_pixel_lighting  = false;

    // Derived (look). Lit and environment-mapped draws shaded per pixel in linear light, with highlights, a sky/ground ambient and
    // Fresnel on environment maps (enhanced_lighting.h). Takes precedence over per_pixel_lighting for those draws.
    bool     enhanced_lighting   = false;
    // The enhanced lighting's scene in a wide target with its camera (scene_camera.h). No row: its look is not accepted.
    bool     wide_scene          = true;
    // Ambient occlusion of the 3D scene (ambient_occlusion.h).
    bool     ambient_occlusion   = false;
    // Which: SSAO instead of GTAO.
    bool     ambient_occlusion_ssao = false;
    // Derived (look). Ray tracing (render/rt, core/rt_walk.h). Off, or on a
    // device that cannot trace, nothing of the tracer is made (rt/rt_active.h).
    bool     ray_tracing_enabled = false;
    // Derived (rt_preset). The named preset that runs (core/rt_walk.h rt_parts_of_quality): 0 Low, 1 Medium, 2 High,
    // 3 Ultra; High by default, a device that traces at all traces every part well. For Custom the nearest named one, what
    // a log and 2.0.0's file name: Custom's parts run from ray_tracing_levels.
    unsigned ray_tracing_quality = 2;
    // Derived (rt_preset, rt_custom_levels). Whether the parts run from their own levels (Custom), and each part's level
    // (kRtParts' order, 0 off to 4 ultra; core/rt_walk.h rt_parts_of_levels): for a named preset its row of
    // kRtPresetLevels, the same parts as its quality's.
    bool     ray_tracing_custom = false;
    unsigned ray_tracing_levels[6] = {3u, 3u, 3u, 3u, 3u, 3u};
    // The levels a named preset's quality sets, from the one table (kRtPresetLevels; High's past Ultra), as the tracer's
    // tests read them (core/rt_walk_tests.cpp).
    static constexpr void ray_tracing_preset_levels(unsigned quality, unsigned (&levels)[6]) noexcept {
        const RtLevels& set = rt_preset_levels(static_cast<RtPreset>(quality < kRtNamedPresets ? quality : kRtPresetUnknownAs));
        for (unsigned p = 0; p < kRtParts; ++p) levels[p] = set[p];
    }
    // Derived (rt_denoiser). What cleans the traced light's noise (the menu's DENOISER; rt/rt_denoiser.h select_denoiser_tier): 0 auto (DLSS
    // Ray Reconstruction with DLSS upscaling where it is installed and supported, else the tracer's own filters), 1 DLSS
    // Ray Reconstruction (with DLSS upscaling; the tracer's own filters where it cannot run), 2 the tracer's own filters
    // always.
    unsigned ray_tracing_denoiser = 0;
    static constexpr unsigned kRtDenoiserAuto = 0u, kRtDenoiserDlss = 1u, kRtDenoiserBuiltIn = 2u;
    // config.ini's ray_tracing_landing_shadow by name (off, airborne, classic) or number: the landing shadow
    // under the player (rt_apply.hlsl landing_cue). 1 airborne by default.
    unsigned ray_tracing_landing_shadow = 1;
    static constexpr unsigned kRtLandingShadowOff = 0u, kRtLandingShadowAirborne = 1u, kRtLandingShadowClassic = 2u;
    // Whether DLSS Ray Reconstruction may take the traced light this run (the renderer also asks for DLSS upscaling,
    // the tracer running and the plug-in's support).
    [[nodiscard]] bool ray_tracing_denoiser_allows_rr() const noexcept {
        return ray_tracing_denoiser == kRtDenoiserAuto || ray_tracing_denoiser == kRtDenoiserDlss;
    }
    // The game's bloom (game_bloom.h) at `bloom` percent of its strength (0 off, up to kMaxBloom).
    unsigned bloom               = 100;

    // Presentation image quality (post_process.h), applied to the presented frame on the render thread; false
    // presents with the plain bilinear blit.
    bool     post_process        = true;
    // 0 off, 1 SMAA, 2 auto (SMAA while ray tracing, unless the game image already has 1.5x the window's pixels on both axes).
    unsigned aa_mode             = 2;
    // 0 low .. 3 ultra.
    unsigned smaa_quality        = 2;
    // Derived (upscaler). 0 bilinear; 1 FidelityFX FSR 1 when the game image is smaller than the window; 2 FidelityFX FSR 3, 3 NVIDIA
    // DLSS (Streamline), 4 Intel XeSS, 5 Snapdragon Game Super Resolution 2 and 6 MetalFX, all temporal: the jittered 3D
    // scene is upscaled before the 2D layer and renders at chosen.render_scale of the window's size.
    unsigned upscaler            = 0;
    // Derived (frame_generation). 2: FSR 3 frame generation (fsr_frame_generation.h), one frame between each two, with FSR 3 or XeSS. 1: DLSS Frame Generation
    // (GRAPHICS > INTERPOLATION): nonzero has its generated frames reach max_fps (0: the
    // display's refresh rate) instead of Nebula's interpolated ones. It runs with DLSS (upscaler 3) and the Frame
    // Generation plugins, loaded when the game starts with it on; while it runs the game presents its own 60 frames.
    // Without it the target falls back to Nebula's interpolation.
    unsigned frame_generation    = 0;
    // Derived (render_scale: the temporal upscaler's mode nearest to it). 0 native AA 1.0, 1 quality 1.5, 2 balanced 1.7, 3 performance 2.0, 4 ultra performance 3.0, 5 ultra quality 1.3
    // (not DLSS, which has no such mode: it runs 5 as quality).
    unsigned temporal_quality    = 1;
    // Derived (render_scale, with FSR 1). 0 renders at the output's size; 1-5 as temporal_quality's ratios.
    unsigned spatial_quality     = 0;
    // The internal resolution: the lines of the picture the scene is enlarged to, or 0 for the output's own (native). The
    // render scale is a part of it, with an upscaler and without (scene_extents). Width follows the content's aspect as it is,
    // a fold or a window resize included.
    unsigned internal_height     = 0;
    // Dynamic resolution (resolution_governor.h): the 3D scene drawn in a part of its targets, from internal_height's size
    // down to half its lines, as the GPU's measured time asks. Off: every picture as without it. Taken only where the back
    // end offers it (dynamic_resolution_offered).
    bool     dynamic_resolution  = false;
    // How far the scenery is drawn (DrawDistance). Auto thins it smallest first, nothing over 16 pixels, when the GPU's
    // time is over its budget. Every actor keeps its full model at every distance.
    DrawDistance draw_distance = DrawDistance::Auto;
    HudResolution hud_resolution = HudResolution::Display;
    // RCAS strength 0-100; 0 skips the pass.
    unsigned sharpness           = 0;
    // HDR10 output (post_process_settings.h): offered only while the display reports HDR mode, and written only then
    // (get_display_hdr); the picture is otherwise the SDR one, bit for bit. paper_white is the luminance of the picture's white
    // in nits (kPaperWhiteMin..kPaperWhiteMax). hdr_peak is the display's brightest level in nits as the HDR calibration
    // found it (kHdrPeakMin..kHdrPeakMax), 0 the display's own report; hdr_black its darkest visible level, a step of
    // hdr_black_nits (0 to kHdrBlackSteps; 0 a true black).
    bool     hdr                 = false;
    unsigned paper_white         = 200;
    unsigned hdr_peak            = 0;
    unsigned hdr_black           = 0;
    // 10 bits a channel to an SDR display (RenderFeatureCaps::ten_bit_output): the window's buffers R10G10B10A2 in the
    // sRGB colour space, the last write rounding to 1023 levels with triangular noise; 8 bits where the display or the
    // swap chain does not take it, or frame generation holds the 8-bit chain. An HDR picture is 10 bits already. Captures
    // stay 8-bit.
    bool     ten_bit_output      = false;

    // Texture packs (texture_pack.h): replacements from the mods'
    // textures/ folders. preload loads the whole pack at start instead of each texture at its first
    // use; dump writes every newly decoded texture once, as a PNG under its pack name, to
    // texture_dump_directory(). The replacements on the GPU stay within texture_pack_budget_mb
    // (unused ones are evicted first). kTexturePackBudgetAutomatic, which 2.0.0 wrote into every
    // config.ini with no page offering another, is no choice: they take what the GPU has room
    // for, at least as much as it says (TexturePackRoom). Any other number is the player's.
    bool     texture_packs       = true;
    bool     texture_pack_preload = false;
    bool     texture_dump        = false;
    static constexpr unsigned kTexturePackBudgetAutomatic = 2048u;
    unsigned texture_pack_budget_mb = kTexturePackBudgetAutomatic;

    // Back-buffer size (the present blit scales the scene target to it): in windowed mode the client size, limited to the
    // monitor's work area.
    unsigned window_width        = 854;
    unsigned window_height       = 480;

    // Display, reconciled by the render thread at a frame boundary: 0 windowed, 1 borderless fullscreen. Exclusive
    // fullscreen (2) is not offered; a saved 2 opens borderless.
    unsigned display_mode        = 1;
    // GDI device name of the monitor (UTF-8, e.g. \\.\DISPLAY2); empty or unknown selects the primary monitor.
    std::array<char, 64> monitor{};
    // The GPU this session renders on, as gpu_identity() writes it ("10de:2b85:89ef1043"); empty, or a
    // GPU that is not present, picks one automatically (the high-performance GPU first). Set at start-up from
    // config.ini (GALAXY_GPU overrides) and kept for the session; see next_start_gpu().
    std::array<char, 32> gpu{};
    // The renderer this session's start chose (config.ini renderer, a RendererKind: 0 the automatic choice); see
    // next_start_renderer().
    unsigned renderer = 0;
    // Game picture aspect, an index of kAspectRatios (0 follows the window's shape). Applied at the next video
    // frame.
    unsigned aspect_mode         = 0;

    friend bool operator==(const RenderConfig&, const RenderConfig&) = default;
};

// What each upscaler choice is in RenderConfig::upscaler; Auto is `auto_upscaler`.
[[nodiscard]] constexpr unsigned engine_upscaler(UpscalerChoice choice, unsigned auto_upscaler) noexcept {
    switch (choice) {
    case UpscalerChoice::Auto: return auto_upscaler;
    case UpscalerChoice::Off: return 0u;
    case UpscalerChoice::Fsr1: return 1u;
    case UpscalerChoice::Fsr3: return 2u;
    case UpscalerChoice::Dlss: return 3u;
    case UpscalerChoice::Xess: return 4u;
    case UpscalerChoice::Sgsr2: return 5u;
    case UpscalerChoice::MetalFx: return 6u;
    }
    return 0u;
}
[[nodiscard]] constexpr UpscalerChoice upscaler_choice(unsigned engine) noexcept {
    constexpr UpscalerChoice kChoices[] = {UpscalerChoice::Off,  UpscalerChoice::Fsr1,  UpscalerChoice::Fsr3,
                                           UpscalerChoice::Dlss, UpscalerChoice::Xess,  UpscalerChoice::Sgsr2,
                                           UpscalerChoice::MetalFx};
    return engine < 7u ? kChoices[engine] : UpscalerChoice::Off;
}
// DLSS's five modes by render scale (gold6 playtest, 2026-12-21: ultra performance, performance, balanced, quality, ultra
// quality, and nothing else): 33 is 1/3, 50 1/2, 58 1/1.7, 67 1/1.5, 77 1/1.3.
inline constexpr std::array<unsigned, 5> kDlssModeScales{33u, 50u, 58u, 67u, 77u};
// The scale an upscaler runs at for one asked for: at most the output's size with an upscaler. DLSS runs only at its five
// modes, and at 100 with `dlaa` (GraphicsChoices::dlaa): any other scale (a config.ini's 100 or 85, a 40) runs at the
// nearest of the five, the larger on a tie.
[[nodiscard]] constexpr unsigned render_scale_run(unsigned percent, unsigned engine, bool dlaa) noexcept {
    percent = std::clamp(percent, kRenderScaleMin, kRenderScaleMax);
    if (engine == 0u) return percent;
    if (percent > 100u) percent = 100u;
    if (engine != 3u || (dlaa && percent == 100u)) return percent;
    unsigned best = kDlssModeScales[0];
    for (const unsigned mode : kDlssModeScales) {
        const unsigned distance = percent > mode ? percent - mode : mode - percent;
        const unsigned now = percent > best ? percent - best : best - percent;
        if (distance <= now) best = mode;
    }
    return best;
}
// The fields above marked "derived", from cfg.chosen. `auto_upscaler`: what Auto is on this device (engine numbering).
inline void derive_engine_fields(RenderConfig& cfg, unsigned auto_upscaler) noexcept;
// The other way, for the code and the files that set those fields themselves (the first start, a benchmark's run, a
// config.ini of 2.0.0): each choice whose fields do not say what it derives is taken from them. The fields stay as they are.
void choices_from_engine(RenderConfig& cfg, unsigned auto_upscaler) noexcept;
// What UpscalerChoice::Auto runs, once the device and the installed upscalers are known (0 until then). The live settings
// follow at once.
void set_auto_upscaler(unsigned engine);
[[nodiscard]] inline unsigned auto_upscaler() noexcept;
// The lines of the output (the window's content, never the internal resolution), as the renderer last sized it (0 before
// that): what an old file's height is a part of.
void note_output_lines(unsigned lines) noexcept;
[[nodiscard]] unsigned output_lines() noexcept;
// The widest or highest texture the running device makes, as the renderer last sized its scene with it: what the menu's
// figures are held to.
inline constexpr unsigned kUsualMaxDimension = 16384u;
void note_max_dimension(unsigned texels) noexcept;
[[nodiscard]] unsigned max_dimension() noexcept;
// Whether the lit colour channels are summed at the pixel: asked for, or needed by the enhanced lighting.
[[nodiscard]] inline bool lights_at_pixel(const RenderConfig& config) noexcept {
    return config.per_pixel_lighting || config.enhanced_lighting;
}

[[nodiscard]] bool ray_tracing_offered() noexcept;

// Whether the effects take the light about them, shine past white and meet surfaces softly (particle.hlsl): with the
// enhanced lighting, and over the traced picture.
[[nodiscard]] constexpr bool lights_effects(const RenderConfig& config) noexcept {
    return config.enhanced_lighting || config.ray_tracing_enabled;
}

// Whether the 3D scene is drawn in the wide (FP16) target with its camera: for the enhanced lighting, and for HDR output
// while ray tracing runs (the traced light's highlights, a star's, lava's, the sun's glint on water, pass the display's
// white and reach the HDR picture as they are). The SDR picture with ray tracing is unchanged.
[[nodiscard]] inline bool scene_wide(const RenderConfig& config) noexcept {
    return (config.enhanced_lighting || (config.hdr && config.ray_tracing_enabled && ray_tracing_offered())) && config.wide_scene;
}

// Frames per second the game picture is presented at. The game renders 60; lower rates present the newest frame on
// their own cadence, higher rates add interpolated frames between game frames. 0 is the display's rate (at least 60);
// kUnlimitedFrameRate is infinite (no slot clock). VSync limits the rate to the display's.
inline double present_frame_rate(float max_fps, unsigned vsync_interval, double refresh_hz) {
    double rate = max_fps > 0.0f ? static_cast<double>(max_fps)
                                 : (refresh_hz > 1.0 ? std::max(refresh_hz, kGameStepRate) : kGameStepRate);
    if (vsync_interval != 0u && refresh_hz > 1.0) rate = std::min(rate, refresh_hz);
    return rate;
}

// The frame rate a first start takes (brief AD point 3, G10.8): the picture rate a player gets by default is even. The
// game's own 60 is even on a display that shows a whole number of refreshes a step (step_lock.h, to 0.2%) and on one whose
// refresh varies; on a fixed display at any other rate (144, 165, 75, 50 Hz) 60 cannot be, so there the default is the
// display's own rate (0): in-between pictures on, a new picture each refresh, the game still stepping at 60. Any rate but
// the default, and a display whose kind is not known yet, stays as it is.
[[nodiscard]] constexpr float even_first_frame_rate(float max_fps, double refresh_hz, RefreshKind kind) noexcept {
    if (max_fps != static_cast<float>(kGameStepsPerSecond) || kind != RefreshKind::kFixed || !(refresh_hz > 1.0)) {
        return max_fps;
    }
    const auto refresh_ns = static_cast<std::int64_t>(1e9 / refresh_hz + 0.5);
    return step_lock_refreshes(kGameStepNs, refresh_ns, false, false) > 0 ? max_fps : 0.0f;
}

// Interpolated frames between two game frames with no bound: an unlimited present rate, where the GPU and the next game
// frame end each sequence (RenderCore::advance_interp_sequence).
inline constexpr unsigned kUnboundedGeneratedFrames = std::numeric_limits<unsigned>::max();

// The most interpolated frames one game frame needs at a present rate: ceil(rate / 60) - 1 (75 Hz shows one between
// most pairs of game frames, 144 Hz two between some), none at 60 and below, kUnboundedGeneratedFrames for an
// unlimited rate.
inline unsigned interpolated_frames_per_game_frame(double rate) {
    if (!(rate > kGameStepRate + 1.0)) return 0u;
    const double frames = std::ceil(rate / kGameStepRate - 1e-3) - 1.0;
    if (!(frames < static_cast<double>(kUnboundedGeneratedFrames))) return kUnboundedGeneratedFrames;
    return std::max(1u, static_cast<unsigned>(frames));
}

// The sync interval of a DXGI present (Direct3D 12 and 11; P-022: one copy). `configured`: the settings' (0 off, 1, 2),
// kept as it is but for 1 on a display of a fixed rate; `refresh_hz` the display's (whole hertz, as EnumDisplaySettings
// reports 119 for 119.88; 0 unknown); `game_frame`: the picture is a game frame, not one between two; `interpolating()`:
// pictures between game frames are on (asked only when it decides).
// A game frame at 60 (in-between pictures off, or a movie between them) goes out at once and the display repeats it
// until the next: the step clock keeps the frames on the display's grid where its rate is a multiple
// (galaxy/step_lock.h, frame_phase.h). A sync interval of a whole step held each frame back that long (file F, M1: at
// 240 Hz the present call was made 12.9 ms after its step and came back at 29.3 ms). A rate capped under 60 (30), or of
// in-between pictures that is a part of the refresh, keeps whole refreshes per picture.
template <class Interpolating>
inline unsigned dxgi_sync_interval(unsigned configured, bool variable_refresh, double refresh_hz, float max_fps,
                                   bool game_frame, Interpolating&& interpolating) {
    if (configured != 1u || variable_refresh) {
        return configured;  // a variable refresh display shows a frame at once: whole refreshes mean nothing
    }
    if (refresh_hz <= 0.0) {
        return 1u;
    }
    const double asked = present_frame_rate(max_fps, configured, refresh_hz);
    const double rate = game_frame ? std::min(kGameStepRate, asked) : asked;
    if ((game_frame || !interpolating()) && rate >= kGameStepRate - 0.5) {
        return 1u;
    }
    const double multiple = std::round(refresh_hz / rate);
    if (multiple >= 2.0 && multiple <= 4.0 && std::abs(refresh_hz - rate * multiple) <= 0.015 * refresh_hz) {
        return static_cast<unsigned>(multiple);
    }
    return 1u;
}

// Every internal resolution a file may name; the menu steps through kInternalHeightSteps.
inline constexpr std::array<unsigned, 10> kInternalHeights{0, 144, 240, 360, 480, 720, 1080, 1440, 2160, 4320};
inline constexpr unsigned kOldMostInternalHeight = 2160u;  // 2.0.0's largest: what its key of the height is held to
inline constexpr std::array<unsigned, 7> kInternalHeightSteps{0, 480, 720, 1080, 1440, 2160, 4320};
inline unsigned normalized_internal_height(unsigned height) {
    return std::find(kInternalHeights.begin(), kInternalHeights.end(), height) != kInternalHeights.end() ? height : 0u;
}
using Extent = std::pair<unsigned, unsigned>;
// `scale` of an extent: its aspect kept, no side past `max_dimension` (the device's largest 2D texture: D3D12's required
// 16384, Vulkan's maxImageDimension2D) nor below a texel.
inline Extent scaled_extent(Extent of, double scale, unsigned max_dimension) {
    const auto [width, height] = of;
    if (!width || !height) return {1u, 1u};
    const double bounded = std::min(scale, double(max_dimension) / std::max(width, height));
    return {std::max(1u, unsigned(std::lround(width * bounded))), std::max(1u, unsigned(std::lround(height * bounded)))};
}
// The internal resolution of an output: its own size (height 0), or `height` lines in its shape, within the device's bound.
inline Extent internal_extent(unsigned output_width, unsigned output_height, unsigned height, unsigned max_dimension) {
    height = normalized_internal_height(height);
    return scaled_extent({output_width, output_height}, height && output_height ? double(height) / output_height : 1.0, max_dimension);
}
// The sizes of one picture, the same for the four renderers, the menu and the benchmark. The output (the window's content)
// holds the finished picture and the 2D layer. The target is the internal resolution: what an upscaler makes. The scene is
// the target's effective render fraction: what the 3D is drawn at (dynamic resolution draws a rectangle of it).
struct SceneExtents {
    Extent target{1u, 1u};
    Extent scene{1u, 1u};
    friend bool operator==(const SceneExtents&, const SceneExtents&) = default;
};
// Whether the 2D layer is drawn at the output's resolution over the resampled scene (begin_output_scene): always, unless the
// scene has the output's own size, where drawing it into the scene is the same picture without the copy. A temporal upscaler
// makes its own picture before the layer. FSR 1 and MetalFX's spatial scaler enlarge the finished picture as it is presented:
// a scene enlarged before that would leave them nothing to do, so with them, where the target is the output, the layer is part
// of what they enlarge (the menu's own text is drawn at the output's size all the same, sharp_2d). Where the target is another
// size, they make the target, and the output's picture is made of it before the layer.
inline bool render_hud_at_output(const RenderConfig& cfg, Extent output, const SceneExtents& sizes) {
    return cfg.upscaler == 0u || cfg.hud_resolution == HudResolution::Internal ? sizes.scene != output : sizes.target != output;
}
// The size every renderer gives the 2D layer (begin_output_scene), `output` above from here on: with HUD RESOLUTION
// internal the internal resolution where that is smaller than the output, else the output's. Frame generation composes
// the layer at the output's size. Nebula's own menus (sharp_2d) and screenshots do not ask: they are the output's size.
inline Extent hud_extent(const RenderConfig& cfg, Extent output, Extent target) {
    const bool smaller = target.first < output.first || target.second < output.second;
    return cfg.hud_resolution == HudResolution::Internal && cfg.frame_generation == 0u && smaller && target.first && target.second
               ? target
               : output;
}

inline constexpr unsigned kDisplayWindowed = 0u;
inline constexpr unsigned kDisplayBorderless = 1u;
inline constexpr unsigned kAspectModeCount = 8u;
// Width:height of each aspect_mode (0 = follow the window), narrowest first. 48:9 is three 16:9 panels.
inline constexpr unsigned kAspectRatios[kAspectModeCount][2] = {
    {0u, 0u}, {4u, 3u}, {3u, 2u}, {16u, 10u}, {16u, 9u}, {21u, 9u}, {32u, 9u}, {48u, 9u}};
// Their names in config.ini (aspect=). A number there is an index of the list before 3:2 (auto, 4:3, 16:10, 16:9,
// 21:9, 32:9).
inline constexpr const char* kAspectNames[kAspectModeCount] = {"auto", "4:3", "3:2", "16:10", "16:9", "21:9", "32:9",
                                                               "48:9"};

// Window sizes of exactly an aspect_mode's shape that fit max_width x max_height, smallest first; none for
// aspect_mode 0.
inline std::vector<std::pair<unsigned, unsigned>> aspect_window_sizes(
    unsigned aspect_mode, unsigned max_width, unsigned max_height) {
    static constexpr unsigned kHeights[] = {
        360u, 480u, 540u, 600u, 720u, 768u, 800u, 900u, 960u, 1050u,
        1080u, 1200u, 1440u, 1536u, 1600u, 1800u, 2160u, 2400u, 2880u, 4320u};
    std::vector<std::pair<unsigned, unsigned>> sizes;
    if (aspect_mode == 0u || aspect_mode >= kAspectModeCount) return sizes;
    const unsigned ratio_w = kAspectRatios[aspect_mode][0];
    const unsigned ratio_h = kAspectRatios[aspect_mode][1];
    for (const unsigned height : kHeights) {
        if (height * ratio_w % ratio_h != 0u) continue;
        const unsigned width = height * ratio_w / ratio_h;
        if (width <= max_width && height <= max_height) sizes.emplace_back(width, height);
    }
    return sizes;
}

// The backend's timing policy (get_frame_timing_config), the same for every subsystem.
struct RenderTimingConfig {
    // Non-present render chunks the game thread may have outstanding before render_frame() waits for the render
    // thread.
    unsigned render_queue_depth = 2;
};

struct RenderFeatureStatus {
    bool implemented = false;
    bool runtime_supported = false;
    bool renderer_ready = false;
    bool settings_exposed = false;
    std::array<char, 96> reason{};
};

struct RenderFeatureCaps {
    bool d3d12_device_created = false;
    unsigned d3d_feature_level = 0;
    std::uint32_t adapter_vendor_id = 0;
    std::uint32_t adapter_device_id = 0;
    std::uint32_t adapter_subsys_id = 0;
    std::uint32_t adapter_revision = 0;
    std::uint32_t adapter_luid_low = 0;
    std::uint32_t adapter_luid_high = 0;
    std::array<char, 128> adapter_description{};
    bool streamline_bridge_built = false;
    RenderFeatureStatus msaa;
    // The most samples the scene target takes (1: none); 0 before a renderer has a device.
    unsigned msaa_max_samples = 0;
    // The renderer writes HDR10 to a display in HDR (the DISPLAY page offers HDR only then).
    RenderFeatureStatus hdr_output;
    // The renderer can present SDR at 10 bits a channel (the DISPLAY page's 10-BIT OUTPUT).
    RenderFeatureStatus ten_bit_output;
    // The renderer can show the newest picture at the next refresh without holding the game (PresentMode::Fast).
    RenderFeatureStatus present_fast;
    RenderFeatureStatus taa;
    RenderFeatureStatus streamline;
    RenderFeatureStatus reflex;
    // AMD Anti-Lag 2 or Intel XeLL drives the adapter's low latency (render/vendor_latency.h), and which:
    // galaxy::math::LatencyVendor's value (AntiLag2, XeLL; None when neither runs).
    RenderFeatureStatus low_latency;
    std::uint8_t low_latency_vendor = 0;
    RenderFeatureStatus dlss_super_resolution;
    RenderFeatureStatus dlss_frame_generation;
};

[[nodiscard]] RenderFeatureStatus make_render_feature_status(
    bool implemented,
    bool runtime_supported,
    bool renderer_ready,
    bool settings_exposed,
    const char* reason);

// The settings as the renderer runs them, a copy taken under the lock (never a partial update): the player's, except
// on a surface that presents only at its refresh (present_waits_for_refresh), where VSync is on whatever was chosen.
[[nodiscard]] RenderConfig get_render_config();
// The player's settings as chosen and saved (Nebula Settings, config.ini).
[[nodiscard]] RenderConfig get_render_config_chosen();

// FSR 3 frame generation is built into this renderer (RenderConfig::frame_generation 2; 1 is DLSS).
[[nodiscard]] bool fsr_frame_generation_compiled() noexcept;
// While DLSS Frame Generation runs (set by the renderer) the game presents its own 60 frames; the generated ones
// raise the rate.
void set_frame_generation_running(bool running) noexcept;
[[nodiscard]] bool frame_generation_running() noexcept;
// The display surface presents only at its refresh: no present mode shows a picture before the next refresh (a Vulkan
// surface with FIFO alone, Metal on iOS). Set by the renderer each time it makes its swap chain; VSync off cannot be
// honoured there (get_render_config, the settings' VSYNC row and Unlimited).
void set_present_waits_for_refresh(bool waits) noexcept;
[[nodiscard]] bool present_waits_for_refresh() noexcept;
// The game's report on the frame it is making (NEBULA_CONTEXT_FRAME_GENERATION): play is on screen, so generated frames may
// be added. It goes with that frame: taken as its list is handed over (a list with no report, another scene's or a load's,
// allows none), and what it says holds from the list's picture to the next one's, however long either takes. Held by the clock
// (100 ms), a picture shown later than that turned generation off for one present, and AMD's and DLSS's history with it.
void note_frame_generation_allowed(bool allowed) noexcept;       // the game's thread
[[nodiscard]] bool take_frame_generation_report() noexcept;      // the game's thread, once a list
void set_frame_generation_allowed(bool allowed) noexcept;        // the render thread, as the list arrives; no for black
[[nodiscard]] bool frame_generation_allowed() noexcept;
// The rate the game presents at: 60 while frame generation adds frames (the generated ones reach the player's rate), else
// max_fps. Generation chosen but not allowed (a menu, a load, another scene: no frames are generated) presents at max_fps:
// at 60 then, the player saw 60 with no frames between (GH/45).
[[nodiscard]] inline float presented_max_fps(const RenderConfig& cfg) noexcept {
    return frame_generation_running() && frame_generation_allowed() ? static_cast<float>(kGameStepsPerSecond) : cfg.max_fps;
}

// The rate the present pacer holds presents to (0: no hold), from the cap (presented_max_fps: 0 matches the refresh,
// kUnlimitedFrameRate none). A variable refresh display with VSync on never gets presents past its refresh (they would
// leave its range); with VSync off the cap chosen stands, tearing past the refresh accepted as on any display: Unlimited
// holds nothing, match refresh holds to the refresh.
[[nodiscard]] inline float paced_present_rate(float max_fps, unsigned vsync_interval, bool variable_refresh,
                                              double refresh_hz) noexcept {
    if (!variable_refresh) {
        return max_fps;
    }
    const auto refresh = static_cast<float>(refresh_hz);
    if (vsync_interval == 0u) {
        return max_fps > 0.0f ? max_fps : refresh;
    }
    return max_fps > 0.0f ? std::min(max_fps, refresh) : refresh;
}
// While the presents' proof runs (`probe_hz` above 0; render/variable_refresh.h) the pacer holds presents at the probe
// rate, or at the rate above where that is lower (the player's limit is never passed).
[[nodiscard]] inline float paced_proof_rate(float paced, double probe_hz) noexcept {
    if (probe_hz <= 0.0) {
        return paced;
    }
    const auto probe = static_cast<float>(probe_hz);
    return paced > 0.0f && std::isfinite(paced) ? std::min(paced, probe) : probe;
}
// The settings as Apply or the start's file sets them: the derived fields from the choices. Only the settings transaction
// and the start's loader can make the token (galaxy/ui/commit_token.h).
void set_render_config(const RenderConfig& cfg, const ui::CommitToken&);
// The engine's own writes (the files galaxy/ui/commit_token.h names): the fields as given, the choices from them.
void set_render_config(const RenderConfig& cfg, ui::EngineCaller = NEBULA_ENGINE_CALLER);

// Whether the renderer refines curved surfaces: the CURVED SURFACES row is offered and
// RenderConfig::curved_surfaces takes effect.
void set_curved_surfaces_offered(bool offered) noexcept;
[[nodiscard]] bool curved_surfaces_offered() noexcept;
// Whether the renderer draws the scene in a part of its targets: the DYNAMIC RESOLUTION row is offered and
// RenderConfig::dynamic_resolution takes effect.
void set_dynamic_resolution_offered(bool offered) noexcept;
[[nodiscard]] bool dynamic_resolution_offered() noexcept;
// Whether the renderer's device can trace (rt/rt_caps.h rt_capable, set beside the device's record): the RAY TRACING
// row is offered and RenderConfig::ray_tracing_enabled takes effect.
void set_ray_tracing_offered(bool offered) noexcept;
[[nodiscard]] bool ray_tracing_offered() noexcept;

// The scene target scale config.ini keeps for the next start. The overlay sets it with the live value so config.ini and the
// running renderer agree.
[[nodiscard]] RenderFeatureCaps get_render_feature_caps();
void set_render_feature_caps(const RenderFeatureCaps& caps);

// Both return RenderTimingConfig{}; runtime code uses get_frame_timing_config().
[[nodiscard]] RenderTimingConfig resolve_frame_timing_config_from_environment();
[[nodiscard]] const RenderTimingConfig& get_frame_timing_config();

// What the next start takes from config.ini: the graphics card and the renderer (set_next_start_choices).
struct StartChoices {
    std::array<char, 32> gpu{};
    unsigned renderer = 0;
    friend bool operator==(const StartChoices&, const StartChoices&) = default;
};
// config.ini as a whole. `output_lines`: the output's lines when it was written (0 not known), which the old key
// internal_height was worked out from for a render scale.
struct ConfigFile {
    RenderConfig render{};
    StartChoices start{};
    unsigned output_lines = 0;
    friend bool operator==(const ConfigFile&, const ConfigFile&) = default;
};
// Its settings, in the order the file has them (galaxy/ui/settings_keys.inc, SETTING_CONFIG), of a ConfigFile.
[[nodiscard]] std::span<const settings::Descriptor> config_descriptors();
// config.ini's text read over `before`: a key that is missing or no value keeps what `before` has, but for the next start's
// choices, which are then automatic. A key the file has twice is read twice: the last value it can read stands. The keys
// of 2.0.0 are taken in as settings_keys.inc says: its own ray tracing levels (ray_tracing_custom) load as Custom, each
// level as it was.
[[nodiscard]] ConfigFile read_config_text(std::string_view text, const ConfigFile& before);
[[nodiscard]] std::string config_text(const ConfigFile& file);
// The height 2.0.0 reads as a render scale: the nearest it offers to that part of `lines`; 0 at 100 % or with `lines` not
// known.
[[nodiscard]] unsigned old_internal_height(unsigned render_scale, unsigned lines) noexcept;
// The same of an internal resolution and a scale of it together: 2.0.0 has one height for both, and none beside an upscaler.
[[nodiscard]] unsigned old_internal_height(const RenderConfig& cfg, unsigned lines) noexcept;

// Reads config.ini (in the settings folder: --settings, else the data folder) if present; missing keys keep their defaults.
// Called once by the host before initialize().
void load_render_config_from_file();

// Writes the settings to the same config.ini. While a change waits for the player to keep it (hold_unconfirmed_settings),
// the file gets what ran before it.
bool save_render_config_to_file();
// The settings of scope Confirm (galaxy/ui/settings_keys.inc) as they were before a change the player has not kept yet;
// none when it is kept or gone.
void hold_unconfirmed_settings(const std::optional<RenderConfig>& before);
[[nodiscard]] std::filesystem::path render_config_file() noexcept;
// config.ini was written by something else since this process last read or wrote it.
[[nodiscard]] bool render_config_changed_outside() noexcept;

// load_render_config_from_file found no config.ini: this is the first start, and nothing the player chose exists yet.
[[nodiscard]] bool render_config_first_start() noexcept;
// The first start's internal height before it is measured (render_core.cpp's calibration): 480 on a GPU that shares the
// system's memory, else 1080; 0 (match display) when the output has no more lines than that.
[[nodiscard]] unsigned first_start_internal_height(bool shared_memory, unsigned output_lines) noexcept;
// Whether the scenery ends where the console's did: Original, and no ray tracing, whose shadows and reflections need what
// stands past the camera's reach.
[[nodiscard]] inline bool console_draw_distance(const RenderConfig& cfg) noexcept {
    return cfg.draw_distance == DrawDistance::Original && !cfg.ray_tracing_enabled;
}

// The PERFORMANCE preset: the 3D scene and the 2D layer at 480 lines and one enlarge at present, every optional pass off.
void apply_performance_preset(RenderConfig& cfg) noexcept;

// What a device's own defaults depend on, as the first start reads it.
struct DeviceDefaults {
    bool shared_memory = false;  // one memory for the CPU and the GPU
    unsigned output_lines = 0;   // the window's, or the display's in full screen
    double display_hz = 0.0;
    RefreshKind display_kind = RefreshKind::kUnknown;
};
// The NORMAL preset: everything PERFORMANCE changes as a first start on this device has it. Every other choice stays.
void apply_normal_preset(RenderConfig& cfg, const DeviceDefaults& device) noexcept;
// How the benchmark presents, at every step: the game at its own pace and Nebula's interpolated frames between its
// frames as fast as the device makes them, without VSync (kUnlimitedFrameRate). While a benchmark runs the GPU's
// generated-frame budget is not applied (RenderCore::interp_gpu_governor): each picture shows the moment it is drawn
// for, so the frame rate is what the device can show.
void apply_benchmark_presenting(RenderConfig& cfg) noexcept;

// A GPU's identity in config.ini's gpu key: PCI vendor, device and subsystem id in lowercase hex,
// "vvvv:dddd:ssssssss". The subsystem tells two boards of the same chip apart.
std::string gpu_identity(unsigned vendor_id, unsigned device_id, unsigned subsys_id);

// The gpu config.ini names, which the next start renders on. A reload takes it here and leaves RenderConfig::gpu as
// the session started; a save writes the one the menu chose (set_next_start_choices), else the value the file has at that moment
// (an edit made outside the game; this one when it cannot be read), never GALAXY_GPU.
std::string next_start_gpu();

// A GPU the renderer could run on: its gpu_identity() and its name (UTF-8).
struct GpuChoice {
    std::string identity;
    std::string name;
};
// The GPUs the renderer found at its start, in the order its automatic choice takes them (software renderers left
// out). Each backend records them as it chooses its device.
void record_gpu_choices(std::vector<GpuChoice> choices) noexcept;
[[nodiscard]] std::vector<GpuChoice> gpu_choices();
// Both of the next start's choices, as they are now and as Apply sets them (the file is written with the rest): a card of
// gpu_choices(), empty for the automatic choice, and the renderer it starts with. This session keeps the ones it started
// with.
[[nodiscard]] StartChoices next_start_choices();
void set_next_start_choices(const StartChoices& choices, const ui::CommitToken&);
// config.ini holds what Apply wrote: not a change made outside to take back in.
void note_render_config_written();
// The renderer config.ini names, which the next start takes (Windows: Nebula.exe hands the start to that renderer's
// program), as next_start_gpu keeps the gpu key; kAuto: the newest renderer the card runs.
[[nodiscard]] RendererKind next_start_renderer();
// The start's own: the renderer it was asked for cannot run (the menu's choice goes through set_next_start_choices).
bool choose_next_start_renderer(RendererKind renderer, ui::EngineCaller = NEBULA_ENGINE_CALLER);
// The renderer key as config.ini has it now, read before the rest of the settings load (a start's choice of program).
[[nodiscard]] RendererKind renderer_in_settings_file();

// Records the adapter the renderer runs on (adapter.ini beside config.ini) for the settings, which offer DLSS only
// on an NVIDIA RTX adapter: description (UTF-8), PCI vendor and device id and its gpu_identity().
void record_render_adapter(const char* description, unsigned vendor_id, unsigned device_id,
                           unsigned subsys_id) noexcept;
// The adapter record_render_adapter was last given (empty before the renderer starts).
struct RenderAdapter {
    std::string description;
    unsigned vendor_id = 0u;
    unsigned device_id = 0u;
    std::string driver;  // the driver's version as its maker writes it (record_render_driver); empty when not known
};
[[nodiscard]] RenderAdapter render_adapter();
// The driver's version for render_adapter(), after record_render_adapter (DXGI's user-mode driver version on Windows,
// VK_KHR_driver_properties' text or the decoded driverVersion with Vulkan; Metal has none: the system's version is the
// driver's).
void record_render_driver(std::string version) noexcept;
// When config.ini changed on disk since this process last read or wrote it (Nebula Settings saved it while the game
// runs), reads it over the live settings, as the in-game menu would apply them, and returns true.
bool reload_render_config_if_changed();
// A config.ini that could not be read when the game loaded it (held by another program, a drive's error) is written by
// nobody until it has been read: read here, and once it can be, its settings are taken and saves work again
// (save_render_config_to_file and the menu's Apply ask first). False: it still cannot be read.
bool read_held_render_config();

// Texture packs are mods (mods.h). TextureDumps beside config.ini takes dumps; empty when unknown.
[[nodiscard]] std::filesystem::path texture_dump_directory();
// The enabled mods' textures/ folders in load order (the host sets them at start); the generation changes with each
// set.
void set_texture_pack_mod_folders(std::vector<std::filesystem::path> folders, std::vector<std::uint32_t> categories_off = {});
// The disc's game id (RMGE01, RMGP01, RMGJ01, RMGK01; the host sets it at start, TexturePacks::kGameId until then): the packs'
// game folders and the dumps' are named by it.
void set_texture_pack_game_id(std::string id);
[[nodiscard]] std::string texture_pack_game_id();
[[nodiscard]] std::vector<std::filesystem::path> texture_pack_mod_folders();
// The categories (galaxy::textures::category_bit) off in each of them.
[[nodiscard]] std::vector<std::uint32_t> texture_pack_mod_categories_off();
[[nodiscard]] std::uint64_t texture_pack_mod_folders_generation() noexcept;
// HD movie replacements (movie_playback.h): the Movies folder beside config.ini, and
// the enabled mods' movies/ folders in load order (the host sets them at start).
[[nodiscard]] std::filesystem::path movie_directory();
// config.ini in the settings folder; empty when unknown.
[[nodiscard]] std::filesystem::path render_config_path();
// The shader caches' folder (Nebula\shadercache\RMGE01 in the local app data).
[[nodiscard]] std::filesystem::path shader_cache_directory();
void set_movie_mod_folders(std::vector<std::filesystem::path> folders);
[[nodiscard]] std::vector<std::filesystem::path> movie_mod_folders();
[[nodiscard]] std::uint64_t movie_mod_folders_generation() noexcept;

namespace detail {

inline std::atomic<unsigned> auto_upscaler_running{0u};


// The scale each mode of 2.0.0 stood for, by its number there.
inline constexpr unsigned kOldModeScales[6] = {100u, 67u, 58u, 50u, 33u, 77u};

inline unsigned runnable_upscaler(unsigned engine) noexcept {
#if defined(__APPLE__)
    // 6 MetalFX. The other systems' temporal upscalers (FSR 3, DLSS, XeSS) are not on Apple devices: a configuration that
    // names one runs the system's own.
    return engine >= 2u && engine <= 4u ? 6u : std::min(engine, 6u);
#else
    return std::min(engine, 5u);  // 5 SGSR 2; MetalFX (6) is the Metal renderer's
#endif
}

// The mode of 2.0.0 nearest to a scale (its number in kOldModeScales); DLSS has no ultra quality.
inline unsigned nearest_mode(unsigned percent, bool dlss) noexcept {
    unsigned best = 0u;
    unsigned nearest = ~0u;
    for (unsigned mode = 0; mode < std::size(kOldModeScales); ++mode) {
        if (dlss && mode == 5u) continue;
        const unsigned scale = kOldModeScales[mode];
        const unsigned distance = percent > scale ? percent - scale : scale - percent;
        if (distance < nearest) {
            nearest = distance;
            best = mode;
        }
    }
    return best;
}

}  // namespace detail

inline unsigned auto_upscaler() noexcept { return detail::auto_upscaler_running.load(std::memory_order_relaxed); }

// The temporal upscaler that runs for the one configured (RenderConfig::upscaler, engine numbering), given which of FSR 3,
// DLSS and XeSS can run on this device with what is installed: DLSS or XeSS that cannot (its files not installed or
// broken, another maker's card) gives way to FSR 3.1 at the same render scale (audit 05 2.5, U3), so a player whose
// download failed never gets a picture no upscaler enlarged under the chosen name; 0 where no temporal upscaler runs.
// The choice itself stays (cfg.upscaler, config.ini): once the files are installed the chosen one runs.
[[nodiscard]] constexpr unsigned temporal_upscaler_run(unsigned upscaler, bool fsr3, bool dlss, bool xess) noexcept {
    switch (upscaler) {
    case 2u: return fsr3 ? 2u : 0u;
    case 3u: return dlss ? 3u : fsr3 ? 2u : 0u;
    case 4u: return xess ? 4u : fsr3 ? 2u : 0u;
    default: return 0u;
    }
}
// Which one drew the last frames is the renderer's to say (upscaler_status.h).
[[nodiscard]] constexpr const char* temporal_upscaler_name(unsigned engine) noexcept {
    return engine == 2u ? "FSR 3.1" : engine == 3u ? "DLSS" : engine == 4u ? "XeSS" : engine == 5u ? "SGSR 2" : engine == 6u ? "MetalFX" : "none";
}

inline void derive_engine_fields(RenderConfig& cfg, unsigned auto_upscaler) noexcept {
    const GraphicsChoices& chosen = cfg.chosen;
    // Ray traced is its own picture: the raster lighting under it is the plain one, whatever was chosen before it.
    cfg.enhanced_lighting = chosen.look == Look::Enhanced;
    cfg.per_pixel_lighting = false;
    cfg.ray_tracing_enabled = chosen.look == Look::RayTraced;
    const RtLevels levels = rt_levels_chosen(chosen);
    cfg.ray_tracing_custom = chosen.rt_preset == RtPreset::Custom;
    for (unsigned p = 0; p < kRtParts; ++p) cfg.ray_tracing_levels[p] = levels[p];
    const unsigned named = static_cast<unsigned>(chosen.rt_preset);
    cfg.ray_tracing_quality = cfg.ray_tracing_custom ? static_cast<unsigned>(nearest_rt_preset(levels))
                                                     : named < kRtNamedPresets ? named : kRtPresetUnknownAs;
    cfg.ray_tracing_denoiser = static_cast<unsigned>(chosen.rt_denoiser);
    switch (chosen.present_mode) {
    case PresentMode::Vsync: cfg.vsync_interval = 1u; break;
    case PresentMode::Half: cfg.vsync_interval = 2u; break;
    case PresentMode::Fast:
    case PresentMode::Immediate: cfg.vsync_interval = 0u; break;
    }
    cfg.frame_generation = static_cast<unsigned>(chosen.frame_generation);
    cfg.upscaler = detail::runnable_upscaler(engine_upscaler(chosen.upscaler, auto_upscaler));
    cfg.temporal_quality = RenderConfig{}.temporal_quality;
    cfg.spatial_quality = RenderConfig{}.spatial_quality;
    const unsigned scale = render_scale_run(chosen.render_scale, engine_upscaler(chosen.upscaler, auto_upscaler), chosen.dlaa);
    if (chosen.upscaler == UpscalerChoice::Fsr1) {
        cfg.spatial_quality = detail::nearest_mode(scale, false);
    } else if (chosen.upscaler != UpscalerChoice::Off) {
        cfg.temporal_quality = detail::nearest_mode(scale, chosen.upscaler == UpscalerChoice::Dlss);
    }
}

} // namespace galaxy::render
