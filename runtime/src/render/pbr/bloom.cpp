// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/pbr/bloom.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace galaxy::pbr {
namespace {

// What a linear sampler held at the edges reads at `u`, `v` (0 to 1).
template <class T, class Get>
T sampled(const BloomPicture& p, float u, float v, Get get) {
    const float x = u * static_cast<float>(p.width) - 0.5f;
    const float y = v * static_cast<float>(p.height) - 0.5f;
    const float fx = std::floor(x), fy = std::floor(y);
    const auto texel = [&](int dx, int dy) {
        const int tx = std::clamp(static_cast<int>(fx) + dx, 0, p.width - 1);
        const int ty = std::clamp(static_cast<int>(fy) + dy, 0, p.height - 1);
        return get(static_cast<std::size_t>(ty) * p.width + tx);
    };
    return lerp(lerp(texel(0, 0), texel(1, 0), x - fx), lerp(texel(0, 1), texel(1, 1), x - fx), y - fy);
}

float3 light_at(const BloomPicture& p, float u, float v) {
    return sampled<float3>(p, u, v, [&](std::size_t n) { return p.light[n]; });
}

BloomPicture halved(const BloomPicture& from, bool first) {
    BloomPicture to(std::max(from.width / 2, 1), std::max(from.height / 2, 1));
    const float tx = 1.0f / static_cast<float>(from.width), ty = 1.0f / static_cast<float>(from.height);
    for (int y = 0; y < to.height; ++y) {
        for (int x = 0; x < to.width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(to.width);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(to.height);
            const auto tap = [&](float dx, float dy) { return light_at(from, u + dx * tx, v + dy * ty); };
            BloomTaps t;
            t.a = tap(-2, -2), t.b = tap(0, -2), t.c = tap(2, -2);
            t.d = tap(-2, 0), t.e = tap(0, 0), t.f = tap(2, 0);
            t.g = tap(-2, 2), t.h = tap(0, 2), t.i = tap(2, 2);
            t.j = tap(-1, -1), t.k = tap(1, -1), t.l = tap(-1, 1), t.m = tap(1, 1);
            const BloomHalf half = bloom_halve(t, first);
            to.at(x, y) = half.light;
            to.kept[static_cast<std::size_t>(y) * to.width + x] = half.kept;
        }
    }
    return to;
}

float3 wider_at(const BloomPicture& p, float u, float v, float radius) {
    const float tx = radius / static_cast<float>(p.width), ty = radius / static_cast<float>(p.height);
    const auto tap = [&](float dx, float dy) { return light_at(p, u + dx * tx, v + dy * ty); };
    return bloom_tent(tap(0, 0), tap(-1, 0) + tap(1, 0) + tap(0, -1) + tap(0, 1), tap(-1, -1) + tap(1, 1) + tap(-1, 1) + tap(1, -1));
}

}  // namespace

float3 BloomPicture::sum() const {
    double r = 0, g = 0, b = 0;
    for (const float3& c : light) {
        r += c.x, g += c.y, b += c.z;
    }
    return {static_cast<float>(r), static_cast<float>(g), static_cast<float>(b)};
}

BloomPicture bloom(const BloomPicture& scene, const BloomSettings& settings) {
    std::array<BloomPicture, kBloomLevels> level;
    level[0] = halved(scene, true);
    for (uint n = 1; n < kBloomLevels; ++n) {
        level[n] = halved(level[n - 1], false);
    }
    const auto each = [](BloomPicture& to, auto&& write) {
        for (int y = 0; y < to.height; ++y) {
            for (int x = 0; x < to.width; ++x) {
                write(x, y, (static_cast<float>(x) + 0.5f) / static_cast<float>(to.width), (static_cast<float>(y) + 0.5f) / static_cast<float>(to.height));
            }
        }
    };
    for (uint n = kBloomLevels - 1; n > 0; --n) {
        BloomPicture& own = level[n - 1];
        const BloomPicture& from = level[n];
        each(own, [&](int x, int y, float u, float v) { own.at(x, y) = bloom_join(own.at(x, y), wider_at(from, u, v, settings.radius), settings.spread); });
    }
    BloomPicture out(scene.width, scene.height);
    each(out, [&](int x, int y, float u, float v) {
        const float kept = saturate(sampled<float>(level[0], u, v, [&](std::size_t n) { return level[0].kept[n]; }));
        out.at(x, y) = bloom_mix(scene.at(x, y), wider_at(level[0], u, v, settings.radius), kept, settings.share);
    });
    return out;
}

}  // namespace galaxy::pbr
