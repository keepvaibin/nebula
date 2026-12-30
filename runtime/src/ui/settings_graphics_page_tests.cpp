// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The GRAPHICS page's rows: what each shows and changes, on devices that run everything and on devices that run little.
// That every row's change is counted, applied and undone is settings_transaction_tests.cpp's.
#include "galaxy/ui/settings_graphics_page.h"
#include "galaxy/ui/upscaler_start.h"
#include "galaxy/math/latency_policy.h"

#if defined(_WINDOWS_) || defined(_INC_WINDOWS)
#error The shared graphics page must not include Windows.h
#endif

// The renderers' governor (far_scenery_rows), after the check: it reads the clock, which may bring Windows.h.
#include "galaxy/render/dynamic_resolution.h"

#include <algorithm>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace galaxy::ui;
using namespace galaxy::render;

constexpr Offer kRuns{true, nullptr};
constexpr Offer no(const char* why) { return {false, why}; }

// A PC without NVIDIA's features and without ray tracing.
Capabilities plain_pc() {
    return {.enhanced = kRuns,
            .ray_traced = no("NEEDS A GRAPHICS CARD THAT TRACES RAYS"),
            .upscalers = {kRuns, kRuns, kRuns, no("NEEDS AN NVIDIA RTX GPU"), no("NEEDS NEWER GPU FEATURES"), kRuns,
                          no("NOT WITH THIS RENDERER")},
            .ray_reconstruction = no("NEEDS AN NVIDIA RTX GPU"),
            .dlss_frames = no("NEEDS AN NVIDIA RTX GPU"),
            .fsr_frames = kRuns,
            .reflex = no("NEEDS AN NVIDIA GPU"),
            .present_fast = kRuns};
}
Capabilities nvidia_pc() {
    Capabilities can = plain_pc();
    can.ray_traced = can.ray_reconstruction = can.dlss_frames = can.reflex = kRuns;
    can.upscalers[kEngineDlss] = can.upscalers[kEngineXess] = kRuns;
    return can;
}

class Host final : public GraphicsPageHost {
public:
    Capabilities can = plain_pc();
    std::vector<unsigned> upscalers{0u, 1u, 2u, 5u};
    std::pair<unsigned, unsigned> output{1920u, 1080u};
    bool temporal = false;
    bool folders = true;
    bool clock_missing = false;
    bool missed = false;
    bool dynamic_offered = false;
    unsigned msaa_max = 8;
    unsigned refresh_hz = 144;
    bool generated = false;
    bool generated_waits = false;  // DLSS Frame Generation listed, not running yet (its files load at the next start, or download)
    bool rr_download = false, frames_download = false, downloaded = false;
    RtStart rt_start = RtStart::Running;
    UpscalerStart upscaler_start = UpscalerStart::Expected;
    unsigned upscaler_seen = 0;
    mutable int opened = -1;
    unsigned largest = 16384u;  // the device's largest picture
    bool curved_offered = false;
    DeviceDefaults device{false, 2160u, 60.0, RefreshKind::kFixed};
    GraphicsPageState query(const RenderConfig& render) const override {
        GraphicsPageState state{.can = can, .upscalers = upscalers, .output_size = output, .sizes = {}};
        state.sizes.target = internal_extent(output.first, output.second, render.internal_height, largest);
        state.sizes.scene = scaled_extent(state.sizes.target, render_scale_fraction(render_scale_run(render.chosen.render_scale, render.upscaler, render.chosen.dlaa)), largest);
        state.dlss_supported = can.upscalers[kEngineDlss].runs;
        state.xess_supported = can.upscalers[kEngineXess].runs;
        state.msaa_max_samples = msaa_max;
        state.frame_rates.refresh_hz = refresh_hz;
        state.frame_rates.display_clock_missing = clock_missing;
        state.frame_rates.generated_offered = state.frame_rates.generated_supported = generated;
        if (generated_waits) state.frame_rates.generated_offered = true;
        state.rr_download = rr_download;
        state.dlss_frames_download = frames_download;
        state.dlss_downloaded = downloaded;
        state.frame_rates.fsr_generation_offered = generated;
        state.target_missed = missed;
        state.dynamic_resolution_offered = dynamic_offered;
        state.temporal_upscaling = temporal;
        state.folders_open = folders;
        state.curved_surfaces_offered = curved_offered;
        state.device = device;
        state.anti_aliasing_text = "ANTI-ALIASING: OFF";
        state.texture_packs = {7, 2, true, {}, {}};
        state.rt_start = rt_start;
        state.upscaler_start = upscaler_start;
        state.upscaler_seen = upscaler_seen;
        return state;
    }
    void open_folder(GraphicsFolder folder) const override { opened = static_cast<int>(folder); }
};

void check(bool value, const std::string& text) {
    if (!value) throw std::runtime_error(text);
}
SettingsRow& row(std::vector<SettingsRow>& rows, const char* label) {
    const auto found = std::find_if(rows.begin(), rows.end(), [label](const auto& r) { return !r.heading && r.label == label; });
    if (found == rows.end()) throw std::runtime_error(std::string("no row ") + label);
    return *found;
}
bool has(const std::vector<SettingsRow>& rows, const char* label) {
    return std::any_of(rows.begin(), rows.end(), [label](const auto& r) { return !r.heading && r.label == label; });
}
std::size_t at(const std::vector<SettingsRow>& rows, const char* label) {
    return static_cast<std::size_t>(
        std::find_if(rows.begin(), rows.end(), [label](const auto& r) { return !r.heading && r.label == label; }) - rows.begin());
}
// `row` of the page `config` shows, stepped.
void step(const Host& host, RenderConfig& config, const char* label, int delta) {
    auto rows = graphics_page(config, host);
    row(rows, label).change(config, delta);
}
std::string value_of(const Host& host, const RenderConfig& config, const char* label) {
    auto rows = graphics_page(config, host);
    return row(rows, label).value;
}
std::vector<std::string> row_buttons(const Host& host, const RenderConfig& config) {
    auto rows = graphics_page(config, host);
    return row(rows, "PRESET").buttons;
}
std::string help_of(const Host& host, const RenderConfig& config, const char* label) {
    auto rows = graphics_page(config, host);
    return row(rows, label).help;
}
RenderConfig config_of(UpscalerChoice upscaler, Look look = Look::Original) {
    RenderConfig config;
    config.chosen.upscaler = upscaler;
    config.chosen.look = look;
    derive_engine_fields(config, 0u);
    return config;
}

