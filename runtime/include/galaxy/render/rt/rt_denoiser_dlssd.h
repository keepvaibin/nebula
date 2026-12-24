// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Tier 1 of the denoiser (rt_denoiser.h): the options Streamline's DLSS Ray Reconstruction takes, filled in one place for
// both renderers' Streamline code (streamline_bridge.cpp on Direct3D 12, vk/streamline_vk.cpp on Vulkan) to call, so the two
// can never differ (spec 4.1, trap 6).
//
// Streamline's header sets every preset to eDefault, which the plug-in may change with an update. Nebula pins the latest
// transformer model, ePresetF, on every mode of the struct (a mode the player picks later has the same model), and says the
// colour buffers are linear HDR: the whole picture, the raster's sky and effects with the traced light, is turned into light
// right before the denoiser (rt_light_boundary.hlsl; audit 05 5.4 R1), no exposure is claimed (pre-exposure 1
// and no exposure buffer tagged: the light is the scene's own, R7), and the normals come packed with the roughness in w
// (rt_rr_guides.hlsl).
//
// The caller sets what changes per frame itself: the matrices (worldToCameraView, cameraViewToWorld) and, when the size
// or the mode changes, the output size. Streamline's include directory is the includer's (sl_dlss_d.h).

#include <sl.h>
#include <sl_consts.h>
#include <sl_dlss.h>
#include <sl_dlss_d.h>

#include <cstdint>

#include "galaxy/render/rt/rt_denoiser.h"

namespace galaxy::render::rt {

// The form it takes its guides and its light in: Rec.709, the primaries it was made with, and the light before sparks and glows (its guide's
// Color Before Transparency).
inline GuideForm dlssd_guide_form() noexcept {
    GuideForm form;
    form.rec709 = true;
    form.light_before = true;
    return form;
}

// `mode`: the DLSS mode the player's setting names (sl::DLSSMode::eDLAA, eMaxQuality, eBalanced, eMaxPerformance,
// eUltraPerformance, eUltraQuality; eOff leaves the denoiser off). The output size is the display's.
inline void fill_dlssd_options(sl::DLSSDOptions& options, sl::DLSSMode mode, std::uint32_t output_width,
                               std::uint32_t output_height) noexcept {
    options.mode = mode;
    options.outputWidth = output_width;
    options.outputHeight = output_height;
    options.sharpness = 0.0f;
    options.preExposure = 1.0f;  // the light is not exposed before the denoiser, and no exposure buffer is tagged (R7)
    options.exposureScale = 1.0f;
    options.colorBuffersHDR = sl::Boolean::eTrue;
    options.normalRoughnessMode = sl::DLSSDNormalRoughnessMode::ePacked;
    options.alphaUpscalingEnabled = sl::Boolean::eFalse;
    options.dlaaPreset = sl::DLSSDPreset::ePresetF;
    options.qualityPreset = sl::DLSSDPreset::ePresetF;
    options.balancedPreset = sl::DLSSDPreset::ePresetF;
    options.performancePreset = sl::DLSSDPreset::ePresetF;
    options.ultraPerformancePreset = sl::DLSSDPreset::ePresetF;
    options.ultraQualityPreset = sl::DLSSDPreset::ePresetF;
}

}  // namespace galaxy::render::rt
