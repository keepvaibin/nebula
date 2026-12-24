// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The denoiser plumbing (galaxy/render/rt/rt_denoiser.h and rt_denoiser_dlssd.h): which tier a run uses from the caps it
// has, the options Streamline's Ray Reconstruction is given (the latest transformer preset on every mode, linear HDR colour,
// packed normals), the built-in denoiser's three passes, its histories starting over once a shot
// (ShotContinuityTracker), the Metal fallback's names, and no trace of the retired third-party tier in the sources.
#include "galaxy/render/rt/rt_denoiser.h"
#include "galaxy/render/rt/rt_denoiser_dlssd.h"
#include "galaxy/render/render_config.h"
#include "render/rt/rt_backend_d3d12.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <vector>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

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
    // Nothing offered: the built-in filters.
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::None, "nothing offered: the built-in filters");
    // NVIDIA with the plug-in, the player on DLSS: Ray Reconstruction, on both Windows APIs.
    c.dlss_rr_supported = c.player_chose_dlss = true;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::RayReconstruction, "plug-in and DLSS chosen: tier 1");
    c.api = DenoiserApi::Vulkan;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::RayReconstruction, "tier 1 on Vulkan too");
    // The plug-in without the player's choice does not replace the upscaler: the built-in denoiser.
    c.player_chose_dlss = false;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::None, "DLSS not chosen: the built-in denoiser");
    c.dlss_rr_supported = false;
    c.player_chose_dlss = true;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::None, "DLSS chosen on a GPU without the plug-in: built-in");
    c.dlss_rr_supported = true;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::RayReconstruction, "both facts: tier 1");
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
    c.dlss_rr_supported = c.player_chose_dlss = true;
    c.choice = kDenoiseAuto;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::RayReconstruction, "auto: the best that runs");
    c.choice = kDenoiseBuiltIn;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::None, "built-in: the tracer's own denoiser, whatever else runs");
    c.choice = 3u;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::None, "an older build's retired choice: the built-in denoiser");
    c.choice = kDenoiseDlss;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::RayReconstruction, "Ray Reconstruction chosen: it runs");
    c.player_chose_dlss = false;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::None,
                 "Ray Reconstruction chosen without DLSS upscaling: the built-in denoiser");
    c.api = DenoiserApi::Metal;
    c.metalfx_denoised = c.player_chose_metalfx = true;
    c.choice = kDenoiseBuiltIn;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::None, "Metal too takes the built-in choice");
    return ok;
}

bool metal_has_its_own_tiers() {
    bool ok = true;
    DenoiserCaps m;
    m.api = DenoiserApi::Metal;
    m.dlss_rr_supported = m.player_chose_dlss = true;  // never Metal's
    ok &= expect(select_denoiser_tier(full(), m) == DenoiserTier::None, "Metal before macOS 26: the fallback, never DLSS");
    m.metalfx_denoised = true;
    ok &= expect(select_denoiser_tier(full(), m) == DenoiserTier::None, "the scaler without MetalFX upscaling chosen: the built-in denoiser");
    m.player_chose_metalfx = true;
    ok &= expect(select_denoiser_tier(full(), m) == DenoiserTier::MetalFxDenoised, "macOS 26 with the scaler: tier 3");
    ok &= expect(std::strcmp(denoiser_tier_name(DenoiserTier::MetalFxDenoised), "MTLFXTemporalDenoisedScaler") == 0,
                 "tier 3 is named for its class");
    ok &= expect(std::strstr(kMetalFallbackName, "spatiotemporal") != nullptr && std::strstr(kMetalFallbackName, "MTLFXTemporalScaler") != nullptr,
                 "the fallback is named");
    ok &= expect(!metalfx_denoised_scaler_available(), "the hook says no where there is no Metal");
    return ok;
}