void look_rows() {
    Host host;
    RenderConfig config = config_of(UpscalerChoice::Off);
    check(value_of(host, config, "LOOK") == "ORIGINAL", "the first look");
    check(help_of(host, config, "LOOK").find("RAY TRACED: NEEDS A GRAPHICS CARD THAT TRACES RAYS") != std::string::npos,
          "the look this device cannot show is named with what it needs");
    step(host, config, "LOOK", 1);
    check(config.chosen.look == Look::Enhanced && config.enhanced_lighting && !config.ray_tracing_enabled, "ENHANCED, and the fields the renderers read");
    step(host, config, "LOOK", 1);
    check(config.chosen.look == Look::Enhanced, "no step to a look the device cannot show");
    auto rows = graphics_page(config, host);
    check(!has(rows, "RAY TRACING PRESET") && !has(rows, "  DENOISER") && !has(rows, "  LANDING SHADOW"), "no ray tracing rows without it");
    for (const char* gone : {"LIGHTING", "QUALITY MODE", "SGSR 2 MODE", "  SUN SHADOWS", "  LOCAL LIGHTS",
                             "  GLOBAL ILLUMINATION", "  REFLECTIONS", "  WATER, GLASS AND CRYSTALS", "  FOG AND LIGHT BEAMS"}) {
        check(!has(rows, gone), std::string(gone) + " is another row now");
    }
    // A file from a device that traces: the choice stays and says why it does not run.
    config.chosen.look = Look::RayTraced;
    derive_engine_fields(config, 0u);
    check(value_of(host, config, "LOOK") == "RAY TRACED (NEEDS A GRAPHICS CARD THAT TRACES RAYS)", "a look that cannot run says why");
    rows = graphics_page(config, host);
    check(has(rows, "MSAA") && has(rows, "AMBIENT OCCLUSION") && !has(rows, "RAY TRACING PRESET"), "and the page is the look that runs");
    host.can = nvidia_pc();
    rows = graphics_page(config, host);
    check(value_of(host, config, "LOOK") == "RAY TRACED", "with the device that traces it runs");
    check(!has(rows, "MSAA") && !has(rows, "AMBIENT OCCLUSION") && has(rows, "ANTI-ALIASING"),
          "ray traced: no MSAA and no screen-space occlusion (the renderers take neither under it)");
    static constexpr const char* kParts[] = {"  SUN SHADOWS", "  LOCAL AND EMISSIVE LIGHTS", "  SKY AND INDIRECT LIGHTING",
                                             "  REFLECTIONS", "  WATER, GLASS AND CRYSTALS", "  VOLUMETRICS"};
    bool in_order = at(rows, "RAY TRACING PRESET") == at(rows, "LOOK") + 1u;
    for (std::size_t p = 0; p < std::size(kParts); ++p) in_order = in_order && at(rows, kParts[p]) == at(rows, "RAY TRACING PRESET") + 1u + p;
    check(in_order && at(rows, "  DENOISER") == at(rows, "LOOK") + 8u && at(rows, "  LANDING SHADOW") == at(rows, "LOOK") + 9u,
          "under the look: the preset, its six parts in order, then the denoiser and the landing shadow");
    check(value_of(host, config, "RAY TRACING PRESET") == "HIGH", "High by default");
    for (const char* part : kParts) check(value_of(host, config, part) == "HIGH", std::string(part) + " shows High's level");
    step(host, config, "RAY TRACING PRESET", 1);
    check(config.chosen.rt_preset == RtPreset::Ultra && config.ray_tracing_quality == 3u && config.ray_tracing_levels[2] == 4u &&
              value_of(host, config, "  VOLUMETRICS") == "ULTRA",
          "Ultra: every part at Ultra");
    // Up past Ultra is Custom: the levels kept, High's to start with; up past Custom stays.
    step(host, config, "RAY TRACING PRESET", 1);
    check(config.chosen.rt_preset == RtPreset::Custom && value_of(host, config, "RAY TRACING PRESET") == "CUSTOM" &&
              config.ray_tracing_custom && config.ray_tracing_levels[0] == 3u,
          "up past Ultra is Custom, its levels High's until changed");
    step(host, config, "RAY TRACING PRESET", 1);
    check(config.chosen.rt_preset == RtPreset::Custom, "and up past Custom stays there");
    // A part changed from Low: Custom, Low's other five kept.
    for (int s = 0; s < 6; ++s) step(host, config, "RAY TRACING PRESET", -1);
    check(config.chosen.rt_preset == RtPreset::Low && config.ray_tracing_enabled, "down past Low stays Low, still ray traced");
    check(value_of(host, config, "  SUN SHADOWS") == "MEDIUM" && value_of(host, config, "  VOLUMETRICS") == "OFF", "Low's parts shown");
    step(host, config, "  REFLECTIONS", 1);
    check(config.chosen.rt_preset == RtPreset::Custom && value_of(host, config, "RAY TRACING PRESET") == "CUSTOM" &&
              value_of(host, config, "  REFLECTIONS") == "MEDIUM" && value_of(host, config, "  SUN SHADOWS") == "MEDIUM" &&
              value_of(host, config, "  LOCAL AND EMISSIVE LIGHTS") == "LOW" && value_of(host, config, "  VOLUMETRICS") == "OFF",
          "a part changed makes Custom, the other five as they were");
    check(config.ray_tracing_custom && config.ray_tracing_levels[3] == 2u && config.ray_tracing_levels[5] == 0u, "and Custom's levels run");
    step(host, config, "  REFLECTIONS", -1);
    check(config.chosen.rt_preset == RtPreset::Custom, "set back to Low's levels it stays Custom");
    step(host, config, "  VOLUMETRICS", -1);
    check(config.chosen.rt_preset == RtPreset::Custom && config.chosen.rt_custom_levels[5] == 0u, "a step past the end changes nothing");
    step(host, config, "  VOLUMETRICS", 1);
    step(host, config, "RAY TRACING PRESET", -1);
    check(config.chosen.rt_preset == RtPreset::Ultra && value_of(host, config, "  VOLUMETRICS") == "ULTRA", "a named preset shows its own levels");
    step(host, config, "RAY TRACING PRESET", 1);
    check(config.chosen.rt_preset == RtPreset::Custom && value_of(host, config, "  VOLUMETRICS") == "LOW" &&
              value_of(host, config, "  LOCAL AND EMISSIVE LIGHTS") == "LOW",
          "and Custom again brings its levels back");
    // A named preset over a profile, a part changed: from the preset's levels, not the old profile.
    step(host, config, "RAY TRACING PRESET", -1);
    step(host, config, "  SUN SHADOWS", -1);
    check(config.chosen.rt_preset == RtPreset::Custom && value_of(host, config, "  SUN SHADOWS") == "HIGH" &&
              value_of(host, config, "  VOLUMETRICS") == "ULTRA",
          "a part changed from Ultra starts from Ultra's levels");
    for (const char* part : kParts) check(!help_of(host, config, part).empty(), std::string(part) + " says what it does");

    // The applied ray tracing still getting ready: the preset row says so, and how it will start; tracing, nothing.
    const auto says = [&](const char* words) { return help_of(host, config, "RAY TRACING PRESET").find(words) != std::string::npos; };
    check(!says("PREPARED") && !says("NEXT AREA LOAD"), "nothing said while it traces");
    host.rt_start = RtStart::Preparing;
    check(says(". RAY TRACING IS BEING PREPARED AND STARTS BY ITSELF") && !says("NEXT AREA LOAD"), "preparing is said");
    host.rt_start = RtStart::NextLoad;
    check(says(". RAY TRACING STARTS AT THE NEXT AREA LOAD. PLAY NEVER WAITS FOR ITS SHADERS") && !says("PREPARED"),
          "the next load is said");
    check(help_of(host, config, "RAY TRACING PRESET").rfind("HIGHER PRESETS TRACE MORE LIGHT", 0) == 0u, "after what the row is for");
    host.rt_start = RtStart::Running;
}

// The renderer's account as the page reads it: of the setting in use only, and nothing running unless the renderer said so.
void upscaler_account() {
    using S = galaxy::render::UpscalerState;
    const auto of = [](S state, unsigned requested, unsigned engine, unsigned chosen) {
        galaxy::render::UpscalerStatus status;
        status.state = state;
        status.requested = static_cast<std::uint8_t>(requested);
        status.engine = static_cast<std::uint8_t>(engine);
        return upscaler_start(galaxy::render::unpack_upscaler_status(galaxy::render::pack(status)), chosen);
    };
    const auto expected = std::pair{UpscalerStart::Expected, 0u};
    check(of(S::Running, 3u, 3u, 3u) == std::pair{UpscalerStart::Running, 3u}, "the chosen one draws");
    check(of(S::Running, 3u, 2u, 3u) == std::pair{UpscalerStart::Running, 2u}, "another draws in its place");
    check(of(S::Running, 3u, 1u, 3u) == std::pair{UpscalerStart::Running, 1u}, "the spatial one draws in its place");
    check(of(S::Making, 3u, 3u, 3u) == std::pair{UpscalerStart::Preparing, 0u}, "being made");
    check(of(S::Failed, 4u, 4u, 4u) == std::pair{UpscalerStart::Failed, 0u}, "it could not be made");
    check(of(S::Waiting, 3u, 3u, 3u) == expected, "no scene of late: only expected");
    check(of(S::Off, 0u, 0u, 0u) == expected, "none asked for");
    for (const S state : {S::Making, S::Running, S::Failed}) {
        check(of(state, 3u, 3u, 2u) == expected, "a draft with another one is told nothing of the one in use");
    }
}

// D-29: the row names the upscaler of the picture on the screen, not the one this device was expected to run.
void upscaler_seen_running() {
    static_assert(temporal_upscaler_now(3u, UpscalerStart::Running, 1u) == 0u, "the spatial one runs: no temporal one does");
    static_assert(temporal_upscaler_now(3u, UpscalerStart::Expected, 0u) == 3u && temporal_upscaler_now(3u, UpscalerStart::Preparing, 0u) == 3u);
    static_assert(temporal_upscaler_now(3u, UpscalerStart::Running, 2u) == 2u && temporal_upscaler_now(6u, UpscalerStart::Running, 6u) == 6u);
    static_assert(temporal_upscaler_now(3u, UpscalerStart::Failed, 0u) == 0u);
    Host host;
    host.can = nvidia_pc();
    RenderConfig config = config_of(UpscalerChoice::Dlss, Look::Original);
    const auto says = [&](const char* words) { return help_of(host, config, "UPSCALING").find(words) != std::string::npos; };
    const std::string expected = value_of(host, config, "UPSCALING");
    check(expected == "DLSS" && !says("PREPARED") && !says("COULD NOT"), "before a scene: the one this device would run: " + expected);
    host.upscaler_start = UpscalerStart::Preparing;
    check(value_of(host, config, "UPSCALING") == "DLSS" && says(". THE UPSCALER IS BEING PREPARED AND STARTS BY ITSELF"), "being made is said");
    host.upscaler_start = UpscalerStart::Running;
    host.upscaler_seen = kEngineDlss;
    check(value_of(host, config, "UPSCALING") == "DLSS" && !says("PREPARED") && !says("COULD NOT"), "it runs: nothing more said");
    host.upscaler_seen = 2u;
    check(value_of(host, config, "UPSCALING") == "FSR 3 (DLSS: NOT HERE)", "another runs in its place: " + value_of(host, config, "UPSCALING"));
    host.upscaler_start = UpscalerStart::Failed;
    host.upscaler_seen = 0u;
    check(value_of(host, config, "UPSCALING") == "DLSS (NOT RUNNING)" && says(". THE UPSCALER COULD NOT START. ANOTHER ONE MAY RUN HERE"),
          "one that failed is not said to run: " + value_of(host, config, "UPSCALING"));
    config.chosen.upscaler = UpscalerChoice::Auto;
    host.upscaler_start = UpscalerStart::Running;
    host.upscaler_seen = 2u;
    check(value_of(host, config, "UPSCALING") == "AUTO (FSR 3)", "AUTO names the one on the screen: " + value_of(host, config, "UPSCALING"));
}

