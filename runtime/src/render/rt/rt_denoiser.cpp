// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/rt/rt_denoiser.h"

namespace galaxy::render::rt {

DenoiserTier select_denoiser_tier(const RtCaps& caps, const DenoiserCaps& denoiser) noexcept {
    if (!rt_capable(caps) || (denoiser.choice != kDenoiseAuto && denoiser.choice != kDenoiseDlss)) {
        return DenoiserTier::None;  // no tracer, no signals to denoise; or the built-in denoiser chosen (or a retired value)
    }
    switch (denoiser.api) {
    case DenoiserApi::D3D12:
    case DenoiserApi::Vulkan:
        return denoiser.dlss_rr_supported && denoiser.player_chose_dlss ? DenoiserTier::RayReconstruction : DenoiserTier::None;
    case DenoiserApi::Metal:
        return denoiser.metalfx_denoised && denoiser.player_chose_metalfx ? DenoiserTier::MetalFxDenoised : DenoiserTier::None;
    }
    return DenoiserTier::None;
}

const char* denoiser_tier_name(DenoiserTier tier) noexcept {
    switch (tier) {
    case DenoiserTier::None: return "built-in denoiser";
    case DenoiserTier::RayReconstruction: return "DLSS Ray Reconstruction";
    case DenoiserTier::MetalFxDenoised: return kMetalDenoisedScalerClass;
    }
    return "built-in denoiser";
}

#if !defined(__APPLE__)
bool metalfx_denoised_scaler_available() noexcept { return false; }
#endif

}  // namespace galaxy::render::rt
