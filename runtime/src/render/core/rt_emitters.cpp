// SPDX-License-Identifier: GPL-3.0-only
#include "render/core/rt_emitters.h"

#include <algorithm>
#include <cmath>
#include <cstring>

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

// A unit way on the octahedral map, 14 bits a coordinate from bit 4 (rt_common.hlsli emitter_light reads it back).
std::uint32_t octahedral_way(const float way[3]) noexcept {
    const float sum = std::fabs(way[0]) + std::fabs(way[1]) + std::fabs(way[2]);
    float x = sum > 0.0f ? way[0] / sum : 0.0f, y = sum > 0.0f ? way[1] / sum : 0.0f;
    if (way[2] < 0.0f) {
        const float fx = (1.0f - std::fabs(y)) * (x >= 0.0f ? 1.0f : -1.0f);
        const float fy = (1.0f - std::fabs(x)) * (y >= 0.0f ? 1.0f : -1.0f);
        x = fx;
        y = fy;
    }
    const auto bits = [](float v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v * 0.5f + 0.5f, 0.0f, 1.0f) * 16383.0f)); };
    return bits(x) << 4u | bits(y) << 18u;
}

}  // namespace

float rt_stage_exposure(float ambient, float key, float low, float high) noexcept {
    const float lit = std::isfinite(ambient + key) ? std::clamp((ambient + key) / 1.2f, 0.0f, 1.0f) : 0.5f;
    low = std::isfinite(low) ? std::max(low, 1.0f) : 40.0f;
    high = std::isfinite(high) ? std::max(high, low) : std::max(150.0f, low);
    return low + (high - low) * lit;
}

namespace {
constexpr float kLumaRgb[3] = {0.2126f, 0.7152f, 0.0722f};

void to_unit_luma(float c[3]) noexcept {
    const float luma = kLumaRgb[0] * c[0] + kLumaRgb[1] * c[1] + kLumaRgb[2] * c[2];
    for (unsigned i = 0; i < 3u; ++i) {
        c[i] = luma > 1e-6f ? c[i] / luma : 1.0f;
    }
}
}  // namespace

void rt_sun_through_air(float rise, float out[3]) noexcept {
    // Rayleigh's optical depth of the whole air at sea level at the primaries' wavelengths (610, 550, 465 nm:
    // 0.008735 x lambda^-4.08, lambda in micrometres), by the air mass past the zenith's (Kasten and Young 1989).
    constexpr float kDepth[3] = {0.0657f, 0.1003f, 0.198f};
    rise = std::isfinite(rise) ? std::clamp(rise, 0.0f, 1.0f) : 1.0f;
    const float degrees = std::asin(rise) * 57.29578f;
    const float mass = 1.0f / (rise + 0.50572f * std::pow(degrees + 6.07995f, -1.6364f));
    for (unsigned c = 0; c < 3u; ++c) {
        out[c] = std::exp(-kDepth[c] * std::max(mass - 1.0f, 0.0f));
    }
    to_unit_luma(out);
}

bool rt_sun_seen(bool object_sun, bool painted, bool sky_shows, const float sun[3], const float sky[3]) noexcept {
    constexpr float kSeenCos = 0.94f;  // cos 20 degrees
    if (!object_sun) {
        return painted;
    }
    const float sky_size = std::sqrt(sky[0] * sky[0] + sky[1] * sky[1] + sky[2] * sky[2]);
    if (!sky_shows || !(sky_size > 1e-6f) || !std::isfinite(sky_size)) {
        return false;
    }
    const float along = (sun[0] * sky[0] + sun[1] * sky[1] + sun[2] * sky[2]) / sky_size;
    return along >= kSeenCos;
}