bool the_tiers_have_distinct_names() {
    const DenoiserTier all[] = {DenoiserTier::None, DenoiserTier::RayReconstruction, DenoiserTier::MetalFxDenoised};
    bool ok = expect(static_cast<int>(DenoiserTier::None) == 0 && static_cast<int>(DenoiserTier::RayReconstruction) == 1 &&
                         static_cast<int>(DenoiserTier::MetalFxDenoised) == 3,
                     "the tiers keep their numbers (the log's and the settings file's)");
    for (unsigned i = 0; i < 3u; ++i) {
        for (unsigned j = i + 1u; j < 3u; ++j) {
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

// The built-in denoiser: three passes over the two signals, and Low's short form two, in their order, each its own shader and node, each writing light past a
// display's range. Planted: a pass out of its place, a pass that writes bytes, the long form taken for the short.
bool the_builtin_denoisers_passes() {
    bool ok = expect(kBuiltInPassCount == 3u && kBuiltInShortCount == 2u, "three passes, and two");
    const std::vector<BuiltInPass> three{{BuiltInStep::PreBlur, RtShader::DenoisePreblur, ImageFormat::Rg32ui, "denoise-preblur"},
                                         {BuiltInStep::Temporal, RtShader::DenoiseTemporal, ImageFormat::Rg32ui, "denoise-temporal"},
                                         {BuiltInStep::Blur, RtShader::DenoiseBlur, ImageFormat::R32ui, "denoise-blur"}};
    const std::vector<BuiltInPass> two{{BuiltInStep::Short, RtShader::DenoiseShort, ImageFormat::Rg32ui, "denoise-short"},
                                       {BuiltInStep::Blur, RtShader::DenoiseBlurLast, ImageFormat::R32ui, "denoise-blur-last"}};
    const auto right = [](std::span<const BuiltInPass> passes, const std::vector<BuiltInPass>& want) {
        return std::equal(passes.begin(), passes.end(), want.begin(), want.end(), [](const BuiltInPass& pass, const BuiltInPass& wanted) {
            return pass.step == wanted.step && pass.shader == wanted.shader && holds_light(pass.writes) && pass.node != nullptr && std::strcmp(pass.node, wanted.node) == 0;
        });
    };
    ok &= expect(right(builtin_denoiser_passes(), three), "before time, over time, over space: each its shader and node, in light");
    ok &= expect(right(builtin_denoiser_passes(true), two) && !right(builtin_denoiser_passes(true), three), "Low: before and over time in one, then over space");
    std::vector<BuiltInPass> planted = three;
    std::swap(planted[1], planted[2]);
    ok &= expect(!right(planted, three), "a pass out of its place is told");
    std::swap(planted[1], planted[2]);
    planted[2].writes = ImageFormat::Rgba8;
    ok &= expect(!right(planted, three), "a pass that writes bytes is told");
    ok &= expect(!holds_light(ImageFormat::Rgba8) && !holds_light(ImageFormat::Rgb10a2), "the check refuses other formats");
    ok &= expect(kRtSameFacing == 0.96f, "a history or tap keeps its facing within 0.96");
    return ok;
}

PictureRequest picture(std::uint64_t step, std::uint64_t shot, CutReason reason, std::uint32_t index) {
    PictureRequest p;
    p.step_index = step;
    p.shot_id = shot;
    p.cut_reason = reason;
    p.picture_index = index;
    return p;
}

// The histories start over once a shot: at the first picture, and at the first picture of each newer shot, however many
// pictures its cutting step has; never within a shot; never for an older shot's picture.
bool the_histories_start_over_once_a_shot() {
    bool ok = true;
    BuiltInDenoiser d;
    std::uint32_t index = 0u;
    ok &= expect(d.reset_at(picture(1u, 1u, CutReason::FirstStep, index++)), "the first picture starts the histories");
    for (std::uint64_t step = 2u; step < 6u; ++step) {
        for (int sub = 0; sub < 4; ++sub) {  // four pictures a step (240 Hz)
            ok &= expect(!d.reset_at(picture(step, 1u, CutReason::None, index++)), "within the shot: no reset");
        }
    }
    unsigned resets = 0u;
    for (int sub = 0; sub < 4; ++sub) {  // the step that cut: four pictures of shot 2
        resets += d.reset_at(picture(6u, 2u, CutReason::CameraMove, index++)) ? 1u : 0u;
    }
    ok &= expect(resets == 1u, "a camera's cut: one reset, at the shot's first picture");
    ok &= expect(!d.reset_at(picture(5u, 1u, CutReason::None, index++)), "an older shot's picture resets nothing");
    ok &= expect(d.reset_at(picture(7u, 3u, CutReason::GameCut, index++)), "a game cut: the next shot starts over");
    ok &= expect(d.resets() == 3u && d.shot() == 3u, "three shots, three resets");
    d.forget();
    ok &= expect(d.reset_at(picture(8u, 3u, CutReason::None, index++)), "histories lost (a resize): the next picture starts over");
    return ok;
}

std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// Whether `text` holds the retired third-party denoiser's name as a word or a word's part, any case ("N", "R", "D"
// spelled out: this test's own source does not hold it): after a non-letter, an underscore or a lower-case letter
// (camel case: kDenoiseNrd), and before anything but a lower-case letter (NrdSettings, nrd_built, Nrd::).
bool names_retired_tier(const std::string& text) {
    const char word[3] = {'n', 'r', 'd'};
    for (std::size_t i = 0; i + 3u <= text.size(); ++i) {
        bool same = true;
        for (std::size_t k = 0; k < 3u && same; ++k) {
            same = std::tolower(static_cast<unsigned char>(text[i + k])) == word[k];
        }
        const unsigned char before = i == 0u ? ' ' : static_cast<unsigned char>(text[i - 1u]);
        const bool camel = std::isupper(static_cast<unsigned char>(text[i])) != 0 && std::islower(before) != 0;
        const bool start = !std::isalpha(before) || camel;
        const bool end = i + 3u == text.size() || !std::islower(static_cast<unsigned char>(text[i + 3u]));
        if (same && start && end) {
            return true;
        }
    }
    return false;
}

// The retired tier is gone from the denoiser's sources (its header, its code), and its pack shader with it.
bool the_retired_tier_is_gone(const char* root) {
    bool ok = true;
    const std::string base = root;
    for (const char* file : {"runtime/src/render/rt/rt_denoiser.cpp", "runtime/include/galaxy/render/rt/rt_denoiser.h"}) {
        const std::string text = read_file(base + "/" + file);
        ok &= expect(!text.empty(), "the denoiser's source is read");
        ok &= expect(!names_retired_tier(text), file);
    }
    ok &= expect(read_file(base + "/runtime/shaders/rt/rt_nrd_pack.hlsl").empty(), "the retired pack shader is deleted");
    ok &= expect(!names_retired_tier(read_file(base + "/runtime/shaders/rt/shaders.tsv")), "no shader table row of it");
    ok &= expect(names_retired_tier("x NRD y") && names_retired_tier("kDenoiseNrd") && names_retired_tier("Nrd::") &&
                     names_retired_tier("NrdSettings") && names_retired_tier("nrd_built") && names_retired_tier("rt_nrd_pack") &&
                     !names_retired_tier("hundred") && !names_retired_tier("Underdone"),
                 "the word check finds the name in any symbol and nothing else");
    // R7: no exposure is claimed to the denoiser: the bridges tag no exposure buffer (pre-exposure 1, scale 1).
    for (const char* file : {"runtime/src/render/streamline_bridge.cpp", "runtime/src/render/vk/streamline_vk.cpp"}) {
        const std::string text = read_file(base + "/" + file);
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

// The Direct3D 12 back end turns opacity micromaps on only with a whole Shader Model 6.9 table (rt_backend_d3d12.h
// dxil_shader_model): a DXIL container's program version read from its 'DXIL' part, and anything not a whole container
// read as none. Containers built here as dxc lays them out: "DXBC", digest, version, size, part count, part offsets.
std::vector<unsigned char> container(std::uint32_t program_version, bool program_part = true, std::uint32_t lie_size = 0u) {
    std::vector<unsigned char> b;
    const auto put = [&b](std::uint32_t v) {
        for (unsigned k = 0; k < 4u; ++k) {
            b.push_back(static_cast<unsigned char>(v >> (8u * k)));
        }
    };
    const auto tag = [&b](const char* four) { b.insert(b.end(), four, four + 4); };
    tag("DXBC");
    for (unsigned k = 0; k < 16u; ++k) {
        b.push_back(0u);
    }
    put(1u);                       // version 1.0
    put(0u);                       // size: set below
    put(2u);                       // two parts
    put(40u);                      // part 0 at 40: 'SFI0', 8 bytes
    put(56u);                      // part 1 at 56
    tag("SFI0");
    put(8u);
    put(0u);
    put(0u);
    tag(program_part ? "DXIL" : "STAT");
    put(12u);
    put(program_version);          // the program header's version word
    put(3u);
    put(0u);
    const std::uint32_t size = lie_size != 0u ? lie_size : static_cast<std::uint32_t>(b.size());
    for (unsigned k = 0; k < 4u; ++k) {
        b[24u + k] = static_cast<unsigned char>(size >> (8u * k));
    }
    return b;
}

bool the_dxil_shader_model_is_read() {
    bool ok = true;
    const auto model = [](const std::vector<unsigned char>& b) { return galaxy::render::rt::dxil_shader_model(b.data(), b.size()); };
    ok &= expect(model(container((5u << 16u) | (6u << 4u) | 9u)) == 69u, "a compute program of 6.9 reads 69");
    ok &= expect(model(container((5u << 16u) | (6u << 4u) | 6u)) == 66u, "a compute program of 6.6 reads 66");
    ok &= expect(model(container((5u << 16u) | (6u << 4u) | 9u, false)) == 0u, "no program part: none");
    ok &= expect(model(container((5u << 16u) | (6u << 4u) | 9u, true, 4096u)) == 0u, "a container whose size is not its own: none");
    std::vector<unsigned char> cut = container((5u << 16u) | (6u << 4u) | 9u);
    cut.resize(60u);
    ok &= expect(model(cut) == 0u, "a container cut short: none");
    std::vector<unsigned char> wrong = container((5u << 16u) | (6u << 4u) | 9u);
    wrong[0] = 'X';
    ok &= expect(model(wrong) == 0u, "not a DXIL container: none");
    std::vector<unsigned char> far_part = container((5u << 16u) | (6u << 4u) | 9u);
    far_part[36u] = 0xF0u;  // part 1's offset past the end
    ok &= expect(model(far_part) == 0u, "a part past the end: none");
    std::vector<unsigned char> long_part = container((5u << 16u) | (6u << 4u) | 9u);
    long_part[60u] = 0xFFu;  // the program part's size: more bytes than the container holds after it
    ok &= expect(model(long_part) == 0u, "a part longer than the container: none");
    ok &= expect(galaxy::render::rt::dxil_shader_model(nullptr, 64u) == 0u, "no bytes: none");
    // The back end reads it from the 6.9 table and says why the micromaps are off where they are (a source check).
    return ok;
}

bool the_backend_runs_micromaps_with_the_69_table(const std::string& base) {
    bool ok = true;
    const std::string text = read_file(base + "/runtime/src/render/rt/rt_backend_d3d12.cpp");
    ok &= expect(text.find("dxil_shader_model(static_cast<const unsigned char*>(code.data), code.size) != 69u") != std::string::npos, "every pass of the 6.9 table is read");
    ok &= expect(text.find("const RtShaderBytes code = micromaps ? shader_69(index) : rt_shader(static_cast<RtShader>(index));") !=
                     std::string::npos,
                 "the micromaps' passes are the 6.9 table's");
    ok &= expect(text.find("state->set->micromaps = why_off == nullptr;") != std::string::npos, "micromaps on only with nothing missing");
    ok &= expect(text.find("PRE_SM69_SHADERS;") == std::string::npos && text.find("= D3D12_PIPELINE_STATE_FLAG_RAYQUERY") == std::string::npos,
                 "the preview runtime's opt-in flag is never set");
    // The build makes that table with a compiler that writes the model, and tells the back end so; without one the 6.6 table runs alone. A driver
    // that refuses one of its passes gets the 6.6 ones: no failure before that. Planted: the tracer given up at once; the table never made.
    const auto falls_back = [](const std::string& t) {
        return t.find("state_->set->maker.result() < 0 && !state_->set->micromaps;") != std::string::npos &&
               t.find("if (state_->set->micromaps && state_->set->maker.result() < 0) {\n        state_->plain_passes();\n        return false;") != std::string::npos;
    };
    std::string given_up = text;
    const std::string kept = " && !state_->set->micromaps;";
    const std::size_t at = given_up.find(kept);
    ok &= expect(at != std::string::npos && falls_back(text) && !falls_back(given_up.erase(at, kept.size() - 1u)), "a refused 6.9 pass leaves the 6.6 ones to run");
    const auto built = [](const std::string& t) {
        return t.find("galaxy_rt_shader_header(dxil69 \"${galaxy_rt_sm69_dxc}\")") != std::string::npos && t.find("PRIVATE GALAXY_RT_DXIL69=1") != std::string::npos &&
               t.find("galaxy_rt_takes_dxil(galaxy_render)") != std::string::npos;
    };
    std::string never = read_file(base + "/runtime/src/render/rt/rt_sources.cmake");
    const bool made = built(never);
    const std::size_t rule = never.find("galaxy_rt_shader_header(dxil69");
    ok &= expect(made && rule != std::string::npos && !built(never.erase(rule, 30u)) && text.find("#if defined(GALAXY_RT_DXIL69)\n#include \"rt_shaders_dxil69.h\"") != std::string::npos,
                 "the build makes the 6.9 table where a compiler writes it");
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
    ok &= the_tiers_have_distinct_names();
    ok &= the_dlssd_options_pin_the_latest_model();
    ok &= the_builtin_denoisers_passes();
    ok &= the_histories_start_over_once_a_shot();
    ok &= the_retired_tier_is_gone(root);
    ok &= the_missing_upscaler_falls_back_to_fsr3();
    ok &= the_renderers_run_and_log_the_fallback(root);
    ok &= the_dxil_shader_model_is_read();
    ok &= the_backend_runs_micromaps_with_the_69_table(root);
    if (ok) {
        std::cout << "rt denoiser tests passed\n";
    }
    return ok ? 0 : 1;
}
