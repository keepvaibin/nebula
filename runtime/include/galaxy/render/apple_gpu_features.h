// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The Metal features only Apple's own GPUs (Apple silicon, the A series: tile-based deferred renderers) are given,
// decided from what the device says of itself (mtl/mtl_context.mm caps_of). An Intel Mac's GPUs (Intel, AMD) are of no
// MTLGPUFamilyApple, so they take none of them, and each has its fallback: render targets kept in memory, the renderer's
// own upscaling in place of MetalFX. Plain C++, so the unit tests check it on every system
// (apple_gpu_features_tests.cpp); tools/check_apple_gpu_features.py keeps the Metal code's uses behind these answers.

namespace galaxy::render {

// The device's own answers.
struct AppleGpuAnswers {
    unsigned apple_family = 0u;          // the highest MTLGPUFamilyApple<n> it is of; 0: not an Apple GPU (an Intel Mac's)
    bool metalfx_spatial = false;        // MTLFXSpatialScalerDescriptor supportsDevice:
    bool metalfx_temporal = false;       // MTLFXTemporalScalerDescriptor supportsDevice:
    bool metalfx_interpolation = false;  // MTLFXFrameInterpolatorDescriptor supportsDevice:
};

struct AppleGpuFeatures {
    bool tile_based = false;             // an Apple GPU: targets stored and loaded at pass edges, tile memory
    bool memoryless = false;             // render targets in tile memory only
    bool metalfx_spatial = false;
    bool metalfx_temporal = false;
    bool metalfx_interpolation = false;
};

// MetalFX is taken only on an Apple GPU, whatever another GPU answers: its scalers are made for Apple's GPUs, and an
// Intel Mac draws with the renderer's own upscaling, the same path as a device with no MetalFX at all.
constexpr AppleGpuFeatures apple_gpu_features(const AppleGpuAnswers& answers) noexcept {
    AppleGpuFeatures features;
    features.tile_based = answers.apple_family != 0u;
    features.memoryless = features.tile_based;
    features.metalfx_spatial = features.tile_based && answers.metalfx_spatial;
    features.metalfx_temporal = features.tile_based && answers.metalfx_temporal;
    features.metalfx_interpolation = features.tile_based && answers.metalfx_interpolation;
    return features;
}

}  // namespace galaxy::render