void denoiser_and_landing() {
    Host host;
    host.can = nvidia_pc();
    host.can.ray_reconstruction = no("NEEDS ITS DLSS FILES");
    RenderConfig config = config_of(UpscalerChoice::Dlss, Look::RayTraced);
    check(value_of(host, config, "  DENOISER") == "AUTO (BUILT-IN)", "AUTO by default, saying what it runs");
    step(host, config, "  DENOISER", 1);
    check(config.chosen.rt_denoiser == RtDenoiser::BuiltIn, "without Ray Reconstruction, AUTO steps to the game's own filters");
    step(host, config, "  DENOISER", 1);
    check(config.chosen.rt_denoiser == RtDenoiser::BuiltIn, "the last choice stays at the end");
    step(host, config, "  DENOISER", -1);
    check(config.chosen.rt_denoiser == RtDenoiser::Auto, "and steps back to AUTO");
    config.chosen.rt_denoiser = RtDenoiser::RayReconstruction;
    check(value_of(host, config, "  DENOISER") == "RAY RECONSTRUCTION (NEEDS ITS DLSS FILES)", "a choice that cannot run says why");
    host.can.ray_reconstruction = kRuns;
    check(value_of(host, config, "  DENOISER") == "RAY RECONSTRUCTION", "with DLSS and its files it runs");
    config.chosen.upscaler = UpscalerChoice::Fsr3;
    check(value_of(host, config, "  DENOISER") == "RAY RECONSTRUCTION (NEEDS DLSS)", "without DLSS upscaling it says it needs it");
    config = config_of(UpscalerChoice::Dlss, Look::RayTraced);
    for (const RtDenoiser expected : {RtDenoiser::RayReconstruction, RtDenoiser::BuiltIn, RtDenoiser::BuiltIn}) {
        step(host, config, "  DENOISER", 1);
        check(config.chosen.rt_denoiser == expected, "AUTO, RAY RECONSTRUCTION, BUILT-IN, the end");
    }
    // The mark under the player: OFF, AIRBORNE (by default), CLASSIC, with its ends.
    check(value_of(host, config, "  LANDING SHADOW") == "AIRBORNE", "AIRBORNE by default");
    step(host, config, "  LANDING SHADOW", 1);
    step(host, config, "  LANDING SHADOW", 1);
    check(config.ray_tracing_landing_shadow == RenderConfig::kRtLandingShadowClassic, "CLASSIC is the end");
    for (int s = 0; s < 4; ++s) step(host, config, "  LANDING SHADOW", -1);
    check(config.ray_tracing_landing_shadow == RenderConfig::kRtLandingShadowOff, "OFF is the start");
    config.ray_tracing_landing_shadow = 7u;
    check(value_of(host, config, "  LANDING SHADOW") == "CLASSIC", "a number past the end shows CLASSIC");
    step(host, config, "  LANDING SHADOW", -1);
    check(config.ray_tracing_landing_shadow == RenderConfig::kRtLandingShadowAirborne, "and steps from there");
    step(host, config, "LOOK", -1);
    auto rows = graphics_page(config, host);
    check(!has(rows, "  LANDING SHADOW") && config.ray_tracing_landing_shadow == RenderConfig::kRtLandingShadowAirborne,
          "another look hides the row and keeps its choice");
}

