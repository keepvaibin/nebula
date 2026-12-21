// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// apple_gpu_features.h: an Intel Mac's GPU (no Apple family) takes no Apple-GPU feature whatever it answers; an Apple
// GPU takes memoryless targets and the MetalFX scalers it says it has, and no more.
#include "galaxy/render/apple_gpu_features.h"

#include <iostream>

namespace {
using galaxy::render::apple_gpu_features;
using galaxy::render::AppleGpuAnswers;
using galaxy::render::AppleGpuFeatures;

bool expect(bool value, const char* text) {
    if (!value) {
        std::cerr << "FAIL: " << text << '\n';
    }
    return value;
}

bool none(const AppleGpuFeatures& f) {
    return !f.tile_based && !f.memoryless && !f.metalfx_spatial && !f.metalfx_temporal && !f.metalfx_interpolation;
}
}  // namespace

int main() {
    bool ok = true;
    // An Intel Mac: Intel or AMD graphics, of no MTLGPUFamilyApple, whether or not it says yes to MetalFX.
    ok &= expect(none(apple_gpu_features(AppleGpuAnswers{})), "an Intel Mac's GPU that says no to all takes nothing");
    ok &= expect(none(apple_gpu_features(AppleGpuAnswers{0u, true, true, true})),
                 "an Intel Mac's GPU that says yes to MetalFX still takes no MetalFX and no tile memory");
    static_assert(!apple_gpu_features(AppleGpuAnswers{0u, true, true, true}).metalfx_temporal);
    // Apple silicon: tile memory always; each MetalFX scaler as the device says.
    const AppleGpuFeatures m1 = apple_gpu_features(AppleGpuAnswers{7u, true, true, false});
    ok &= expect(m1.tile_based && m1.memoryless, "an Apple GPU keeps targets in tile memory");
    ok &= expect(m1.metalfx_spatial && m1.metalfx_temporal && !m1.metalfx_interpolation,
                 "an Apple GPU takes the MetalFX scalers it has and not the one it lacks");
    const AppleGpuFeatures a8 = apple_gpu_features(AppleGpuAnswers{2u, false, false, false});
    ok &= expect(a8.memoryless && !a8.metalfx_spatial && !a8.metalfx_temporal,
                 "an Apple GPU with no MetalFX has tile memory and no scaler");
    std::cout << (ok ? "apple_gpu_features: ok\n" : "apple_gpu_features: FAILED\n");
    return ok ? 0 : 1;
}
