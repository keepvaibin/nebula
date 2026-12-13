// SPDX-License-Identifier: GPL-3.0-only
// The bloom's arithmetic for C++: the shader's own text (runtime/shaders/pbr/bloom_core.hlsli), and the whole chain run
// on a picture in memory, as karis_bloom.hlsl runs it on the GPU.
#pragma once

#include <vector>

#include "galaxy/render/pbr/surface_closure.h"

namespace galaxy::pbr {
// surface_closure.h has brought the file this one includes.
#include "../../../../shaders/pbr/bloom_core.hlsli"

struct BloomPicture {
    int width = 0, height = 0;
    std::vector<float3> light;
    std::vector<float> kept;  // a level's: of the light read, the share the first halving left

    BloomPicture() = default;
    BloomPicture(int w, int h) : width(w), height(h), light(static_cast<std::size_t>(w) * h), kept(light.size(), 1.0f) {}
    float3& at(int x, int y) { return light[static_cast<std::size_t>(y) * width + x]; }
    const float3& at(int x, int y) const { return light[static_cast<std::size_t>(y) * width + x]; }
    float3 sum() const;
};

struct BloomSettings {
    float share = 0.04f;   // of the picture's light that goes to the halo
    float spread = 0.85f;  // of each level, what comes from the wider ones
    float radius = 1.0f;   // the tent's reach, texels of the level read
};

BloomPicture bloom(const BloomPicture& scene, const BloomSettings& settings);

}  // namespace galaxy::pbr