// The DLSS MODE row and the choices that bring one another (gold6 playtest 2026-12-20): Ray Reconstruction in one step,
// DLSS's mode in view at once, the player's latest action standing, and a step past a choice undoing what it brought.
void dlss_mode_workflow() {
    Host host;
    host.can = nvidia_pc();
    host.upscalers = {0u, 1u, 2u, 3u, 4u, 5u};
    host.output = {3840u, 2160u};
    const auto mode_under_upscaling = [&host](const RenderConfig& config) {
        auto rows = graphics_page(config, host);
        return has(rows, "  DLSS MODE") && at(rows, "  DLSS MODE") == at(rows, "UPSCALING") + 1u;
    };
    // A clean profile, traced, no upscaler: RAY RECONSTRUCTION brings DLSS at QUALITY, in the same draft.
    RenderConfig config = config_of(UpscalerChoice::Off, Look::RayTraced);
    check(!has(graphics_page(config, host), "  DLSS MODE"), "no DLSS MODE without DLSS");
    const RenderConfig clean = config;
    step(host, config, "  DENOISER", 1);
    check(config.chosen.rt_denoiser == RtDenoiser::RayReconstruction, "AUTO steps to RAY RECONSTRUCTION");
    check(config.chosen.upscaler == UpscalerChoice::Dlss && config.chosen.render_scale == 67u, "it chooses DLSS at QUALITY with it");
    check(config.chosen.frame_generation == FrameGeneration::Off, "and never turns frame generation on");
    check(mode_under_upscaling(config), "DLSS MODE shows right under UPSCALING");
    check(value_of(host, config, "  DLSS MODE") == "QUALITY (67%)", "named with its scale");
    check(value_of(host, config, "  DENOISER") == "RAY RECONSTRUCTION", "and it runs");
    check(help_of(host, config, "  DENOISER").rfind("DLSS UPSCALING IS ON FOR RAY RECONSTRUCTION", 0) == 0, "the row says what it did");
    check(help_of(host, config, "UPSCALING").rfind("DLSS UPSCALING IS ON FOR RAY RECONSTRUCTION", 0) == 0, "and so does UPSCALING");
    check(help_of(host, config, "  DLSS MODE").find("DRAWS 2560X1440, DLSS MAKES 3840X2160") != std::string::npos,
          "the sizes drawn and made");
    // A step past it gives everything back.
    step(host, config, "  DENOISER", 1);
    check(config.chosen.rt_denoiser == RtDenoiser::BuiltIn && config.chosen.upscaler == UpscalerChoice::Off &&
              config.chosen.render_scale == 100u,
          "past RAY RECONSTRUCTION the upscaler and scale come back");
    check(host.link.kind == GraphicsLinkKind::None, "and nothing is said any more");
    step(host, config, "  DENOISER", -1);
    check(config.chosen.rt_denoiser == RtDenoiser::RayReconstruction && config.chosen.upscaler == UpscalerChoice::Dlss,
          "back from BUILT-IN it brings DLSS again");
    step(host, config, "  DENOISER", -1);
    check(config.chosen == clean.chosen, "and on to AUTO is no change at all");
    // A change of the player's own in between keeps what was brought: here the mode.
    step(host, config, "  DENOISER", 1);
    step(host, config, "  DLSS MODE", 1);
    check(config.chosen.render_scale == 58u && value_of(host, config, "RENDER SCALE").rfind("58%", 0) == 0,
          "DLSS MODE and RENDER SCALE are one value");
    step(host, config, "  DENOISER", 1);
    check(config.chosen.upscaler == UpscalerChoice::Dlss && config.chosen.render_scale == 58u, "an edited DLSS is the player's own");

    // FSR's frame generation cannot run with DLSS: it goes off, said; DLSS's is never turned on.
    config = config_of(UpscalerChoice::Fsr3, Look::RayTraced);
    config.chosen.frame_generation = FrameGeneration::Fsr;
    step(host, config, "  DENOISER", 1);
    check(config.chosen.upscaler == UpscalerChoice::Dlss && config.chosen.frame_generation == FrameGeneration::Off,
          "FSR frame generation goes off with DLSS");
    check(help_of(host, config, "  DENOISER").find("FSR FRAME GENERATION IS OFF WITH DLSS") != std::string::npos, "and says so");
    step(host, config, "  DENOISER", -1);
    check(config.chosen.upscaler == UpscalerChoice::Fsr3 && config.chosen.frame_generation == FrameGeneration::Fsr,
          "stepping back brings FSR and its frames back");

    // The owner's profile: High, DLSS at 77 percent, BUILT-IN. Opening changes nothing; 77 is ULTRA QUALITY, kept by RR.
    config = config_of(UpscalerChoice::Dlss, Look::RayTraced);
    config.chosen.render_scale = 77u;
    config.chosen.rt_denoiser = RtDenoiser::BuiltIn;
    derive_engine_fields(config, 0u);
    const RenderConfig owner = config;
    (void)graphics_page(config, host);
    check(config == owner, "opening the page changes no setting");
    check(value_of(host, config, "  DLSS MODE") == "ULTRA QUALITY (77%)", "77 percent is ULTRA QUALITY");
    check(help_of(host, config, "  DLSS MODE").find("DLSS RUNS AT") == std::string::npos, "and runs as it is");
    step(host, config, "  DENOISER", -1);
    check(config.chosen.rt_denoiser == RtDenoiser::RayReconstruction && config.chosen.render_scale == 77u &&
              config.chosen.upscaler == UpscalerChoice::Dlss,
          "Ray Reconstruction keeps the player's DLSS and size");
    // Away from DLSS: the upscaler chosen stands, the denoiser goes back to AUTO and says so.
    step(host, config, "UPSCALING", 1);
    check(config.chosen.upscaler == UpscalerChoice::Xess && config.chosen.rt_denoiser == RtDenoiser::Auto,
          "another upscaler stands; RAY RECONSTRUCTION gives way to AUTO");
    check(value_of(host, config, "  DENOISER") == "AUTO (BUILT-IN)", "which says what runs");
    check(help_of(host, config, "UPSCALING").rfind("RAY RECONSTRUCTION NEEDS DLSS. THE DENOISER IS BACK ON AUTO", 0) == 0,
          "UPSCALING says why");
    check(!has(graphics_page(config, host), "  DLSS MODE"), "DLSS MODE goes with DLSS");
    step(host, config, "UPSCALING", -1);
    check(config.chosen.upscaler == UpscalerChoice::Dlss && config.chosen.rt_denoiser == RtDenoiser::RayReconstruction &&
              config.chosen.render_scale == 77u,
          "back to DLSS brings RAY RECONSTRUCTION back");
    // BUILT-IN alone keeps DLSS.
    step(host, config, "  DENOISER", 1);
    check(config.chosen.rt_denoiser == RtDenoiser::BuiltIn && config.chosen.upscaler == UpscalerChoice::Dlss, "BUILT-IN keeps DLSS");

    // DLSS MODE's steps: DLAA (#147), the five modes and no other (gold6 playtest, 2026-12-21), with their ends.
    config.chosen.render_scale = 77u;
    for (int again = 0; again < 2; ++again) {
        step(host, config, "  DLSS MODE", -1);
        check(config.chosen.render_scale == 100u && config.chosen.dlaa && value_of(host, config, "  DLSS MODE") == "DLAA (100%)",
              "DLAA is the end");
    }
    check(config.temporal_quality == 0u, "DLSS runs its DLAA mode");
    check(help_of(host, config, "  DLSS MODE").rfind("DLAA DRAWS EVERY PIXEL", 0) == 0 &&
              help_of(host, config, "  DLSS MODE").find("DRAWS 3840X2160, DLSS MAKES 3840X2160") != std::string::npos &&
              help_of(host, config, "  DLSS MODE").find("DLSS RUNS AT") == std::string::npos,
          "and it draws the whole size");
    for (const unsigned expected : {77u, 67u, 58u, 50u, 33u, 33u}) {
        step(host, config, "  DLSS MODE", 1);
        check(config.chosen.render_scale == expected && !config.chosen.dlaa,
              "ULTRA QUALITY, QUALITY, BALANCED, PERFORMANCE, ULTRA PERFORMANCE, the end");
    }
    check(value_of(host, config, "  DLSS MODE") == "ULTRA PERFORMANCE (33%)", "the last mode");
    for (const unsigned expected : {50u, 58u, 67u, 77u}) {
        step(host, config, "  DLSS MODE", -1);
        check(config.chosen.render_scale == expected, "and back up to ULTRA QUALITY");
    }
    // A scale that is no mode (a config.ini's) runs at the nearest mode, and the row names that mode: never CUSTOM,
    // never a size DLSS does not run, and never DLAA, which only the player's own choice of it is: a 100 left over from no
    // upscaler runs as it always has.
    struct Nearest {
        unsigned asked;
        const char* named;
        const char* said;
    };
    const Nearest nearest[] = {{25u, "ULTRA PERFORMANCE (33%)", "DLSS RUNS AT 33%"}, {40u, "ULTRA PERFORMANCE (33%)", "DLSS RUNS AT 33%"},
                               {42u, "PERFORMANCE (50%)", "DLSS RUNS AT 50%"},        {54u, "BALANCED (58%)", "DLSS RUNS AT 58%"},
                               {62u, "BALANCED (58%)", "DLSS RUNS AT 58%"},           {63u, "QUALITY (67%)", "DLSS RUNS AT 67%"},
                               {72u, "ULTRA QUALITY (77%)", "DLSS RUNS AT 77%"},      {85u, "ULTRA QUALITY (77%)", "DLSS RUNS AT 77%"},
                               {100u, "ULTRA QUALITY (77%)", "DLSS RUNS AT 77%"},     {200u, "ULTRA QUALITY (77%)", "DLSS RUNS AT 77%"}};
    for (const Nearest& n : nearest) {
        config.chosen.render_scale = n.asked;
        check(value_of(host, config, "  DLSS MODE") == n.named, "a scale of no mode names the mode DLSS runs");
        check(help_of(host, config, "  DLSS MODE").find(n.said) != std::string::npos, "and says the scale it runs at");
    }
    for (unsigned asked = galaxy::render::kRenderScaleMin; asked <= galaxy::render::kRenderScaleMax; ++asked) {
        config.chosen.render_scale = asked;
        const std::string value = value_of(host, config, "  DLSS MODE");
        bool listed = false;
        for (const DlssModeName& mode : kDlssModes) {
            listed = listed || value == std::string(mode.name) + " (" + std::to_string(mode.scale) + "%)";
        }
        check(listed, "every scale shows one of the row's modes");
    }
    // From such a 100, a step up is DLAA and a step down QUALITY.
    config.chosen.render_scale = 100u;
    step(host, config, "  DLSS MODE", -1);
    check(config.chosen.dlaa && value_of(host, config, "  DLSS MODE") == "DLAA (100%)", "a step up from it is DLAA");
    // DLAA is DLSS's alone: another upscaler at 100 draws the whole size as before, and DLSS chosen again is DLAA again.
    step(host, config, "UPSCALING", 1);
    check(config.chosen.upscaler == UpscalerChoice::Xess && config.chosen.render_scale == 100u, "XeSS at 100");
    step(host, config, "UPSCALING", -1);
    check(value_of(host, config, "  DLSS MODE") == "DLAA (100%)", "and back to DLAA");
    // RENDER SCALE under DLSS steps through the same modes and ends at DLAA.
    config.chosen.render_scale = 67u;
    step(host, config, "RENDER SCALE", 1);
    check(config.chosen.render_scale == 77u && !config.chosen.dlaa, "RENDER SCALE up to 77");
    for (int again = 0; again < 2; ++again) {
        step(host, config, "RENDER SCALE", 1);
        check(config.chosen.render_scale == 100u && config.chosen.dlaa, "to DLAA, and no further with DLSS");
    }
    step(host, config, "RENDER SCALE", -1);
    check(config.chosen.render_scale == 77u && !config.chosen.dlaa, "and down from it");

    // AUTO that runs DLSS shows its mode; choosing one makes the upscaler DLSS, said.
    config = config_of(UpscalerChoice::Auto, Look::RayTraced);
    check(mode_under_upscaling(config), "AUTO running DLSS shows the mode");
    check(help_of(host, config, "  DLSS MODE").find("AUTO RUNS DLSS ON THIS DEVICE") != std::string::npos, "and says AUTO runs it");
    step(host, config, "  DLSS MODE", 1);
    check(config.chosen.upscaler == UpscalerChoice::Dlss && config.chosen.render_scale == 67u, "a mode chosen pins DLSS");
    check(help_of(host, config, "  DLSS MODE").rfind("UPSCALING IS NOW DLSS INSTEAD OF AUTO", 0) == 0, "and says so");

    // An older file's Ray Reconstruction with no upscaler: kept as it is, saying what runs.
    config = config_of(UpscalerChoice::Off, Look::RayTraced);
    config.chosen.rt_denoiser = RtDenoiser::RayReconstruction;
    const RenderConfig legacy = config;
    check(value_of(host, config, "  DENOISER") == "RAY RECONSTRUCTION (NEEDS DLSS)" && config == legacy, "kept, saying it needs DLSS");
    check(help_of(host, config, "  DENOISER").find("THE BUILT-IN DENOISER RUNS UNTIL UPSCALING IS DLSS") != std::string::npos,
          "and what runs meanwhile");

    // No DLSS here: no Ray Reconstruction to choose, no DLSS MODE, nothing brought.
    Host plain;
    config = config_of(UpscalerChoice::Fsr3, Look::Enhanced);
    check(!has(graphics_page(config, plain), "  DLSS MODE"), "no DLSS MODE where DLSS is not listed");
    // DLSS listed with its files still to download: the mode shows, and says DLSS is not running yet.
    host.can.upscalers[kEngineDlss] = no(nullptr);
    host.can.ray_reconstruction = no("NEEDS ITS DLSS FILES");
    config = config_of(UpscalerChoice::Dlss, Look::RayTraced);
    check(help_of(host, config, "  DLSS MODE").find("DLSS NEEDS TO BE DOWNLOADED FIRST") != std::string::npos,
          "a DLSS still to download never reads as running");
    // The player's own DLSS at their own size, not running yet (its files to download): Ray Reconstruction keeps both.
    host.rr_download = true;
    config.chosen.render_scale = 77u;
    config.chosen.rt_denoiser = RtDenoiser::Auto;
    derive_engine_fields(config, 0u);
    step(host, config, "  DENOISER", 1);
    check(config.chosen.rt_denoiser == RtDenoiser::RayReconstruction && config.chosen.upscaler == UpscalerChoice::Dlss &&
              config.chosen.render_scale == 77u,
          "Ray Reconstruction keeps a DLSS choice and its 77% while DLSS waits for its files");
    host.rr_download = false;
}

