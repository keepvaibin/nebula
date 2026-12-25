// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/rt/rt_denoiser.h"

namespace galaxy::render::rt {

DenoiserTier select_denoiser_tier(const RtCaps& caps, const DenoiserCaps& denoiser) noexcept {
    if (!rt_capable(caps)) {
        return DenoiserTier::None;  // no tracer, no signals to denoise
    }
    if (denoiser.choice == kDenoiseAuto || denoiser.choice == kDenoiseDlss) {
        switch (denoiser.api) {
        case DenoiserApi::D3D12:
        case DenoiserApi::Vulkan:
            if (denoiser.dlss_rr_supported && denoiser.player_chose_dlss) {
                return DenoiserTier::RayReconstruction;
            }
            break;
        case DenoiserApi::Metal:
            if (denoiser.metalfx_denoised && denoiser.player_chose_metalfx) {
                return DenoiserTier::MetalFxDenoised;
            }
            break;
        }
    }
    return denoiser.nrd_installed ? DenoiserTier::Nrd : DenoiserTier::None;
}

const char* denoiser_tier_name(DenoiserTier tier) noexcept {
    switch (tier) {
    case DenoiserTier::None: return "none";
    case DenoiserTier::RayReconstruction: return "DLSS Ray Reconstruction";
    case DenoiserTier::Nrd: return "the built-in denoiser";
    case DenoiserTier::MetalFxDenoised: return kMetalDenoisedScalerClass;
    }
    return "none";
}

#if !defined(__APPLE__)
bool metalfx_denoised_scaler_available() noexcept { return false; }
#endif

}  // namespace galaxy::render::rt
