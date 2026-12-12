// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/rt/rt_denoiser.h"

namespace galaxy::render::rt {

DenoiserTier select_denoiser_tier(const RtCaps& caps, const DenoiserCaps& denoiser) noexcept {
    if (!rt_capable(caps) || denoiser.choice == kDenoiseBuiltIn) {
        return DenoiserTier::None;  // no tracer, no signals to denoise; or the player's choice of the built-in filters
    }
    const bool auto_choice = denoiser.choice != kDenoiseDlss && denoiser.choice != kDenoiseNrd;
    switch (denoiser.api) {
    case DenoiserApi::D3D12:
    case DenoiserApi::Vulkan:
        if ((auto_choice || denoiser.choice == kDenoiseDlss) && denoiser.dlss_rr_supported && denoiser.player_chose_dlss) {
            return DenoiserTier::RayReconstruction;
        }
        return (auto_choice || denoiser.choice == kDenoiseNrd) && denoiser.nrd_built ? DenoiserTier::Nrd : DenoiserTier::None;
    case DenoiserApi::Metal:
        return denoiser.metalfx_denoised ? DenoiserTier::MetalFxDenoised : DenoiserTier::None;
    }
    return DenoiserTier::None;
}

const char* denoiser_tier_name(DenoiserTier tier) noexcept {
    switch (tier) {
    case DenoiserTier::None: return "built-in filters";
    case DenoiserTier::RayReconstruction: return "DLSS Ray Reconstruction";
    case DenoiserTier::Nrd: return "NRD";
    case DenoiserTier::MetalFxDenoised: return kMetalDenoisedScalerClass;
    }
    return "built-in filters";
}

namespace {

constexpr NrdInstance kNrd[kNrdInstanceCount] = {
    {NrdDenoiser::SigmaShadowTranslucency, "SIGMA_SHADOW_TRANSLUCENCY", kSignalSun, "g_sun_raw"},
    {NrdDenoiser::RelaxDiffuseSpecular, "RELAX_DIFFUSE_SPECULAR", kSignalLights, "g_di_diff_raw, g_di_spec_raw"},
    {NrdDenoiser::ReblurDiffuseSpecularSh, "REBLUR_DIFFUSE_SPECULAR_SH", kSignalIndirect | kSignalReflect,
     "g_gi_raw, g_refl_raw"},
};

}  // namespace

const NrdInstance* nrd_instances() noexcept { return kNrd; }

NrdPacking nrd_packing() noexcept {
    return {"-g_guide.r (eye distance, positive ahead)", "NRD_FrontEnd_PackNormalAndRoughness(worldN, roughness, material class)",
            "(dx_uv, dy_uv, dz_viewZ)"};
}

#if !defined(__APPLE__)
bool metalfx_denoised_scaler_available() noexcept { return false; }
#endif

}  // namespace galaxy::render::rt