// An older DLSS folder (before Ray Reconstruction, or DLSS alone) on an RTX GPU: the parts it lacks are offered for
// download on their own rows, and AUTO says what runs instead of Ray Reconstruction until they are in.
void dlss_part_downloads() {
    Host host;
    host.can = nvidia_pc();
    host.can.ray_reconstruction = no("NEEDS ITS DLSS FILES");
    host.rr_download = true;
    RenderConfig config = config_of(UpscalerChoice::Dlss, Look::RayTraced);
    check(value_of(host, config, "  DENOISER") == "AUTO (BUILT-IN)", "AUTO with DLSS upscaling says the built-in denoiser runs");
    check(help_of(host, config, "  DENOISER").find(". RAY RECONSTRUCTION NEEDS ITS DLSS FILES. CHOOSE IT TO DOWNLOAD THEM") !=
              std::string::npos,
          "and how to get Ray Reconstruction");
    check(help_of(host, config, "  DENOISER").rfind("REMOVES NOISE FROM RAY TRACING", 0) == 0u, "after what the row is for");
    step(host, config, "  DENOISER", 1);
    check(config.chosen.rt_denoiser == RtDenoiser::RayReconstruction, "Ray Reconstruction is listed while its files are missing");
    check(value_of(host, config, "  DENOISER") == "RAY RECONSTRUCTION (DOWNLOAD)", "and says it is to download");
    host.downloaded = true;
    check(value_of(host, config, "  DENOISER") == "RAY RECONSTRUCTION (AFTER RESTART)", "downloaded: it starts after a restart");
    config.chosen.rt_denoiser = RtDenoiser::Auto;
    check(help_of(host, config, "  DENOISER").find(". RAY RECONSTRUCTION STARTS AFTER A RESTART") != std::string::npos,
          "AUTO says so too");
    host.downloaded = false;
    // AUTO without DLSS upscaling would not run Ray Reconstruction: it says the built-in one runs, and nothing of the download.
    config.chosen.upscaler = UpscalerChoice::Fsr3;
    check(value_of(host, config, "  DENOISER") == "AUTO (BUILT-IN)" && help_of(host, config, "  DENOISER").find("DOWNLOAD") == std::string::npos,
          "AUTO with another upscaler says nothing of it");
    // Running Ray Reconstruction is no download, and a GPU with no download offered keeps the reason.
    config.chosen.upscaler = UpscalerChoice::Dlss;
    host.can.ray_reconstruction = kRuns;
    check(value_of(host, config, "  DENOISER") == "AUTO (RAY RECONSTRUCTION)", "running: AUTO says Ray Reconstruction runs");
    host.can.ray_reconstruction = no("NEEDS AN NVIDIA RTX GPU");
    host.rr_download = false;
    config.chosen.rt_denoiser = RtDenoiser::RayReconstruction;
    check(value_of(host, config, "  DENOISER") == "RAY RECONSTRUCTION (NEEDS AN NVIDIA RTX GPU)", "no download: the reason");
    config.chosen.rt_denoiser = RtDenoiser::Auto;
    step(host, config, "  DENOISER", 1);
    check(config.chosen.rt_denoiser == RtDenoiser::BuiltIn, "and it is not listed");
    // DLSS Frame Generation of a folder with DLSS alone: listed, to download, then after a restart.
    RenderConfig frames = config_of(UpscalerChoice::Dlss);
    host.generated_waits = true;
    host.frames_download = true;
    set_frame_generation(frames, FrameGeneration::Dlss);
    check(value_of(host, frames, "INTERPOLATION") == "DLSS FRAME GENERATION (DOWNLOAD)", "Frame Generation's files to download");
    host.downloaded = true;
    check(value_of(host, frames, "INTERPOLATION") == "DLSS FRAME GENERATION (AFTER RESTART)", "downloaded: after a restart");
    host.downloaded = host.frames_download = false;
    check(value_of(host, frames, "INTERPOLATION") == "DLSS FRAME GENERATION (AFTER RESTART)", "installed files load at the next start");
}

void resolution_rows() {
    Host host;
    RenderConfig config = config_of(UpscalerChoice::Off);
    auto rows = graphics_page(config, host);
    check(at(rows, "INTERNAL RESOLUTION") == at(rows, "UPSCALING") + 1u && at(rows, "HUD RESOLUTION") == at(rows, "UPSCALING") + 2u &&
              at(rows, "RENDER SCALE") == at(rows, "UPSCALING") + 3u,
          "the internal resolution, the HUD's and the render scale are under the upscaler");
    check(value_of(host, config, "UPSCALING") == "OFF" && value_of(host, config, "INTERNAL RESOLUTION") == "NATIVE (1920X1080)" &&
              value_of(host, config, "RENDER SCALE") == "100% (1080P -> 1080P)",
          "no upscaler, full size");
    // The internal resolution's steps, each with the size it is; the render scale stays as it is at every one of them.
    config.chosen.render_scale = 50u;
    const std::pair<unsigned, const char*> kSteps[] = {{480u, "480P (853X480)"}, {720u, "720P (1280X720)"}, {1080u, "1080P (1920X1080)"},
                                                       {1440u, "1440P (2560X1440)"}, {2160u, "2160P (3840X2160)"},
                                                       {4320u, "4320P (7680X4320)"}, {4320u, "4320P (7680X4320)"}};
    for (const auto& [height, shown] : kSteps) {
        step(host, config, "INTERNAL RESOLUTION", 1);
        check(config.internal_height == height && config.chosen.render_scale == 50u && value_of(host, config, "INTERNAL RESOLUTION") == shown,
              std::string(shown) + ", and the scale its own: " + value_of(host, config, "INTERNAL RESOLUTION"));
    }
    check(value_of(host, config, "RENDER SCALE") == "50% (4320P -> 2160P)", "half of 8K");
    host.largest = 4096u;
    check(value_of(host, config, "INTERNAL RESOLUTION") == "4320P (4096X2304)" && value_of(host, config, "RENDER SCALE") == "50% (2304P -> 1152P)",
          "a device whose pictures end at 4096 says what it makes");
    host.largest = 16384u;
    for (const unsigned expected : {2160u, 1440u, 1080u, 720u, 480u, 0u, 0u}) {
        step(host, config, "INTERNAL RESOLUTION", -1);
        check(config.internal_height == expected && config.chosen.render_scale == 50u, "and back down to native");
    }
    // A height of a file's between two steps stands until the row is changed, and goes to the next one that way.
    config.internal_height = 360u;
    check(value_of(host, config, "INTERNAL RESOLUTION") == "360P (640X360)", "360 lines from an old file");
    step(host, config, "INTERNAL RESOLUTION", 1);
    check(config.internal_height == 480u, "up from 360 to 480");
    config.internal_height = 240u;
    step(host, config, "INTERNAL RESOLUTION", -1);
    check(config.internal_height == 0u, "down from 240 to native");
    // With an upscaler too: the scale is a part of what it makes.
    config.chosen.upscaler = UpscalerChoice::Fsr3;
    config.chosen.render_scale = 33u;
    derive_engine_fields(config, 0u);
    step(host, config, "INTERNAL RESOLUTION", 1);
    check(config.internal_height == 480u && config.chosen.render_scale == 33u && config.upscaler == 2u &&
              value_of(host, config, "RENDER SCALE") == "33% (480P -> 160P)",
          "480 lines made of a third: " + value_of(host, config, "RENDER SCALE"));
    step(host, config, "RENDER SCALE", 1);
    check(config.internal_height == 480u && config.chosen.render_scale == 50u, "a new scale leaves the internal resolution");
    config = config_of(UpscalerChoice::Off);
    step(host, config, "RENDER SCALE", -1);
    check(config.chosen.render_scale == 77u && value_of(host, config, "RENDER SCALE") == "77% (1080P -> 831P)", "77 % and what it is");
    for (const unsigned expected : {67u, 58u, 50u, 33u, 33u}) {
        step(host, config, "RENDER SCALE", -1);
        check(config.chosen.render_scale == expected, "the scales going down, and their end");
    }
    for (const unsigned expected : {50u, 58u, 67u, 77u, 100u, 125u, 150u, 200u, 200u}) {
        step(host, config, "RENDER SCALE", 1);
        check(config.chosen.render_scale == expected, "and up, above the output's size without an upscaler");
    }
    step(host, config, "UPSCALING", 1);
    check(config.chosen.upscaler == UpscalerChoice::Fsr1 && config.upscaler == 1u && config.chosen.render_scale == 100u,
          "an upscaler brings a scale above the output's size back to it");
    step(host, config, "RENDER SCALE", 1);
    check(config.chosen.render_scale == 100u, "and offers none");
    // A scale of a file's between two steps goes to the next one that way.
    config.chosen.render_scale = 71u;
    step(host, config, "RENDER SCALE", 1);
    check(config.chosen.render_scale == 77u, "from 71 % up to 77 %");
    config.chosen.render_scale = 71u;
    step(host, config, "RENDER SCALE", -1);
    check(config.chosen.render_scale == 67u, "and down to 67 %");
    // A height from the first start or 2.0.0 is the internal resolution, and a scale beside it a part of that.
    config = config_of(UpscalerChoice::Off);
    config.internal_height = 720u;
    check(value_of(host, config, "INTERNAL RESOLUTION") == "720P (1280X720)" && value_of(host, config, "RENDER SCALE") == "100% (720P -> 720P)",
          "720 lines, drawn whole");
    step(host, config, "RENDER SCALE", -1);
    check(config.internal_height == 720u && config.chosen.render_scale == 77u && value_of(host, config, "RENDER SCALE") == "77% (720P -> 554P)",
          "changed, the scale is of the 720 lines: " + value_of(host, config, "RENDER SCALE"));
    host.output = {0u, 0u};
    check(value_of(host, config, "RENDER SCALE") == "77%" && value_of(host, config, "INTERNAL RESOLUTION") == "720P",
          "before the output's size is known, the settings alone");

    // UPSCALING: AUTO first, then the ones listed; AUTO names what it runs.
    host = Host{};
    config = config_of(UpscalerChoice::Auto);
    check(value_of(host, config, "UPSCALING") == "AUTO (FSR 3)", "AUTO names what it takes here");
    step(host, config, "UPSCALING", -1);
    check(config.chosen.upscaler == UpscalerChoice::Auto, "AUTO is the first");
    for (const UpscalerChoice expected : {UpscalerChoice::Off, UpscalerChoice::Fsr1, UpscalerChoice::Fsr3, UpscalerChoice::Sgsr2,
                                          UpscalerChoice::Sgsr2}) {
        step(host, config, "UPSCALING", 1);
        check(config.chosen.upscaler == expected, "the listed ones in order");
    }
    host.can.ray_traced = kRuns;
    step(host, config, "LOOK", 1);
    step(host, config, "LOOK", 1);
    check(config.chosen.look == Look::RayTraced && config.chosen.upscaler == UpscalerChoice::Auto,
          "a ray traced picture takes SGSR 2 off: AUTO in its place");
    check(value_of(host, config, "UPSCALING") == "AUTO (FSR 3)", "and shows what that is");
    config.chosen.upscaler = UpscalerChoice::Fsr3;
    step(host, config, "UPSCALING", 1);
    check(config.chosen.upscaler == UpscalerChoice::Fsr3, "ray traced, SGSR 2 is not listed");
    // P-362: an upscaler the device cannot run names its reason and what runs instead, at the same scale.
    host.can.upscalers[kEngineFsr3] = no("NEEDS NEWER GPU FEATURES");
    config = config_of(UpscalerChoice::Fsr3);
    check(value_of(host, config, "UPSCALING") == "SGSR 2 (FSR 3: NEEDS NEWER GPU FEATURES)", "FSR 3 shown with what runs and what the device lacks");
    // DLSS and XeSS before their files are here.
    host.can = nvidia_pc();
    host.can.upscalers[kEngineDlss] = {false, nullptr};
    config = config_of(UpscalerChoice::Dlss);
    check(value_of(host, config, "UPSCALING") == "DLSS (DOWNLOAD)", "DLSS not installed yet");

    // A temporal upscaler antialiases the picture itself.
    host = Host{};
    host.temporal = true;
    config = config_of(UpscalerChoice::Sgsr2);
    config.aa_mode = 1u;
    rows = graphics_page(config, host);
    check(!has(rows, "ANTI-ALIASING") && !has(rows, "SMAA QUALITY") && !has(rows, "MSAA"), "no anti-aliasing rows under a temporal upscaler");
}

