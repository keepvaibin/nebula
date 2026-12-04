// SPDX-License-Identifier: GPL-3.0-only
#include "render/core/rt_emitters.h"

#include <algorithm>
#include <cmath>

namespace galaxy::render::core {

namespace {

// sRGB to linear, the luminance kept (a lamp's colour names its hue; its strength is its candela).
void linear_colour(const float in[3], float out[3]) {
    float before = 0.0f, after = 0.0f;
    static constexpr float kLuma[3] = {0.2126f, 0.7152f, 0.0722f};
    for (unsigned c = 0; c < 3u; ++c) {
        const float x = std::clamp(in[c], 0.0f, 1.0f);
        out[c] = x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
        before += kLuma[c] * x;
        after += kLuma[c] * out[c];
    }
    const float scale = after > 1e-6f ? before / after : 1.0f;
    for (unsigned c = 0; c < 3u; ++c) {
        out[c] *= scale;
    }
}

std::uint32_t emitter_id(std::uint64_t id) noexcept {
    const std::uint32_t folded = static_cast<std::uint32_t>(id ^ (id >> 32u));
    return folded != 0u ? folded : 1u;
}

}  // namespace

float rt_stage_exposure(float ambient, float key, float low, float high) noexcept {
    const float lit = std::isfinite(ambient + key) ? std::clamp((ambient + key) / 1.2f, 0.0f, 1.0f) : 0.5f;
    low = std::isfinite(low) ? std::max(low, 1.0f) : 40.0f;
    high = std::isfinite(high) ? std::max(high, low) : std::max(150.0f, low);
    return low + (high - low) * lit;
}

void RtEmitterList::begin() noexcept {
    emitters_.clear();
}

bool RtEmitterList::is_light(const RtLamp& lamp) noexcept {
    return std::isfinite(lamp.reach + lamp.candela + lamp.radius + lamp.position[0] + lamp.position[1] + lamp.position[2] +
                         lamp.colour[0] + lamp.colour[1] + lamp.colour[2]) &&
           (lamp.reach > 0.0f || lamp.candela > 0.0f);
}

bool RtEmitterList::add_lamp(const RtLamp& lamp, const float eye[12]) noexcept {
    if (emitters_.size() >= kRtMostEmitters || !is_light(lamp)) {
        return false;
    }
    // Its intensity: the caller's, or from the game's own falloff: its light is half at `reach`, and the game means a
    // surface there well lit (a quarter of a bright day's exposure: 37.5 lux at that distance).
    const float half_metres = lamp.reach / kRtUnitsPerMetre;
    const float candela = std::min(lamp.candela > 0.0f ? lamp.candela : 37.5f * half_metres * half_metres, 5000.0f);
    if (!(candela > 0.0f)) {
        return false;
    }
    RtEmitter& e = emitters_.emplace_back();
    float linear[3];
    linear_colour(lamp.colour, linear);
    for (unsigned r = 0; r < 3u; ++r) {
        e.centre[r] = eye[r * 4u] * lamp.position[0] + eye[r * 4u + 1u] * lamp.position[1] + eye[r * 4u + 2u] * lamp.position[2] + eye[r * 4u + 3u];
        e.colour[r] = linear[r] * candela;
    }
    // Its body's size where the game knows it, else a small lamp's.
    e.radius = lamp.radius > 0.0f ? std::clamp(lamp.radius, 5.0f, 400.0f) : 25.0f;
    e.id = emitter_id(lamp.id);
    return true;
}

void RtEmitterList::finish(float exposure_lux) noexcept {
    const float exposure = std::isfinite(exposure_lux) ? std::max(exposure_lux, 1.0f) : 150.0f;
    for (RtEmitter& e : emitters_) {
        const float metres = e.radius / kRtUnitsPerMetre;
        const float candela = std::max({e.colour[0], e.colour[1], e.colour[2], 0.0f});
        // emitter_light adds colour x r^2 / (d^2 + r^2): the colour is what it gives at d = 0, I / r^2 (in metres), over
        // the exposure, so far off it is I / d^2 over the exposure.
        const float at_source = 1.0f / (exposure * metres * metres);
        for (float& c : e.colour) {
            c *= at_source;
        }
        // Where it adds under a fiftieth of a lit surface: I / d^2 = 0.02 E.
        e.reach = std::clamp(kRtUnitsPerMetre * std::sqrt(candela / (0.02f * exposure)), e.radius * 2.0f, 4000.0f);
    }
}

void RtEmitterList::bin(unsigned width, unsigned height, const float ray[4]) {
    across_ = (width + kRtEmitterTile - 1u) / kRtEmitterTile;
    down_ = (height + kRtEmitterTile - 1u) / kRtEmitterTile;
    const std::size_t tile_count = std::size_t{across_} * down_;
    tiles_.assign(std::max<std::size_t>(tile_count * 2u, 2u), 0u);
    entries_.clear();
    if (tile_count == 0u || emitters_.empty()) {
        entries_.assign(1u, 0u);
        return;
    }
    struct Reach {
        std::uint32_t x0, y0, x1, y1;
    };
    std::vector<Reach> reaches(emitters_.size());
    for (std::size_t n = 0; n < emitters_.size(); ++n) {
        const RtEmitter& e = emitters_[n];
        Reach& reach = reaches[n];
        reach = {1u, 1u, 0u, 0u};  // no tile
        const float nearest = -e.centre[2] - e.reach, farthest = -e.centre[2] + e.reach;
        if (!(farthest > 1.0f)) {
            continue;  // behind the eye
        }
        if (!(nearest > 1.0f)) {
            reach = {0u, 0u, across_ - 1u, down_ - 1u};  // about the eye: every tile
        } else {
            float low_x = 1e30f, low_y = 1e30f, high_x = -1e30f, high_y = -1e30f;
            for (unsigned corner = 0; corner < 8u; ++corner) {
                const float x = e.centre[0] + ((corner & 1u) != 0u ? e.reach : -e.reach);
                const float y = e.centre[1] + ((corner & 2u) != 0u ? e.reach : -e.reach);
                const float w = (corner & 4u) != 0u ? nearest : farthest;
                const float px = (x / w - ray[1]) / ray[0];
                const float py = (y / w - ray[3]) / ray[2];
                low_x = std::min(low_x, px);
                high_x = std::max(high_x, px);
                low_y = std::min(low_y, py);
                high_y = std::max(high_y, py);
            }
            if (!std::isfinite(low_x + low_y + high_x + high_y) || high_x < 0.0f || high_y < 0.0f ||
                low_x >= static_cast<float>(width) || low_y >= static_cast<float>(height)) {
                continue;
            }
            reach.x0 = static_cast<std::uint32_t>(std::max(low_x, 0.0f)) / kRtEmitterTile;
            reach.y0 = static_cast<std::uint32_t>(std::max(low_y, 0.0f)) / kRtEmitterTile;
            reach.x1 = std::min(static_cast<std::uint32_t>(std::min(high_x, static_cast<float>(width - 1u))) / kRtEmitterTile, across_ - 1u);
            reach.y1 = std::min(static_cast<std::uint32_t>(std::min(high_y, static_cast<float>(height - 1u))) / kRtEmitterTile, down_ - 1u);
        }
        for (std::uint32_t y = reach.y0; y <= reach.y1 && reach.x0 <= reach.x1; ++y) {
            for (std::uint32_t x = reach.x0; x <= reach.x1; ++x) {
                ++tiles_[(std::size_t{y} * across_ + x) * 2u + 1u];
            }
        }
    }
    std::uint32_t total = 0u;
    for (std::size_t t = 0; t < tile_count; ++t) {
        tiles_[t * 2u] = total;
        total += tiles_[t * 2u + 1u];
        tiles_[t * 2u + 1u] = 0u;
    }
    entries_.assign(std::max<std::uint32_t>(total, 1u), 0u);
    for (std::size_t n = 0; n < emitters_.size(); ++n) {
        const Reach& reach = reaches[n];
        for (std::uint32_t y = reach.y0; y <= reach.y1 && reach.x0 <= reach.x1; ++y) {
            for (std::uint32_t x = reach.x0; x <= reach.x1; ++x) {
                const std::size_t t = std::size_t{y} * across_ + x;
                entries_[tiles_[t * 2u] + tiles_[t * 2u + 1u]++] = static_cast<std::uint32_t>(n);
            }
        }
    }
    // Past eight lights a tile's list starts with its four strongest (rt_lights.hlsl tries them for certain): each
    // light's luminance by its falloff at the tile's middle ray, as far from the eye as the light is.
    for (std::size_t t = 0; t < tile_count; ++t) {
        const std::uint32_t first = tiles_[t * 2u], count = tiles_[t * 2u + 1u];
        if (count <= 8u) {
            continue;
        }
        const float slope_x = (static_cast<float>(t % across_) * kRtEmitterTile + 0.5f * kRtEmitterTile) * ray[0] + ray[1];
        const float slope_y = (static_cast<float>(t / across_) * kRtEmitterTile + 0.5f * kRtEmitterTile) * ray[2] + ray[3];
        const auto strength = [&](std::uint32_t entry) {
            const RtEmitter& e = emitters_[entry];
            const float depth = std::max(-e.centre[2], 1.0f);
            const float dx = e.centre[0] - slope_x * depth, dy = e.centre[1] - slope_y * depth;
            const float far2 = dx * dx + dy * dy, r2 = e.radius * e.radius;
            const float luminance = 0.2126f * e.colour[0] + 0.7152f * e.colour[1] + 0.0722f * e.colour[2];
            return far2 > e.reach * e.reach ? 0.0f : luminance * r2 / (far2 + r2);
        };
        std::partial_sort(entries_.begin() + first, entries_.begin() + first + 4u, entries_.begin() + first + count,
                          [&](std::uint32_t a, std::uint32_t b) { return strength(a) > strength(b); });
    }
}

void RtEmitterList::link(bool history) {
    remap_.clear();
    places_before_.assign(std::max<std::size_t>(emitters_.size(), 1u) * 4u, 0.0f);
    if (history) {
        std::unordered_map<std::uint32_t, std::uint32_t> now;
        now.reserve(emitters_.size());
        for (std::size_t n = 0; n < emitters_.size(); ++n) {
            now.try_emplace(emitters_[n].id, static_cast<std::uint32_t>(n));
        }
        std::unordered_map<std::uint32_t, std::uint32_t> was;
        was.reserve(before_.size());
        remap_.resize(before_.size());
        for (std::size_t n = 0; n < before_.size(); ++n) {
            const auto found = now.find(before_[n].id);
            remap_[n] = found != now.end() ? found->second : 0xFFFFFFFFu;
            was.try_emplace(before_[n].id, static_cast<std::uint32_t>(n));
        }
        for (std::size_t n = 0; n < emitters_.size(); ++n) {
            const auto found = was.find(emitters_[n].id);
            if (found == was.end()) {
                continue;
            }
            const RtEmitter& then = before_[found->second];
            float* place = &places_before_[n * 4u];
            place[0] = then.centre[0];
            place[1] = then.centre[1];
            place[2] = then.centre[2];
            place[3] = then.reach;
        }
    }
    before_ = emitters_;
}

}  // namespace galaxy::render::core
