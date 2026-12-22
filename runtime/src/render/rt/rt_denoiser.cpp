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

// The built-in denoiser's five passes, in order: rt_walk.h kRtNodes holds them in this order.
constexpr BuiltInPass kBuiltIn[kBuiltInPassCount] = {
    {BuiltInStep::PreBlur, RtShader::DenoisePreblur, ImageFormat::Rgba16f, "denoise-preblur"},
    {BuiltInStep::Temporal, RtShader::DenoiseTemporal, ImageFormat::Rgba16f, "denoise-temporal"},
    {BuiltInStep::HistoryFix, RtShader::DenoiseHistoryFix, ImageFormat::Rgba16f, "denoise-history-fix"},
    {BuiltInStep::Blur, RtShader::DenoiseBlur, ImageFormat::Rgba16f, "denoise-blur"},
    {BuiltInStep::PostBlur, RtShader::DenoisePostblur, ImageFormat::Rgba16f, "denoise-postblur"},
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
