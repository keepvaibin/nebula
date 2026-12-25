// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The denoiser plumbing (galaxy/render/rt/rt_denoiser.h and rt_denoiser_dlssd.h): which tier a run uses from the caps it
// has, the options Streamline's Ray Reconstruction is given (the latest transformer preset on every mode, linear HDR colour,
// packed normals), and that the built-in denoiser stays a plug-in: none of its maker's sources, shaders or libraries in the tree.
#include "galaxy/render/rt/rt_denoiser.h"
#include "galaxy/render/rt/rt_denoiser_dlssd.h"
#include "galaxy/render/render_config.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace galaxy::render;
using namespace galaxy::render::rt;

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

RtCaps full() {
    RtCaps caps;
    caps.ray_queries = caps.acceleration_structures = caps.bindless = caps.shaders = caps.enabled = true;
    return caps;
}

bool the_tier_follows_the_caps() {
    bool ok = true;
    DenoiserCaps c;
    // Nothing installed, nothing offered: none, and so no traced picture.
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::None, "nothing installed: none");
    c.nrd_installed = true;
    for (const DenoiserApi api : {DenoiserApi::D3D12, DenoiserApi::Vulkan, DenoiserApi::Metal}) {
        c.api = api;
        ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::Nrd, "its plug-in installed: the built-in denoiser, on every API");
    }
    c.api = DenoiserApi::D3D12;
    // NVIDIA with the plug-in, the player on DLSS: Ray Reconstruction, on both Windows APIs.
    c.dlss_rr_supported = c.player_chose_dlss = true;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::RayReconstruction, "plug-in and DLSS chosen: tier 1");
    c.api = DenoiserApi::Vulkan;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::RayReconstruction, "tier 1 on Vulkan too");
    // The plug-in without the player's choice does not replace the upscaler: the built-in denoiser.
    c.player_chose_dlss = false;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::Nrd, "DLSS not chosen: the built-in denoiser");
    c.dlss_rr_supported = false;
    c.player_chose_dlss = true;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::Nrd, "DLSS chosen on a GPU without the plug-in: built-in");
    c.dlss_rr_supported = true;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::RayReconstruction, "both facts: tier 1");
    c.nrd_installed = false;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::RayReconstruction, "Ray Reconstruction needs no other plug-in");
    c.nrd_installed = true;
    // A device that cannot trace has nothing to denoise.
    RtCaps weak = full();
    weak.ray_queries = false;
    ok &= expect(select_denoiser_tier(weak, c) == DenoiserTier::None, "no ray queries: none");
    return ok;
}

// The player's DENOISER narrows the tier: the built-in denoiser alone, or only Ray Reconstruction, which falls back to
// the built-in denoiser where it cannot run; auto as before. A value an older build wrote (3) is the built-in denoiser.
bool the_players_choice_narrows_the_tier() {
    bool ok = true;
    DenoiserCaps c;
    c.dlss_rr_supported = c.player_chose_dlss = c.nrd_installed = true;
    c.choice = kDenoiseAuto;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::RayReconstruction, "auto: the best that runs");
    c.choice = kDenoiseBuiltIn;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::Nrd, "built-in: that one, whatever else runs");
    c.choice = 3u;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::Nrd, "an older build's retired choice: the built-in denoiser");
    c.choice = kDenoiseDlss;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::RayReconstruction, "Ray Reconstruction chosen: it runs");
    c.player_chose_dlss = false;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::Nrd,
                 "Ray Reconstruction chosen without DLSS upscaling: the built-in denoiser");
    c.nrd_installed = false;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::None, "and none where that is not installed");
    c.nrd_installed = true;
    c.api = DenoiserApi::Metal;
    c.metalfx_denoised = c.player_chose_metalfx = true;
    c.choice = kDenoiseBuiltIn;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::Nrd, "Metal too takes the built-in choice");
    return ok;
}