void anti_aliasing_rows() {
    Host host;
    RenderConfig config = config_of(UpscalerChoice::Off);
    config.aa_mode = 0u;
    auto rows = graphics_page(config, host);
    check(row(rows, "ANTI-ALIASING").value == "OFF" && !has(rows, "SMAA QUALITY"), "off: no quality row");
    for (int s = 0; s < 5; ++s) step(host, config, "ANTI-ALIASING", 1);
    check(config.aa_mode == 2u, "OFF, SMAA and AUTO: no FXAA past them");
    rows = graphics_page(config, host);
    check(has(rows, "SMAA QUALITY") && has(rows, "MSAA"), "SMAA has its quality");
    // P-087: no more samples than the renderer's scene target takes, and the count that runs.
    host.msaa_max = 4;
    config.msaa_samples = 8;
    check(value_of(host, config, "MSAA") == "4X", "a device that takes 4 samples shows the 4X that runs, not 8X");
    step(host, config, "MSAA", 1);
    check(config.msaa_samples == 4, "no step past the device's most");
    step(host, config, "MSAA", -1);
    check(config.msaa_samples == 2, "a step down");
    host.msaa_max = 1;
    rows = graphics_page(config, host);
    check(!has(rows, "MSAA"), "no multisampled scene target: no MSAA row");
}

void frame_rows() {
    Host host;
    RenderConfig config = config_of(UpscalerChoice::Off);
    config.max_fps = 60.0f;
    step(host, config, "INTERPOLATION", 1);
    check(config.frame_generation == 0u && config.max_fps == 0.0f, "native interpolation, at the display's rate");
    // G2.9, P-009: a frame generation saved on another renderer shows as what runs here, and steps from there.
    for (const FrameGeneration generation : {FrameGeneration::Dlss, FrameGeneration::Fsr}) {
        RenderConfig saved = config;
        set_frame_generation(saved, generation);
        auto rows = graphics_page(saved, host);
        check(row(rows, "INTERPOLATION").value == "NATIVE", "a frame generation not offered shows as what runs");
        check(has(rows, "TARGET FRAME RATE") && !has(rows, "FRAME RATE LIMIT"), "the target row of what runs");
        row(rows, "INTERPOLATION").change(saved, -1);
        check(saved.chosen.frame_generation == FrameGeneration::Off && saved.max_fps == 60.0f, "the mode before native is off, generation cleared");
    }
    // A display no faster than the step: nothing between runs, so no interpolation row, and the limit row says 60.
    host.refresh_hz = 60;
    for (const FrameGeneration generation : {FrameGeneration::Dlss, FrameGeneration::Off}) {
        RenderConfig saved = config;
        set_frame_generation(saved, generation);
        auto rows = graphics_page(saved, host);
        check(!has(rows, "INTERPOLATION") && row(rows, "FRAME RATE LIMIT").value == "60 FPS", "at 60 Hz the step's limit, whatever was saved");
    }
    host.refresh_hz = 144;
    // Interpolated frames with no display clock to time them by (Linux before its clock runs, I-005).
    check(value_of(host, config, "INTERPOLATION") == "NATIVE", "native interpolation on a display clock");
    host.clock_missing = true;
    check(value_of(host, config, "INTERPOLATION") == "NATIVE (NOT SYNCHRONIZED)", "with no display clock it is marked so");
    host.clock_missing = false;
    // A target missed for a sustained time is said with what to change; nothing changes by itself (G2.5).
    check(help_of(host, config, "TARGET FRAME RATE").rfind("SHOWING", 0) == 0, "a held target shows the frame rate");
    host.missed = true;
    check(help_of(host, config, "TARGET FRAME RATE") == "FRAMES ARE LATE. LOWER THE TARGET FRAME RATE", "a missed target is said");
    auto rows = graphics_page(config, host);
    check(!has(rows, "DYNAMIC RESOLUTION"), "no dynamic resolution row where the renderer does not offer it");
    host.dynamic_offered = true;
    config.dynamic_resolution = false;
    check(help_of(host, config, "TARGET FRAME RATE") == "FRAMES ARE LATE. LOWER THE TARGET FRAME RATE OR TURN ON DYNAMIC RESOLUTION",
          "with dynamic resolution off it is named");
    rows = graphics_page(config, host);
    check(has(rows, "DYNAMIC RESOLUTION") && config.max_fps == 0.0f, "offered, and nothing changed by itself");

    // Generated frames: each brings the upscaler it needs, and two that contradict are never both on.
    host = Host{};
    host.can = nvidia_pc();
    host.upscalers = {0u, 1u, 2u, 3u, 4u, 5u};
    host.generated = true;
    host.refresh_hz = 240;
    config = config_of(UpscalerChoice::Off);
    config.max_fps = 60.0f;
    bool dlss = false;
    bool fsr = false;
    for (int s = 0; s < 4; ++s) {
        step(host, config, "INTERPOLATION", 1);
        if (config.chosen.frame_generation == FrameGeneration::Dlss) {
            dlss = true;
            check(config.chosen.upscaler == UpscalerChoice::Dlss, "NVIDIA's frames bring DLSS");
            check(value_of(host, config, "REFLEX") == "ON (FRAME GENERATION)", "and Reflex, which the row says");
            rows = graphics_page(config, host);
            check(!row(rows, "REFLEX").change, "and cannot be turned off under them");
        } else if (config.chosen.frame_generation == FrameGeneration::Fsr) {
            fsr = true;
            check(feeds_fsr_frames(upscaler_run(config, host.can)), "AMD's frames bring an upscaler that feeds them");
        }
    }
    check(dlss && fsr, "both are offered here");
    set_frame_generation(config, FrameGeneration::Fsr);
    config.chosen.upscaler = UpscalerChoice::Xess;
    step(host, config, "UPSCALING", -1);
    check(config.chosen.upscaler == UpscalerChoice::Dlss && config.chosen.frame_generation == FrameGeneration::Off,
          "DLSS turns AMD's frames off");
    config = config_of(UpscalerChoice::Dlss);
    check(value_of(host, config, "REFLEX") == "OFF", "Reflex off by default");
    for (const ReflexMode expected : {ReflexMode::On, ReflexMode::Boost, ReflexMode::Boost}) {
        step(host, config, "REFLEX", 1);
        check(config.chosen.reflex == expected, "OFF, ON, ON AND BOOST");
    }
    host.can.reflex = no("NEEDS AN NVIDIA GPU");
    rows = graphics_page(config, host);
    check(!has(rows, "REFLEX"), "no Reflex row where it cannot run");
    // An AMD or an Intel GPU: the row is its own vendor's low latency (render/vendor_latency.h), Off and On alone.
    host.can.reflex = {true, nullptr};
    for (const auto& [vendor, label] : {std::pair{galaxy::math::LatencyVendor::AntiLag2, "ANTI-LAG"}, std::pair{galaxy::math::LatencyVendor::XeLL, "XELL"}}) {
        host.can.latency_vendor = static_cast<std::uint8_t>(vendor);
        config = config_of(UpscalerChoice::Off);
        check(!has(graphics_page(config, host), "REFLEX") && value_of(host, config, label) == "OFF", std::string(label) + " in Reflex's place, off by default");
        step(host, config, label, 1);
        check(config.chosen.reflex == ReflexMode::On, std::string(label) + " turns on");
        step(host, config, label, 1);
        check(config.chosen.reflex == ReflexMode::On, std::string(label) + " has no Boost");
        config.chosen.reflex = ReflexMode::Boost;
        check(value_of(host, config, label) == "ON", std::string(label) + ": a Boost chosen on another card shows as On");
        step(host, config, label, -1);
        check(config.chosen.reflex == ReflexMode::Off, std::string(label) + " turns off from there");
    }
    host.can.latency_vendor = 0u;
}