void rt_sun_lift(float sun[3], const float up[3], bool visible, float unseen_floor) noexcept {
    // A sun no one sees under 18 degrees lifted to 22 (a key light's way laid flat over the ground the game lights
    // square); a sun the player sees stays at its own height, no lower than 4 degrees (its shadows long, never endless).
    // Lifted to the key light's height, Buoy Base's low sun cast short stubs from 35 degrees, off the sun on its
    // horizon (the owner, 12-09).
    constexpr float kLowest = 0.309f, kLifted = 0.375f, kVisibleLowest = 0.0698f;  // sin 18, 22, 4 degrees
    constexpr float kFloorMost = 0.866f;  // sin 60 degrees: a key overhead lifts no sun past it
    const float key_rise = std::isfinite(unseen_floor) ? std::clamp(unseen_floor, 0.0f, kFloorMost) : 0.0f;
    const float rise = sun[0] * up[0] + sun[1] * up[1] + sun[2] * up[2];
    if (!std::isfinite(rise)) {
        return;
    }
    const float lifted = visible ? std::max(rise, kVisibleLowest) : std::max(rise < kLowest ? kLifted : rise, key_rise);
    if (!(lifted > rise)) {
        return;
    }
    const float flat[3] = {sun[0] - up[0] * rise, sun[1] - up[1] * rise, sun[2] - up[2] * rise};
    const float flat_size = std::sqrt(flat[0] * flat[0] + flat[1] * flat[1] + flat[2] * flat[2]);
    if (!(flat_size > 1e-4f)) {
        return;
    }
    const float across = std::sqrt(1.0f - lifted * lifted);
    for (unsigned c = 0; c < 3u; ++c) {
        sun[c] = flat[c] / flat_size * across + up[c] * lifted;
    }
}

float rt_seen_sun_level(float rise, float key_rise) noexcept {
    constexpr float kLowest = 0.1f, kMost = 3.0f;
    if (!std::isfinite(rise) || !std::isfinite(key_rise) || !(key_rise > 0.0f)) {
        return 1.0f;
    }
    return std::clamp(std::min(key_rise, 1.0f) / std::max(rise, kLowest), 1.0f, kMost);
}

void rt_sky_hue(const float dome[3], float most, float ratio, float out[3]) noexcept {
    const float red = std::isfinite(dome[0]) ? std::max(dome[0], 0.0f) : 0.0f;
    const float blue = std::isfinite(dome[2]) ? std::max(dome[2], 0.0f) : 0.0f;
    if (!(red > 1e-6f && blue > 1e-6f)) {
        out[0] = out[1] = out[2] = 1.0f;
        return;
    }
    // On a power of the wavelength through red's and blue's, green lies 0.381 of the way from red to blue in log space.
    float hue[3] = {red, std::pow(red, 0.619f) * std::pow(blue, 0.381f), blue};
    to_unit_luma(hue);
    const float high = std::max(hue[0], std::max(hue[1], hue[2]));
    const float low = std::min(hue[0], std::min(hue[1], hue[2]));
    // The share s of the saturation where (1 + (high - 1) s) / (1 + (low - 1) s) is the ratio.
    const float span = (high - 1.0f) - ratio * (low - 1.0f);
    const float share = span > 1e-6f ? std::min(most, (ratio - 1.0f) / span) : most;
    for (unsigned c = 0; c < 3u; ++c) {
        out[c] = 1.0f + (hue[c] - 1.0f) * std::clamp(share, 0.0f, 1.0f);
    }
    to_unit_luma(out);
}

std::vector<float> rt_chain_lengths(const float* at, const float* radius, std::size_t count) {
    std::vector<float> out(count, 0.0f);
    if (count == 0u || at == nullptr || radius == nullptr) {
        return out;
    }
    if (count == 1u) {
        out[0] = 2.0f * radius[0];
        return out;
    }
    double mean[3]{};
    double radii = 0.0;
    for (std::size_t n = 0; n < count; ++n) {
        for (unsigned c = 0; c < 3u; ++c) {
            mean[c] += at[n * 3u + c] / static_cast<double>(count);
        }
        radii += radius[n];
    }
    const auto distance = [&](std::size_t a, const double* b) {
        const double dx = at[a * 3u] - b[0], dy = at[a * 3u + 1u] - b[1], dz = at[a * 3u + 2u] - b[2];
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };
    std::size_t first = 0u;
    for (std::size_t n = 1; n < count; ++n) {
        first = distance(n, mean) > distance(first, mean) ? n : first;
    }
    std::vector<bool> walked(count, false);
    walked[first] = true;
    std::size_t here = first;
    double length = radius[first];
    for (std::size_t step = 1; step < count; ++step) {
        const double from[3] = {at[here * 3u], at[here * 3u + 1u], at[here * 3u + 2u]};
        std::size_t next = count;
        for (std::size_t n = 0; n < count; ++n) {
            if (!walked[n] && (next == count || distance(n, from) < distance(next, from))) {
                next = n;
            }
        }
        walked[next] = true;
        length += distance(next, from);
        here = next;
    }
    length += radius[here];
    if (!(radii > 0.0) || !std::isfinite(length)) {
        return out;
    }
    for (std::size_t n = 0; n < count; ++n) {
        out[n] = static_cast<float>(length * radius[n] / radii);
    }
    return out;
}