bool metal_has_its_own_tiers() {
    bool ok = true;
    DenoiserCaps m;
    m.api = DenoiserApi::Metal;
    m.dlss_rr_supported = m.player_chose_dlss = true;  // never Metal's
    ok &= expect(select_denoiser_tier(full(), m) == DenoiserTier::None, "a device that loads no plug-in and has no denoised scaler: none, never DLSS");
    m.nrd_installed = true;
    ok &= expect(select_denoiser_tier(full(), m) == DenoiserTier::Nrd, "Metal before macOS 26: the built-in denoiser");
    m.metalfx_denoised = true;
    ok &= expect(select_denoiser_tier(full(), m) == DenoiserTier::Nrd, "the scaler without MetalFX upscaling chosen: the built-in denoiser");
    m.player_chose_metalfx = true;
    ok &= expect(select_denoiser_tier(full(), m) == DenoiserTier::MetalFxDenoised, "macOS 26 with the scaler: tier 3");
    ok &= expect(std::strcmp(denoiser_tier_name(DenoiserTier::MetalFxDenoised), "MTLFXTemporalDenoisedScaler") == 0,
                 "tier 3 is named for its class");
    ok &= expect(!metalfx_denoised_scaler_available(), "the hook says no where there is no Metal");
    return ok;
}

bool one_that_only_refuses_is_given_up() {
    DenoiserRefusals refusals;
    bool ok = true;
    for (int round = 0; round < 3; ++round) {
        ok &= expect(!refusals.last(false) && !refusals.last(false) && !refusals.last(false) && !refusals.last(true), "three frames refused and one drawn: it stays");
    }
    (void)refusals.last(false);
    (void)refusals.last(false);
    (void)refusals.last(false);
    ok &= expect(refusals.last(false), "four in a row: it is given up");
    return expect(!refusals.last(false), "once") && ok;
}

bool the_tiers_have_distinct_names() {
    const DenoiserTier all[] = {DenoiserTier::None, DenoiserTier::RayReconstruction, DenoiserTier::Nrd, DenoiserTier::MetalFxDenoised};
    bool ok = expect(static_cast<int>(DenoiserTier::None) == 0 && static_cast<int>(DenoiserTier::RayReconstruction) == 1 &&
                         static_cast<int>(DenoiserTier::Nrd) == 2 && static_cast<int>(DenoiserTier::MetalFxDenoised) == 3,
                     "the tiers keep their numbers (the log's and the settings file's)");
    for (unsigned i = 0; i < 4u; ++i) {
        for (unsigned j = i + 1u; j < 4u; ++j) {
            ok &= expect(std::strcmp(denoiser_tier_name(all[i]), denoiser_tier_name(all[j])) != 0, "each tier has its own name");
        }
    }
    return ok;
}

// Streamline's options: ePresetF on every mode (the struct names six), HDR colour, packed normals.
bool the_dlssd_options_pin_the_latest_model() {
    bool ok = true;
    const sl::DLSSMode modes[] = {sl::DLSSMode::eDLAA,        sl::DLSSMode::eMaxQuality,       sl::DLSSMode::eBalanced,
                                  sl::DLSSMode::eMaxPerformance, sl::DLSSMode::eUltraPerformance, sl::DLSSMode::eUltraQuality};
    for (const sl::DLSSMode mode : modes) {
        sl::DLSSDOptions options;  // Streamline's defaults: every preset eDefault
        ok &= expect(options.qualityPreset == sl::DLSSDPreset::eDefault, "the struct starts unpinned");
        fill_dlssd_options(options, mode, 3840u, 2160u);
        ok &= expect(options.mode == mode && options.outputWidth == 3840u && options.outputHeight == 2160u, "the mode and the size");
        ok &= expect(options.dlaaPreset == sl::DLSSDPreset::ePresetF, "dlaa: preset F");
        ok &= expect(options.qualityPreset == sl::DLSSDPreset::ePresetF, "quality: preset F");
        ok &= expect(options.balancedPreset == sl::DLSSDPreset::ePresetF, "balanced: preset F");
        ok &= expect(options.performancePreset == sl::DLSSDPreset::ePresetF, "performance: preset F");
        ok &= expect(options.ultraPerformancePreset == sl::DLSSDPreset::ePresetF, "ultra performance: preset F");
        ok &= expect(options.ultraQualityPreset == sl::DLSSDPreset::ePresetF, "ultra quality: preset F");
        ok &= expect(options.colorBuffersHDR == sl::Boolean::eTrue, "linear HDR colour");
        ok &= expect(options.normalRoughnessMode == sl::DLSSDNormalRoughnessMode::ePacked, "roughness packed in the normals' w");
        ok &= expect(options.preExposure == 1.0f && options.exposureScale == 1.0f, "no exposure claimed: the guides are linear light (R7)");
    }
    return ok;
}