void folder_rows() {
    Host host;
    RenderConfig config = config_of(UpscalerChoice::Off);
    config.texture_packs = true;
    auto rows = graphics_page(config, host);
    check(row(rows, "  REPLACEMENTS").value == "7 TEXTURES", "texture summary");
    row(rows, "TEXTURE DUMPS FOLDER").press(config, 0);
    check(host.opened == static_cast<int>(GraphicsFolder::TextureDumps), "texture folder action");
    row(rows, "MOVIES FOLDER").press(config, 0);
    check(host.opened == static_cast<int>(GraphicsFolder::Movies), "movie folder action");
    host.folders = false;
    rows = graphics_page(config, host);
    check(!has(rows, "MOVIES FOLDER") && !has(rows, "MOVIES") && !has(rows, "TEXTURE DUMPS FOLDER"), "no folder rows where none opens");
    row(rows, "PRESET").press(config, 1u);
    check(config.chosen.upscaler == UpscalerChoice::Off && config.internal_height == 480u && config.chosen.look == Look::Original &&
              config.bloom == 0u && config.draw_distance == DrawDistance::Original && !config.curved_surfaces,
          "PERFORMANCE");
}
}  // namespace

// The DRAW DISTANCE row (RenderConfig::draw_distance): Auto by default on every renderer, a step each way, and the
// governor runs at Auto alone.
// What config.ini would hold, key by key: each setting's saved word, without the lines for 2.0.0 that follow them.
std::map<std::string, std::string> saved_of(const RenderConfig& config) {
    std::istringstream text(config_text(ConfigFile{config, {}, 1080u}));
    std::map<std::string, std::string> keys;
    for (std::string line; std::getline(text, line) && line.rfind("vsync_interval=", 0u) != 0u;) {
        if (const auto equals = line.find('='); equals != std::string::npos) keys[line.substr(0, equals)] = line.substr(equals + 1u);
    }
    return keys;
}
// The keys that keep `config` from `wanted`'s. HDR's row is on the DISPLAY page.
std::vector<std::string> keys_apart(const RenderConfig& config, const std::map<std::string, std::string>& wanted) {
    std::vector<std::string> apart;
    for (const auto& [key, word] : saved_of(config)) {
        const auto found = wanted.find(key);
        if (key != "hdr" && found != wanted.end() && found->second != word) apart.push_back(key);
    }
    return apart;
}
// What stays apart from `before` once the graphics page's rows have set back all they can, from `config`: each time the
// row, stepped either way, that leaves the fewest keys apart.
std::vector<std::string> rows_cannot_set_back(const Host& host, RenderConfig config, const RenderConfig& before) {
    const auto wanted = saved_of(before);
    for (auto apart = keys_apart(config, wanted); !apart.empty();) {
        RenderConfig best = config;
        std::size_t fewest = apart.size();
        const std::size_t count = graphics_page(config, host).size();
        for (std::size_t i = 0; i < count; ++i) {
            for (const int delta : {1, -1}) {
                RenderConfig draft = config;
                for (int pressed = 0; pressed < 16; ++pressed) {
                    auto rows = graphics_page(draft, host);
                    if (i >= rows.size() || !rows[i].change) break;
                    rows[i].change(draft, delta);
                    if (const std::size_t left = keys_apart(draft, wanted).size(); left < fewest) {
                        fewest = left;
                        best = draft;
                    }
                }
            }
        }
        if (fewest == apart.size()) return apart;
        config = best;
        apart = keys_apart(config, wanted);
    }
    return {};
}
// NORMAL and PERFORMANCE set nothing a player cannot see and set back, and NORMAL gives a device its defaults again.
void preset_rows() {
    Host host;
    host.can = nvidia_pc();
    host.upscalers = {0u, 1u, 2u, 3u, 4u, 5u};
    host.dynamic_offered = host.curved_offered = host.generated = true;
    const auto press = [&host](RenderConfig& config, unsigned button) {
        auto rows = graphics_page(config, host);
        row(rows, "PRESET").press(config, button);
    };
    check(row_buttons(host, RenderConfig{}) == std::vector<std::string>{"NORMAL", "PERFORMANCE"}, "the two presets");

    RenderConfig usual{};
    usual.internal_height = 1080u;  // dedicated memory, a 4K output: the first start's
    derive_engine_fields(usual, 0u);
    RenderConfig normal = usual;
    press(normal, 0u);
    check(normal == usual, "NORMAL leaves a device's defaults as they are");

    RenderConfig rich = usual;
    rich.chosen.look = Look::RayTraced;
    rich.chosen.upscaler = UpscalerChoice::Dlss;
    rich.chosen.render_scale = 50u;
    rich.chosen.frame_generation = FrameGeneration::Dlss;
    rich.internal_height = 1440u;
    rich.dynamic_resolution = true;
    rich.msaa_samples = 4u;
    rich.sharpness = 50u;
    rich.ambient_occlusion = true;
    rich.bloom = 50u;
    rich.anisotropic_filtering = 16u;
    rich.hdr = true;
    rich.max_fps = 0.0f;
    rich.draw_distance = DrawDistance::Unrestricted;
    rich.hud_resolution = HudResolution::Internal;
    rich.curved_surfaces = false;
    // Choices no preset has a part in.
    rich.texture_packs = !rich.texture_packs;
    rich.texture_dump = !rich.texture_dump;
    rich.display_mode = kDisplayBorderless;
    rich.window_width = 1600u;
    rich.chosen.present_mode = PresentMode::Vsync;
    derive_engine_fields(rich, 0u);
    // A raster picture has the rows a traced or upscaled one hides.
    RenderConfig raster = rich;
    raster.chosen.look = Look::Enhanced;
    raster.chosen.upscaler = UpscalerChoice::Off;
    raster.chosen.frame_generation = FrameGeneration::Off;
    derive_engine_fields(raster, 0u);
    rich.msaa_samples = 1u;
    rich.ambient_occlusion = false;
    rich.aa_mode = 0u;

    for (const RenderConfig& before : {usual, raster, rich}) {
        for (const unsigned button : {0u, 1u}) {
            RenderConfig after = before;
            press(after, button);
            for (const std::string& key : rows_cannot_set_back(host, after, before)) {
                check(false, std::string(button == 0u ? "NORMAL" : "PERFORMANCE") + " changes " + key +
                                 ", which no row sets back from " + saved_of(after)[key] + " to " + saved_of(before)[key]);
            }
        }
    }
    RenderConfig round = usual;
    press(round, 1u);
    check(round != usual, "PERFORMANCE changes the defaults");
    press(round, 0u);
    check(round == usual, "PERFORMANCE then NORMAL: the device's defaults again");
    RenderConfig kept = rich, direct = rich;
    press(kept, 1u);
    press(kept, 0u);
    press(direct, 0u);
    check(kept == direct && kept.texture_packs == rich.texture_packs && kept.texture_dump == rich.texture_dump &&
              kept.display_mode == rich.display_mode && kept.window_width == rich.window_width &&
              kept.chosen.present_mode == rich.chosen.present_mode,
          "a preset leaves the other choices alone");
    host.device = {true, 1080u, 144.0, RefreshKind::kFixed};
    RenderConfig phone = rich;
    press(phone, 0u);
    check(phone.internal_height == 480u && phone.max_fps == 0.0f,
          "NORMAL takes this device's start height and even frame rate");
}

void far_scenery_rows() {
    Host host;
    RenderConfig config{};
    check(config.draw_distance == DrawDistance::Auto, "draw distance: Auto is the default");
    check(value_of(host, config, "DRAW DISTANCE") == "AUTO", "draw distance: the row says Auto");
    step(host, config, "DRAW DISTANCE", 1);
    check(config.draw_distance == DrawDistance::Unrestricted && value_of(host, config, "DRAW DISTANCE") == "UNRESTRICTED",
          "draw distance: one step to Unrestricted");
    step(host, config, "DRAW DISTANCE", 1);
    check(config.draw_distance == DrawDistance::Original && value_of(host, config, "DRAW DISTANCE") == "ORIGINAL",
          "draw distance: and round to Original");
    auto rows = graphics_page(config, host);
    const std::string told = row(rows, "DRAW DISTANCE").help;
    config.chosen.look = Look::RayTraced;
    rows = graphics_page(config, host);
    check(row(rows, "DRAW DISTANCE").help != told, "draw distance: under ray tracing the help says what is drawn");
    config.chosen.look = Look::Original;
    step(host, config, "DRAW DISTANCE", -1);
    step(host, config, "DRAW DISTANCE", -1);
    check(config.draw_distance == DrawDistance::Auto, "draw distance: and back to Auto");
    host.can = nvidia_pc();
    check(has(graphics_page(config, host), "DRAW DISTANCE"), "draw distance: on every graphics card");
    {
        // Both walk the levels down (--diagnostics detail-steps) to a thinned level, then the walk ends: Auto keeps the
        // level it stands at (the GPU's time moves it, after its settling time), Off goes back to level 0 at once, every
        // far object drawn whatever the GPU's time.
        DynamicResolution off, on;
        check(on.detail_auto() && off.detail_auto(), "far scenery: Auto is the default");
        off.set_detail_walk(true, false);
        on.set_detail_walk(true, false);
        for (unsigned frame = 0u; frame < ::galaxy::kResolutionStepsPictures * 2u + 1u; ++frame) {
            (void)off.update(false, FrameMap(1920u, 1080u), 8u, 40.0, 16.6);
            (void)on.update(false, FrameMap(1920u, 1080u), 8u, 40.0, 16.6);
        }
        check(off.detail_level() >= 2u && on.detail_level() == off.detail_level(), "far scenery: the walk thins both");
        off.set_detail_walk(false, false);
        on.set_detail_walk(false, false);
        off.set_detail_auto(false);
        (void)off.update(false, FrameMap(1920u, 1080u), 8u, 40.0, 16.6);
        (void)on.update(false, FrameMap(1920u, 1080u), 8u, 40.0, 16.6);
        check(off.detail_level() == 0u && off.detail_eased() == 0.0f && !off.detail_auto(),
              "far scenery: Off holds every far object whatever the GPU's time");
        check(on.detail_level() >= 2u, "far scenery: Auto keeps the level the GPU's time set");
    }
}