void RtEmitterList::begin() noexcept {
    emitters_.clear();
    macro_.clear();
    ids_.clear();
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
    if (lamp.kind == kRtEmitterBeam) {
        // A beam: its share in the beam, its reach as given, its way in the eye's space.
        float way[3];
        for (unsigned r = 0; r < 3u; ++r) {
            way[r] = eye[r * 4u] * lamp.direction[0] + eye[r * 4u + 1u] * lamp.direction[1] + eye[r * 4u + 2u] * lamp.direction[2];
        }
        const float size = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
        if (!(size > 1e-6f) || !(lamp.candela > 0.0f) || !(lamp.reach > 0.0f) || !std::isfinite(size + lamp.direction[0] + lamp.direction[1] + lamp.direction[2])) {
            return false;
        }
        for (float& w : way) {
            w /= size;
        }
        RtEmitter& e = emitters_.emplace_back();
        float linear[3];
        linear_colour(lamp.colour, linear);
        for (unsigned r = 0; r < 3u; ++r) {
            e.centre[r] = eye[r * 4u] * lamp.position[0] + eye[r * 4u + 1u] * lamp.position[1] + eye[r * 4u + 2u] * lamp.position[2] + eye[r * 4u + 3u];
            e.colour[r] = linear[r] * lamp.candela;
        }
        e.radius = std::clamp(lamp.radius, 5.0f, 2000.0f);
        e.reach = std::min(lamp.reach, 20000.0f);
        e.shape = kRtShapeBeam | octahedral_way(way);
        e.id = emitter_id(lamp.id);
        const float spread = std::isfinite(lamp.spread) ? std::clamp(lamp.spread, 0.0f, kRtBeamMostSpread) : 0.0f;
        e.kind = kRtEmitterBeam | static_cast<std::uint32_t>(std::lround(spread * kRtBeamSpreadUnit)) << 16u;
        // A cone's candela within a lamp's most, its colour as it is (a colour over 1 keeps its hue and its share).
        if (spread > 0.0f && lamp.candela > kRtLampMostCandela) {
            for (float& c : e.colour) {
                c *= kRtLampMostCandela / lamp.candela;
            }
        }
        e.slot = lamp.slot;
        macro_.push_back(false);
        ids_.push_back(lamp.id);
        return true;
    }
    // Its intensity: the caller's, or from the game's own falloff: its light is half at `reach`, and the game means a
    // surface there well lit (a quarter of a bright day's exposure: 37.5 lux at that distance).
    const float half_metres = lamp.reach / kRtUnitsPerMetre;
    const float candela = std::min(lamp.candela > 0.0f ? lamp.candela : 37.5f * half_metres * half_metres,
                                   lamp.macro ? kRtMacroMostCandela : kRtLampMostCandela);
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
    e.radius = lamp.radius > 0.0f ? std::clamp(lamp.radius, 5.0f, lamp.macro ? kRtMacroMostRadius : kRtLampMostRadius) : 25.0f;
    e.id = emitter_id(lamp.id);
    e.kind = lamp.kind;
    e.slot = lamp.slot;
    e.shape = lamp.own_body ? kRtShapeOwnBody : 0u;
    if (lamp.kind == kRtEmitterSpot) {
        // A spot: a lamp's light and falloff about its way (eye space), within its cones.
        float way[3];
        for (unsigned r = 0; r < 3u; ++r) {
            way[r] = eye[r * 4u] * lamp.direction[0] + eye[r * 4u + 1u] * lamp.direction[1] + eye[r * 4u + 2u] * lamp.direction[2];
        }
        const float size = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
        const float outer = std::isfinite(lamp.outer_degrees) ? std::clamp(lamp.outer_degrees, kRtSpotAngleStep, 90.0f) : 0.0f;
        const float inner = std::isfinite(lamp.inner_degrees) ? std::clamp(lamp.inner_degrees, 0.0f, outer) : 0.0f;
        if (!(size > 1e-6f) || !std::isfinite(size) || !(outer > 0.0f)) {
            emitters_.pop_back();
            return false;
        }
        for (float& w : way) {
            w /= size;
        }
        const auto step = [](float degrees) { return static_cast<std::uint32_t>(std::clamp(std::lround(degrees / kRtSpotAngleStep), 0L, 255L)); };
        e.shape = kRtShapeBeam | octahedral_way(way);
        e.kind = kRtEmitterSpot | step(inner) << 16u | std::max(step(outer), 1u) << 24u;
    }
    macro_.push_back(lamp.macro);
    ids_.push_back(lamp.id);
    return true;
}