std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// What only the plug-in denoiser's own sources and shaders say (its licence keeps them out of this tree; tools/nrd_plugin builds them from the maker's). The words are
// in two halves: this test's own text holds none.
bool holds_its_makers_text(const std::string& text) {
    static const char* const kWords[] = {"REBLUR" "_", "SIGMA" "_", "NRD_" "FrontEnd", "NRD_" "BackEnd", "NRD_" "INPUT", "NRI_" "RESOURCE", "NVIDIA" " CORPORATION"};
    return std::any_of(std::begin(kWords), std::end(kWords), [&](const char* word) { return text.find(word) != std::string::npos; });
}

// The built-in denoiser is a plug-in: the tracer's shaders and the renderer hold none of its maker's text, and no library of it lies in the tree.
bool the_denoiser_is_a_plug_in(const char* root) {
    bool ok = true;
    const std::filesystem::path base = root;
    std::size_t read = 0u;
    std::error_code error;
    for (const char* folder : {"runtime/shaders/rt", "runtime/src/render/rt", "runtime/src/render/core", "runtime/include/galaxy/render/rt"}) {
        for (const auto& entry : std::filesystem::directory_iterator(base / folder, error)) {
            const std::string name = entry.path().filename().string(), kind = entry.path().extension().string();
            ok &= expect(kind != ".dll" && kind != ".so" && kind != ".dylib" && kind != ".metallib", name.c_str());
            if (entry.is_regular_file(error)) {
                ++read;
                ok &= expect(!holds_its_makers_text(read_file(entry.path().string())), name.c_str());
            }
        }
    }
    ok &= expect(read > 100u, "the tracer's files are read");
    ok &= expect(holds_its_makers_text("x = REBLUR" "_FrontEnd(y)") && holds_its_makers_text("Copyright (c) 2022, NVIDIA" " CORPORATION.") &&
                     !holds_its_makers_text("the built-in denoiser (NVIDIA NRD), NEBULA_NRD_LIGHT, rt_nrd_pack.hlsl"),
                 "its maker's text is told from this tree's");
    // R7: no exposure is claimed to the denoiser: the bridges tag no exposure buffer (pre-exposure 1, scale 1).
    for (const char* file : {"runtime/src/render/streamline_bridge.cpp", "runtime/src/render/vk/streamline_vk.cpp"}) {
        const std::string text = read_file((base / file).string());
        ok &= expect(!text.empty() && text.find("kBufferType" "Exposure") == std::string::npos, file);
    }
    return ok;
}

// The temporal upscaler that runs for the one chosen (render_config.h temporal_upscaler_run, audit 05 U3): DLSS or XeSS
// whose files are missing, or not for this card, runs FSR 3.1 at the same render size (the renderer logs it, and the
// settings name what runs); FSR 3.1 chosen runs as chosen; a back end without FSR 3.1 runs none (the scene is drawn at
// the render size, as before). The choice itself stays the player's (cfg.upscaler is not rewritten).
bool the_missing_upscaler_falls_back_to_fsr3() {
    bool ok = true;
    // DLSS (3): installed runs DLSS; missing runs FSR 3.1; missing with no FSR 3.1 here runs none.
    ok &= expect(temporal_upscaler_run(3u, true, true, false) == 3u, "DLSS installed: DLSS runs");
    ok &= expect(temporal_upscaler_run(3u, true, false, false) == 2u, "DLSS missing: FSR 3.1 runs");
    ok &= expect(temporal_upscaler_run(3u, true, false, true) == 2u, "DLSS missing: FSR 3.1, not XeSS, runs");
    ok &= expect(temporal_upscaler_run(3u, false, false, true) == 0u, "DLSS missing and no FSR 3.1: none runs");
    // XeSS (4): the same.
    ok &= expect(temporal_upscaler_run(4u, true, true, true) == 4u, "XeSS installed: XeSS runs");
    ok &= expect(temporal_upscaler_run(4u, true, true, false) == 2u, "XeSS missing: FSR 3.1 runs, not DLSS");
    ok &= expect(temporal_upscaler_run(4u, false, true, false) == 0u, "XeSS missing and no FSR 3.1: none runs");
    // FSR 3.1 (2) as chosen; the spatial and off choices run no temporal upscaler.
    ok &= expect(temporal_upscaler_run(2u, true, false, false) == 2u, "FSR 3.1 runs as chosen");
    ok &= expect(temporal_upscaler_run(2u, false, true, true) == 0u, "FSR 3.1 chosen where there is none: none");
    for (unsigned other : {0u, 1u, 5u, 6u, 7u, 99u}) {
        ok &= expect(temporal_upscaler_run(other, true, true, true) == 0u, "no temporal upscaler for another choice");
    }
    // What the settings and the log name.
    ok &= expect(std::strcmp(temporal_upscaler_name(2u), "FSR 3.1") == 0 && std::strcmp(temporal_upscaler_name(3u), "DLSS") == 0 &&
                     std::strcmp(temporal_upscaler_name(4u), "XeSS") == 0 && std::strcmp(temporal_upscaler_name(0u), "none") == 0,
                 "the upscalers' names");
    return ok;
}