// D-29: what the page counts as a running temporal upscaler is what the renderers run, FSR 3.1 in DLSS's or XeSS's place
// included, and the scene keeps the configured one's size then.
void temporal_rule() {
    using ::galaxy::ui::render_scale_engine;
    using ::galaxy::ui::temporal_upscaler_runs;
    check(temporal_upscaler_runs(3u, false, false, true, false, false) == 2u, "upscaler: DLSS that cannot run here is FSR 3.1");
    check(temporal_upscaler_runs(4u, false, false, true, false, false) == 2u, "upscaler: XeSS that cannot run here is FSR 3.1");
    check(temporal_upscaler_runs(3u, false, false, false, false, false) == 0u, "upscaler: neither DLSS nor FSR 3.1: none runs");
    check(temporal_upscaler_runs(3u, false, false, true, true, false) == 3u, "upscaler: DLSS that runs is DLSS");
    check(temporal_upscaler_runs(5u, true, false, true, true, true) == 5u && temporal_upscaler_runs(5u, false, false, true, true, true) == 0u,
          "upscaler: SGSR 2 only where it runs");
    check(temporal_upscaler_runs(6u, false, true, false, false, false) == 6u, "upscaler: MetalFX where it runs");
    check(temporal_upscaler_runs(1u, true, true, true, true, true) == 0u && temporal_upscaler_runs(0u, true, true, true, true, true) == 0u,
          "upscaler: FSR 1 and none are no temporal upscaler");
    check(render_scale_engine(3u, 2u) == 3u && render_scale_engine(4u, 2u) == 4u, "upscaler: FSR 3.1 standing in keeps the chosen size");
    check(render_scale_engine(3u, 3u) == 3u && render_scale_engine(2u, 2u) == 2u && render_scale_engine(3u, 0u) == 3u &&
              render_scale_engine(5u, 5u) == 5u,
          "upscaler: the size follows the one that runs, else the one chosen");
}

// Which choices need the built-in denoiser's plug-in: every ray traced one but DLSS with Ray Reconstruction running, and
// MetalFX where the system denoises with it (rt/rt_denoiser.h select_denoiser_tier).
void built_in_denoiser() {
    Capabilities can = plain_pc();
    const auto runs = [&can](Look look, UpscalerChoice upscaler, RtDenoiser denoiser, bool metalfx_denoiser = false) {
        can.metalfx_denoiser = metalfx_denoiser;
        RenderConfig config = config_of(upscaler, look);
        config.chosen.rt_denoiser = denoiser;
        return built_in_denoiser_runs(config, can);
    };
    can.upscalers[kEngineDlss] = kRuns;
    check(!runs(Look::RayTraced, UpscalerChoice::Off, RtDenoiser::BuiltIn), "a card that cannot trace needs no denoiser");
    can.ray_traced = kRuns;
    check(!runs(Look::Enhanced, UpscalerChoice::Off, RtDenoiser::BuiltIn) && !runs(Look::Original, UpscalerChoice::Dlss, RtDenoiser::Auto),
          "nor does another look");
    check(runs(Look::RayTraced, UpscalerChoice::Off, RtDenoiser::Auto) && runs(Look::RayTraced, UpscalerChoice::Fsr3, RtDenoiser::Auto) &&
              runs(Look::RayTraced, UpscalerChoice::Dlss, RtDenoiser::Auto),
          "ray tracing does, with DLSS too while Ray Reconstruction does not run");
    can.ray_reconstruction = kRuns;
    check(!runs(Look::RayTraced, UpscalerChoice::Dlss, RtDenoiser::Auto) && !runs(Look::RayTraced, UpscalerChoice::Dlss, RtDenoiser::RayReconstruction),
          "Ray Reconstruction is a denoiser of its own");
    check(runs(Look::RayTraced, UpscalerChoice::Dlss, RtDenoiser::BuiltIn) && runs(Look::RayTraced, UpscalerChoice::Fsr3, RtDenoiser::RayReconstruction),
          "Built-in chosen, or Ray Reconstruction without DLSS: the built-in denoiser");
    can.upscalers[kEngineMetalFx] = kRuns;
    check(runs(Look::RayTraced, UpscalerChoice::MetalFx, RtDenoiser::Auto) && !runs(Look::RayTraced, UpscalerChoice::MetalFx, RtDenoiser::Auto, true) &&
              runs(Look::RayTraced, UpscalerChoice::MetalFx, RtDenoiser::BuiltIn, true),
          "MetalFX cleans it where the system's MetalFX can, unless Built-in is chosen");
}

// An iPad: no library is loaded there, so MetalFX's denoiser is the only one, and a traced picture nothing cleans is not offered.
void metalfx_denoiser_alone() {
    for (const auto [built_in, metalfx] : {std::pair{true, false}, std::pair{false, true}, std::pair{true, true}}) {
        check(ray_traced_offer(true, "WHY", built_in, metalfx).runs, "a device that traces is refused nothing while a denoiser runs");
    }
    for (const bool built_in : {false, true}) {
        const Offer offer = ray_traced_offer(false, "WHY", built_in, true);
        check(!offer.runs && std::string(offer.why) == "WHY", "one that does not trace says so");
    }
    Host host;
    host.upscalers = {0u, 1u, 2u, 5u, 6u};
    host.can.upscalers[kEngineMetalFx] = kRuns;
    host.can.built_in_denoiser = false;
    host.can.ray_traced = ray_traced_offer(true, "WHY", false, false);
    RenderConfig config = config_of(UpscalerChoice::Fsr1, Look::Enhanced);
    step(host, config, "LOOK", 1);
    check(config.chosen.look == Look::Enhanced && help_of(host, config, "LOOK").find("RAY TRACED: NO DENOISER FOR THIS DEVICE") != std::string::npos,
          "no denoiser: the look is not stepped to, and the row says why");
    host.can.metalfx_denoiser = true;
    host.can.ray_traced = ray_traced_offer(true, "WHY", false, true);
    step(host, config, "LOOK", 1);
    check(config.chosen.look == Look::RayTraced && config.chosen.upscaler == UpscalerChoice::Auto && !built_in_denoiser_runs(config, host.can),
          "ray traced brings the upscaler whose denoiser cleans it");
    check(value_of(host, config, "UPSCALING") == "AUTO (METALFX)" && value_of(host, config, "  DENOISER") == "AUTO (METALFX)" &&
              help_of(host, config, "  DENOISER").find("BUILT-IN") == std::string::npos,
          "both rows name MetalFX, and none the built-in denoiser");
    step(host, config, "  DENOISER", 1);
    check(config.chosen.rt_denoiser == RtDenoiser::Auto, "the built-in denoiser is not stepped to");
    for (const UpscalerChoice expected : {UpscalerChoice::MetalFx, UpscalerChoice::MetalFx}) {
        step(host, config, "UPSCALING", 1);
        check(config.chosen.upscaler == expected, "nor an upscaler that leaves the picture unclean");
    }
    // A file from another device.
    config = config_of(UpscalerChoice::Fsr1, Look::RayTraced);
    check(value_of(host, config, "  DENOISER") == "AUTO (NEEDS METALFX)", "a file's choices that do not run say what they need");
    config.chosen.rt_denoiser = RtDenoiser::BuiltIn;
    const Normalized done = normalize(config, host.can);
    check(done.upscaler_auto && done.denoiser_auto && config.chosen.upscaler == UpscalerChoice::Auto && config.chosen.rt_denoiser == RtDenoiser::Auto &&
              !normalize(config, host.can).any() && denoiser_needs(config, host.can) == nullptr,
          "and settle once, on the ones that run");
    config = config_of(UpscalerChoice::Fsr1, Look::Enhanced);
    check(!normalize(config, host.can).any(), "another look keeps its upscaler");
    // A Mac has both.
    host.can.built_in_denoiser = true;
    config = config_of(UpscalerChoice::MetalFx, Look::RayTraced);
    check(!normalize(config, host.can).any() && value_of(host, config, "  DENOISER") == "AUTO (METALFX)", "a Mac's MetalFX cleans what it upscales");
    host.can.metalfx_denoiser = false;
    check(value_of(host, config, "  DENOISER") == "AUTO (BUILT-IN)", "an older Mac's does not");
    step(host, config, "  DENOISER", 1);
    check(config.chosen.rt_denoiser == RtDenoiser::BuiltIn, "and Built-in is offered there");
}

int main() {
    try {
        temporal_rule();
        built_in_denoiser();
        metalfx_denoiser_alone();
        look_rows();
        upscaler_account();
        upscaler_seen_running();
        denoiser_and_landing();
        dlss_part_downloads();
        dlss_mode_workflow();
        resolution_rows();
        anti_aliasing_rows();
        frame_rows();
        folder_rows();
        far_scenery_rows();
        preset_rows();
        std::cout << "graphics page: passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "graphics page: " << error.what() << '\n';
        return 1;
    }
}
