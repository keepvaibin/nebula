// SPDX-License-Identifier: GPL-3.0-only
// The denoiser plumbing (galaxy/render/rt/rt_denoiser.h and rt_denoiser_dlssd.h): which tier a run uses from the caps it
// has, the options Streamline's Ray Reconstruction is given (the latest transformer preset on every mode, linear HDR colour,
// packed normals), the built-in denoiser's five half-float passes, its histories starting over once a shot
// (ShotContinuityTracker), the Metal fallback's names, and no trace of the retired third-party tier in the sources.
#include "galaxy/render/rt/rt_denoiser.h"
#include "galaxy/render/rt/rt_denoiser_dlssd.h"

#include <cctype>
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
    c.metalfx_denoised = true;
    c.choice = kDenoiseBuiltIn;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::None, "Metal too takes the built-in choice");
    return ok;
}

bool metal_has_its_own_tiers() {
    bool ok = true;
    DenoiserCaps m;
    m.api = DenoiserApi::Metal;
    m.dlss_rr_supported = m.player_chose_dlss = true;  // never Metal's
    ok &= expect(select_denoiser_tier(full(), m) == DenoiserTier::None, "Metal on macOS 14 and 15: the fallback, never DLSS");
    m.metalfx_denoised = true;
    ok &= expect(select_denoiser_tier(full(), m) == DenoiserTier::MetalFxDenoised, "macOS 16 with the scaler: tier 3");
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

// The built-in denoiser: temporal, variance, three a-trous steps 1, 2 and 4 apart, each writing a half float, the
// variance before the steps that read it.
bool the_builtin_denoiser_has_five_half_float_passes() {
    bool ok = expect(kBuiltInPassCount == 5u, "five passes");
    const BuiltInPass* p = builtin_denoiser_passes();
    ok &= expect(p[0].step == BuiltInStep::Temporal && p[0].shader == RtShader::LightsTime, "1: the temporal pass");
    ok &= expect(p[1].step == BuiltInStep::Variance && p[1].shader == RtShader::LightsVariance && p[1].writes == ImageFormat::R16f,
                 "2: the variance pass, its deviation in R16F");
    const std::uint8_t spacing[3] = {1u, 2u, 4u};
    for (unsigned i = 0; i < 3u; ++i) {
        ok &= expect(p[2u + i].step == BuiltInStep::Atrous && p[2u + i].shader == RtShader::LightsSpace && p[2u + i].spacing == spacing[i],
                     "3-5: the a-trous steps 1, 2 and 4 apart");
    }
    for (std::size_t i = 0; i < kBuiltInPassCount; ++i) {
        ok &= expect(is_half_float(p[i].writes), "every pass writes a half float");
        ok &= expect(p[i].node != nullptr && std::strncmp(p[i].node, "lights-", 7u) == 0, "each names its node");
    }
    ok &= expect(!is_half_float(ImageFormat::Rgba8) && !is_half_float(ImageFormat::Rgba32f), "the check refuses other formats");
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

}  // namespace

int main(int argc, char** argv) {
    const char* root = argc > 1 ? argv[1] : ".";  // the source tree (ctest passes it)
    bool ok = the_tier_follows_the_caps();
    ok &= the_players_choice_narrows_the_tier();
    ok &= metal_has_its_own_tiers();
    ok &= the_tiers_have_distinct_names();
    ok &= the_dlssd_options_pin_the_latest_model();
    ok &= the_builtin_denoiser_has_five_half_float_passes();
    ok &= the_histories_start_over_once_a_shot();
    ok &= the_retired_tier_is_gone(root);
    if (ok) {
        std::cout << "rt denoiser tests passed\n";
    }
    return ok ? 0 : 1;
}