// The Direct3D 12 back end runs one table of shaders and no opacity micromaps (rt_backend_d3d12.cpp's head). A second table, taken where a build
// folder still held one, was run by a program that was meant to have none: slower, and nothing said so.
bool the_d3d12_backend_has_one_table(const std::string& base) {
    const std::string text = read_file(base + "/runtime/src/render/rt/rt_backend_d3d12.cpp");
    bool ok = expect(text.find("rt_shaders_dxil") == std::string::npos && text.find("__has_include") == std::string::npos, "its shaders are rt_shader's alone");
    ok &= expect(text.find("bool Backend::micromaps() const noexcept { return false; }") != std::string::npos, "and it has no micromaps");
    return ok;
}

// Each renderer that has a temporal upscaler asks temporal_upscaler_run for what it creates, logs a fallback, and says what drew
// each scene (a source check: the renderers need a device to run). Vulkan ran no upscaler at all where DLSS was chosen and its
// files were missing: the scene at half size, enlarged by nothing, under the name of FSR 3.1 in the settings.
bool the_renderers_run_and_log_the_fallback(const std::string& base) {
    bool ok = true;
    struct Renderer {
        const char* file;
        const char* asks;
    };
    for (const Renderer& renderer :
         {Renderer{"/runtime/src/render/renderer_d3d12.cpp",
                   "temporal_upscaler_run(upscaler, fsr3_available(), streamline::dlss_supported(), xess_library::available())"},
          Renderer{"/runtime/src/render/vk/renderer_vk_frame.cpp",
                   "temporal_upscaler_run(upscaler, fsr3_available() && context.temporal_upscaling(), dlss, context.xess_upscaling())"}}) {
        const std::string text = read_file(base + renderer.file);
        const auto holds = [&text](const char* what) { return text.find(what) != std::string::npos; };
        ok &= expect(holds(renderer.asks), "the renderer asks what runs from what is installed");
        ok &= expect(holds("const unsigned kind = temporal_upscaler_here(cfg.upscaler);"),
                     "the upscaler created is the one that runs, not the one chosen");
        ok &= expect(holds("return temporal_upscaler_here(get_render_config().upscaler) != 0u;"),
                     "the render size is the chosen scale wherever a temporal upscaler runs");
        ok &= expect(holds("runs instead at the same render size"), "a fallback is logged");
        ok &= expect(holds("upscaler_report_.frame(cfg.upscaler, temporal_upscaler_here(cfg.upscaler), temporal_ != nullptr,") &&
                         holds("upscaler_report_.scene(recorded, in.render_height, in.output_height);"),
                     "and the settings are told what drew the scene (upscaler_status.h)");
    }
    return ok;
}

}  // namespace

int main(int argc, char** argv) {
    const char* root = argc > 1 ? argv[1] : ".";  // the source tree (ctest passes it)
    bool ok = the_tier_follows_the_caps();
    ok &= the_players_choice_narrows_the_tier();
    ok &= metal_has_its_own_tiers();
    ok &= one_that_only_refuses_is_given_up();
    ok &= the_tiers_have_distinct_names();
    ok &= the_dlssd_options_pin_the_latest_model();
    ok &= the_denoiser_is_a_plug_in(root);
    ok &= the_missing_upscaler_falls_back_to_fsr3();
    ok &= the_renderers_run_and_log_the_fallback(root);
    ok &= the_d3d12_backend_has_one_table(root);
    if (ok) {
        std::cout << "rt denoiser tests passed\n";
    }
    return ok ? 0 : 1;
}
