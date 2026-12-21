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

namespace {

// The built-in denoiser's five passes over the lamps' light, in order (the bounce's are the same shaders at half size,
// their nodes named "indirect-"): rt_walk.h kRtNodes holds them in this order.
constexpr BuiltInPass kBuiltIn[kBuiltInPassCount] = {
    {BuiltInStep::Temporal, RtShader::LightsTime, 0u, ImageFormat::Rgba16f, "lights-time"},
    {BuiltInStep::Variance, RtShader::LightsVariance, 0u, ImageFormat::R16f, "lights-variance"},
    {BuiltInStep::Atrous, RtShader::LightsSpace, 1u, ImageFormat::Rgba16f, "lights-space-1"},
    {BuiltInStep::Atrous, RtShader::LightsSpace, 2u, ImageFormat::Rgba16f, "lights-space-2"},
    {BuiltInStep::Atrous, RtShader::LightsSpace, 4u, ImageFormat::Rgba16f, "lights-space-4"},
};
static_assert(is_half_float(kBuiltIn[0].writes) && is_half_float(kBuiltIn[1].writes) && is_half_float(kBuiltIn[2].writes) &&
                  is_half_float(kBuiltIn[3].writes) && is_half_float(kBuiltIn[4].writes),
              "every built-in pass writes a half float");

}  // namespace

const BuiltInPass* builtin_denoiser_passes() noexcept { return kBuiltIn; }

#if !defined(__APPLE__)
bool metalfx_denoised_scaler_available() noexcept { return false; }
#endif

}  // namespace galaxy::render::rt