void RtEmitterList::finish(float exposure_lux) noexcept {
    const float exposure = std::isfinite(exposure_lux) ? std::max(exposure_lux, 1.0f) : 150.0f;
    for (std::size_t n = 0; n < emitters_.size(); ++n) {
        RtEmitter& e = emitters_[n];
        if ((e.kind & 0xFFFFu) == kRtEmitterBeam) {
            // A cone: emitter_light gives colour x (r / R)^2 at a radius R along it, R = r + spread x d, so far along
            // (R near spread x d) its light is I / d^2 over the exposure when the colour is I spread^2 / r^2 (metres)
            // over it. A beam as wide as its disc: a share and a reach already.
            const float spread = static_cast<float>(e.kind >> 16u) / kRtBeamSpreadUnit;
            if (spread > 0.0f) {
                const float metres = e.radius / kRtUnitsPerMetre;
                const float at_source = spread * spread / (exposure * metres * metres);
                for (float& c : e.colour) {
                    c *= at_source;
                }
            }
            continue;
        }
        const bool macro = n < macro_.size() && macro_[n];
        const float metres = e.radius / kRtUnitsPerMetre;
        const float candela = std::max({e.colour[0], e.colour[1], e.colour[2], 0.0f});
        // emitter_light adds colour x r^2 / (d^2 + r^2): the colour is what it gives at d = 0, I / r^2 (in metres), over
        // the exposure, so far off it is I / d^2 over the exposure.
        const float at_source = 1.0f / (exposure * metres * metres);
        for (float& c : e.colour) {
            c *= at_source;
        }
        // Where it adds under a fiftieth of a lit surface: I / d^2 = 0.02 E.
        e.reach = std::clamp(kRtUnitsPerMetre * std::sqrt(candela / (0.02f * exposure)), e.radius * 2.0f,
                             macro ? kRtMacroMostReach : kRtLampMostReach);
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
    if (history && ids_before_.size() == before_.size() && ids_.size() == emitters_.size()) {
        std::unordered_map<std::uint64_t, std::uint32_t> now;
        now.reserve(emitters_.size());
        for (std::size_t n = 0; n < emitters_.size(); ++n) {
            now.try_emplace(ids_[n], static_cast<std::uint32_t>(n));
        }
        std::unordered_map<std::uint64_t, std::uint32_t> was;
        was.reserve(before_.size());
        remap_.resize(before_.size());
        for (std::size_t n = 0; n < before_.size(); ++n) {
            const auto found = now.find(ids_before_[n]);
            remap_[n] = found != now.end() ? found->second : 0xFFFFFFFFu;
            was.try_emplace(ids_before_[n], static_cast<std::uint32_t>(n));
        }
        for (std::size_t n = 0; n < emitters_.size(); ++n) {
            const auto found = was.find(ids_[n]);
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
    ids_before_ = ids_;
}

void RtEmitterList::grid(const float up_in[3]) {
    // The axes in the eye's space: the player's up the middle one, the eye's right flattened against it the first.
    float up[3] = {up_in[0], up_in[1], up_in[2]};
    const float up_size = std::sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
    if (!(up_size > 1e-6f) || !std::isfinite(up_size)) {
        up[0] = 0.0f;
        up[1] = 1.0f;
        up[2] = 0.0f;
    } else {
        for (float& v : up) {
            v /= up_size;
        }
    }
    float right[3] = {1.0f, 0.0f, 0.0f};
    const auto flatten = [&] {
        const float along = right[0] * up[0] + right[1] * up[1] + right[2] * up[2];
        for (unsigned c = 0; c < 3u; ++c) {
            right[c] -= up[c] * along;
        }
        return std::sqrt(right[0] * right[0] + right[1] * right[1] + right[2] * right[2]);
    };
    float size = flatten();
    if (size < 0.1f) {
        right[0] = 0.0f;
        right[2] = 1.0f;
        size = flatten();
    }
    for (float& v : right) {
        v /= std::max(size, 1e-6f);
    }
    const float depth[3] = {right[1] * up[2] - right[2] * up[1], right[2] * up[0] - right[0] * up[2], right[0] * up[1] - right[1] * up[0]};
    const float* const axes[3] = {right, up, depth};
    const int counts[3] = {static_cast<int>(kRtGridAcross), static_cast<int>(kRtGridUp), static_cast<int>(kRtGridAcross)};
    for (unsigned a = 0; a < 3u; ++a) {
        for (unsigned c = 0; c < 3u; ++c) {
            grid_axis_[a][c] = axes[a][c] / kRtGridCell;
        }
        grid_axis_[a][3] = 0.5f * static_cast<float>(counts[a]);  // the eye in the middle
    }
    // Each emitter's cells, as ranges along the three axes.
    struct Range {
        int low[3], high[3];
    };
    const std::size_t count = std::min<std::size_t>(emitters_.size(), 0xFFFFu);
    std::vector<Range> ranges(count);
    std::vector<std::size_t> cells_of(count, 0u);
    for (std::size_t e = 0; e < count; ++e) {
        const RtEmitter& emitter = emitters_[e];
        Range& r = ranges[e];
        const float reach = std::max(emitter.reach, emitter.radius) / kRtGridCell;
        std::size_t cells = 1u;
        for (unsigned a = 0; a < 3u; ++a) {
            const float centre = emitter.centre[0] * grid_axis_[a][0] + emitter.centre[1] * grid_axis_[a][1] +
                                 emitter.centre[2] * grid_axis_[a][2] + grid_axis_[a][3];
            if (!std::isfinite(centre) || !std::isfinite(reach)) {
                cells = 0u;
                r.low[a] = 1;
                r.high[a] = 0;
                continue;
            }
            r.low[a] = static_cast<int>(std::max(std::floor(centre - reach), 0.0f));
            r.high[a] = static_cast<int>(std::min(std::floor(centre + reach), static_cast<float>(counts[a] - 1)));
            cells = r.low[a] > r.high[a] ? 0u : cells * static_cast<std::size_t>(r.high[a] - r.low[a] + 1);
        }
        if (cells == 0u) {
            r.low[0] = 1;
            r.high[0] = 0;
        }
        cells_of[e] = cells;
    }
    // Held to kRtGridMostEntries: the lamps and glows strongest first, to seven eighths of it where particles share it;
    // then the particles one in keep_every (each standing for keep_every) in what is left. Unheld, 512 lamps of a
    // landmark's reach (every cell each) listed eight million entries a frame, 32 MB uploaded (C6).
    // A particle's number among the particles (one in keep_every by it: by its place in the list, a list whose
    // particles sat at odd places kept none at keep_every 2).
    std::vector<std::uint8_t> listed(count, 1u);
    std::vector<std::uint32_t> ordinal(count, 0u);
    std::size_t lasting = 0u, particles = 0u;
    std::uint32_t particle_count = 0u;
    for (std::size_t e = 0; e < count; ++e) {
        (emitters_[e].kind == 2u ? particles : lasting) += cells_of[e];
        ordinal[e] = emitters_[e].kind == 2u ? particle_count++ : 0u;
    }
    const std::size_t lasting_most = particles != 0u ? kRtGridMostEntries - kRtGridMostEntries / 8u : kRtGridMostEntries;
    if (lasting > lasting_most) {
        std::vector<std::uint32_t> order;
        std::vector<float> strength(count, 0.0f);
        for (std::size_t e = 0; e < count; ++e) {
            if (emitters_[e].kind != 2u && cells_of[e] != 0u) {
                const RtEmitter& emitter = emitters_[e];
                strength[e] = std::max({emitter.colour[0], emitter.colour[1], emitter.colour[2], 0.0f}) * emitter.radius * emitter.radius;
                order.push_back(static_cast<std::uint32_t>(e));
            }
        }
        std::stable_sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) { return strength[a] > strength[b]; });
        lasting = 0u;
        for (const std::uint32_t e : order) {
            if (lasting + cells_of[e] > lasting_most) {
                listed[e] = 0u;
            } else {
                lasting += cells_of[e];
            }
        }
    }
    std::uint32_t keep_every = 1u;
    const auto particles_kept = [&] {
        std::size_t sum = 0u;
        for (std::size_t e = 0; e < count; ++e) {
            sum += emitters_[e].kind == 2u && ordinal[e] % keep_every == 0u ? cells_of[e] : 0u;
        }
        return sum;
    };
    while (particles != 0u && lasting + particles_kept() > kRtGridMostEntries && keep_every < 0x8000u) {
        keep_every *= 2u;
    }
    if (particles != 0u && lasting + particles_kept() > kRtGridMostEntries) {
        for (std::size_t e = 0; e < count; ++e) {
            listed[e] = emitters_[e].kind == 2u ? 0u : listed[e];
        }
    }
    const auto kept = [&](std::size_t e) { return listed[e] != 0u && (emitters_[e].kind != 2u || ordinal[e] % keep_every == 0u); };
    const auto each_cell = [&](const Range& r, auto&& with) {
        for (int z = r.low[2]; z <= r.high[2]; ++z) {
            for (int y = r.low[1]; y <= r.high[1]; ++y) {
                for (int x = r.low[0]; x <= r.high[0]; ++x) {
                    with((static_cast<std::uint32_t>(z) * kRtGridUp + static_cast<std::uint32_t>(y)) * kRtGridAcross + static_cast<std::uint32_t>(x));
                }
            }
        }
    };
    // Count, then place (a counting sort by cell).
    grid_words_.assign(std::size_t{kRtGridCells} * 2u, 0u);
    for (std::size_t e = 0; e < count; ++e) {
        if (kept(e)) {
            each_cell(ranges[e], [&](std::uint32_t cell) { ++grid_words_[cell * 2u + 1u]; });
        }
    }
    std::uint32_t first = 0u;
    for (std::uint32_t cell = 0; cell < kRtGridCells; ++cell) {
        grid_words_[cell * 2u] = first;
        first += grid_words_[cell * 2u + 1u];
        grid_words_[cell * 2u + 1u] = 0u;
    }
    grid_words_.resize(grid_words_.size() + std::max<std::size_t>(first, 1u), 0u);
    std::uint32_t* const entry = grid_words_.data() + std::size_t{kRtGridCells} * 2u;
    for (std::size_t e = 0; e < count; ++e) {
        if (!kept(e)) {
            continue;
        }
        const std::uint32_t stands_for = emitters_[e].kind == 2u ? keep_every : 1u;
        each_cell(ranges[e], [&](std::uint32_t cell) {
            entry[grid_words_[cell * 2u] + grid_words_[cell * 2u + 1u]++] = static_cast<std::uint32_t>(e) | stands_for << 16u;
        });
    }
    grid_entries_ = first;
}

std::uint32_t RtEmitterList::grid_cell_most() const noexcept {
    std::uint32_t most = 0u;
    for (std::size_t cell = 0; cell < kRtGridCells && cell * 2u + 1u < grid_words_.size(); ++cell) {
        most = std::max(most, grid_words_[cell * 2u + 1u]);
    }
    return most;
}

std::uint32_t RtEmitterList::grid_cells_over(std::uint32_t most) const noexcept {
    std::uint32_t over = 0u;
    for (std::size_t cell = 0; cell < kRtGridCells && cell * 2u + 1u < grid_words_.size(); ++cell) {
        over += grid_words_[cell * 2u + 1u] > most ? 1u : 0u;
    }
    return over;
}

}  // namespace galaxy::render::core
