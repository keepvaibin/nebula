// SPDX-License-Identifier: GPL-3.0-only
// The denoiser plumbing (galaxy/render/rt/rt_denoiser.h and rt_denoiser_dlssd.h): which tier a run uses from the caps it
// has, the options Streamline's Ray Reconstruction is given (the latest transformer preset on every mode, linear HDR colour,
// packed normals), the denoisers NRD is asked for covering every signal once, and the Metal fallback's names.
#include "galaxy/render/rt/rt_denoiser.h"
#include "galaxy/render/rt/rt_denoiser_dlssd.h"

#include <cstring>
#include <iostream>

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
    // The plug-in without the player's choice does not replace the upscaler; with NRD built, NRD runs.
    c.player_chose_dlss = false;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::None, "DLSS not chosen, no NRD: none");
    c.nrd_built = true;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::Nrd, "DLSS not chosen, NRD built: tier 2");
    c.dlss_rr_supported = false;
    c.player_chose_dlss = true;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::Nrd, "DLSS chosen on a GPU without the plug-in: NRD");
    // Ray Reconstruction wins over NRD where both could run.
    c.dlss_rr_supported = true;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::RayReconstruction, "both could run: tier 1");
    // A device that cannot trace has nothing to denoise.
    RtCaps weak = full();
    weak.ray_queries = false;
    ok &= expect(select_denoiser_tier(weak, c) == DenoiserTier::None, "no ray queries: none");
    return ok;
}

// The player's DENOISER narrows the tier: the built-in filters alone, or only the tier named, which falls back to the
// built-in filters where it cannot run (never to another tier); auto as before.
bool the_players_choice_narrows_the_tier() {
    bool ok = true;
    DenoiserCaps c;
    c.dlss_rr_supported = c.player_chose_dlss = c.nrd_built = true;
    c.choice = kDenoiseAuto;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::RayReconstruction, "auto: the best that runs");
    c.choice = kDenoiseBuiltIn;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::None, "built-in: the tracer's own filters, whatever else runs");
    c.choice = kDenoiseNrd;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::Nrd, "NRD chosen: NRD, though Ray Reconstruction could run");
    c.nrd_built = false;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::None, "NRD chosen in a build without it: the built-in filters");
    c.choice = kDenoiseDlss;
    c.nrd_built = true;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::RayReconstruction, "Ray Reconstruction chosen: it runs");
    c.player_chose_dlss = false;
    ok &= expect(select_denoiser_tier(full(), c) == DenoiserTier::None,
                 "Ray Reconstruction chosen without DLSS upscaling: the built-in filters, not NRD");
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
    m.dlss_rr_supported = m.player_chose_dlss = m.nrd_built = true;  // never Metal's
    ok &= expect(select_denoiser_tier(full(), m) == DenoiserTier::None, "Metal on macOS 14 and 15: the fallback, never DLSS or NRD");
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
    const DenoiserTier all[] = {DenoiserTier::None, DenoiserTier::RayReconstruction, DenoiserTier::Nrd, DenoiserTier::MetalFxDenoised};
    bool ok = expect(static_cast<int>(DenoiserTier::None) == 0 && static_cast<int>(DenoiserTier::RayReconstruction) == 1 &&
                         static_cast<int>(DenoiserTier::Nrd) == 2 && static_cast<int>(DenoiserTier::MetalFxDenoised) == 3,
                     "the tiers are numbered 0 to 3");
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
        ok &= expect(options.preExposure == 1.0f && options.exposureScale == 1.0f, "exposure comes as a tagged buffer");
    }
    return ok;
}

// NRD: SIGMA for the sun, RELAX for the lamps, REBLUR (SH) for indirect light and reflections; every signal once.
bool nrd_covers_every_signal_once() {
    bool ok = true;
    std::uint32_t seen = 0u;
    for (std::size_t i = 0; i < kNrdInstanceCount; ++i) {
        const NrdInstance& n = nrd_instances()[i];
        ok &= expect((seen & n.signals) == 0u, "no signal goes to two denoisers");
        seen |= n.signals;
        ok &= expect(n.nrd_name != nullptr && n.inputs != nullptr && n.signals != 0u, "each instance names its denoiser and inputs");
        if (n.denoiser == NrdDenoiser::SigmaShadowTranslucency) {
            ok &= expect(std::strcmp(n.nrd_name, "SIGMA_SHADOW_TRANSLUCENCY") == 0 && n.signals == kSignalSun, "SIGMA takes the sun");
        } else if (n.denoiser == NrdDenoiser::ReblurDiffuseSpecularSh) {
            ok &= expect(std::strcmp(n.nrd_name, "REBLUR_DIFFUSE_SPECULAR_SH") == 0 && n.signals == (kSignalIndirect | kSignalReflect),
                         "REBLUR SH takes indirect light and reflections");
        } else {
            ok &= expect(std::strcmp(n.nrd_name, "RELAX_DIFFUSE_SPECULAR") == 0 && n.signals == kSignalLights, "RELAX takes the lamps");
        }
    }
    ok &= expect(seen == kSignalAll, "the three together take all four signals");
    ok &= expect(std::strstr(nrd_packing().in_normal_roughness, "PackNormalAndRoughness") != nullptr, "the packing is named");
    return ok;
}

}  // namespace

int main() {
    bool ok = the_tier_follows_the_caps();
    ok &= the_players_choice_narrows_the_tier();
    ok &= metal_has_its_own_tiers();
    ok &= the_tiers_have_distinct_names();
    ok &= the_dlssd_options_pin_the_latest_model();
    ok &= nrd_covers_every_signal_once();
    if (ok) {
        std::cout << "rt denoiser tests passed\n";
    }
    return ok ? 0 : 1;
}
