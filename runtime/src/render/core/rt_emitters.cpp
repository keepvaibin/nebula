// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "render/core/rt_emitters.h"
#include "render/core/rt_record.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>

#if defined(__AVX2__) || defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
#include <immintrin.h>
#elif defined(__ARM_NEON) && defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace galaxy::render::core {

namespace {

// Every bit of `v` into every bit of the result (splitmix64's finish): names that differ in a bit or two stay apart when folded.
std::uint64_t mixed(std::uint64_t v) noexcept {
    v = (v ^ (v >> 30u)) * 0xBF58476D1CE4E5B9ull;
    v = (v ^ (v >> 27u)) * 0x94D049BB133111EBull;
    return v ^ (v >> 31u);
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

namespace {
constexpr float kLumaRgb[3] = {0.2126f, 0.7152f, 0.0722f};

void to_unit_luma(float c[3]) noexcept {
    const float luma = kLumaRgb[0] * c[0] + kLumaRgb[1] * c[1] + kLumaRgb[2] * c[2];
    for (unsigned i = 0; i < 3u; ++i) {
        c[i] = luma > 1e-6f ? c[i] / luma : 1.0f;
    }
}
}  // namespace

std::uint64_t rt_lamp_id(std::uint32_t slot, std::uint32_t generation, std::uint32_t mesh, std::uint32_t part) noexcept {
    return mixed(mixed(std::uint64_t{generation} << 32u | slot) ^ (std::uint64_t{part + 1u} << 32u | mesh));
}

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

float rt_player_shadow(float rise) noexcept {
    constexpr float kWhole = 0.0349f, kNone = 0.2079f;  // sin 2, sin 12 degrees
    if (!std::isfinite(rise)) {
        return 0.0f;
    }
    const float t = std::clamp((rise - kWhole) / (kNone - kWhole), 0.0f, 1.0f);
    return kRtPlayerShadow * (1.0f - t * t * (3.0f - 2.0f * t));
}

void rt_sun_lift(float sun[3], const float up[3], bool visible) noexcept {
    // A sun no one sees under 18 degrees lifted to 22 (a key light's way laid flat over the ground the game lights
    // square); a sun the player sees stays at its own height, no lower than 4 degrees (its shadows long, never endless).
    // Lifted to the key light's height, Buoy Base's low sun cast short stubs from 35 degrees, off the sun on its
    // horizon (the owner, 12-09).
    constexpr float kLowest = 0.309f, kLifted = 0.375f, kVisibleLowest = 0.0698f;  // sin 18, 22, 4 degrees
    const float rise = sun[0] * up[0] + sun[1] * up[1] + sun[2] * up[2];
    if (!std::isfinite(rise)) {
        return;
    }
    const float lifted = visible ? std::max(rise, kVisibleLowest) : (rise < kLowest ? kLifted : rise);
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

void rt_body_tint(float red, float green, float blue, float out[3]) noexcept {
    constexpr float kRatio = 2.0f;
    float hue[3] = {red, green, blue};
    float luminance = 0.0f;
    for (unsigned c = 0; c < 3u; ++c) {
        hue[c] = std::isfinite(hue[c]) ? std::max(hue[c], 0.0f) : -1.0f;
    }
    luminance = 0.2126f * hue[0] + 0.7152f * hue[1] + 0.0722f * hue[2];
    if (hue[0] < 0.0f || hue[1] < 0.0f || hue[2] < 0.0f || !(luminance > 1e-6f) || !std::isfinite(luminance)) {
        out[0] = out[1] = out[2] = 1.0f;
        return;
    }
    to_unit_luma(hue);
    const float high = std::max(hue[0], std::max(hue[1], hue[2]));
    const float low = std::min(hue[0], std::min(hue[1], hue[2]));
    const float span = (high - 1.0f) - kRatio * (low - 1.0f);
    const float share = span > 1e-6f ? std::min(1.0f, (kRatio - 1.0f) / span) : 1.0f;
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
    segments_.clear();
    strands_ = 0u;
    macro_.clear();
    whole_.clear();
    ids_.clear();
    laid_.clear();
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
        rt_linear_hue(lamp.colour, linear);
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
        whole_.push_back(0.0f);
        ids_.push_back(lamp.id);
        return true;
    }
    // Its intensity: the caller's, or from the game's own falloff: its light is half at `reach`, and the game means a
    // surface there well lit (37.5 lux at that distance, at the colour's full value: a dim colour is a weak lamp).
    const float half_metres = lamp.reach / kRtUnitsPerMetre;
    const float value = rt_srgb_linear(std::max({lamp.colour[0], lamp.colour[1], lamp.colour[2]}));
    const float candela = std::min(lamp.candela > 0.0f ? lamp.candela : 37.5f * half_metres * half_metres * value,
                                   lamp.macro || lamp.whole > 0.0f || lamp.kind == kRtEmitterStrand ? kRtMacroMostCandela : kRtLampMostCandela);
    if (!(candela > 0.0f)) {
        return false;
    }
    RtEmitter& e = emitters_.emplace_back();
    float linear[3];
    rt_linear_hue(lamp.colour, linear);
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
    if (lamp.kind == 1u && lamp.disc) {
        // A flat part: its way in the eye's space.
        float way[3];
        for (unsigned r = 0; r < 3u; ++r) {
            way[r] = eye[r * 4u] * lamp.direction[0] + eye[r * 4u + 1u] * lamp.direction[1] + eye[r * 4u + 2u] * lamp.direction[2];
        }
        e.shape = kRtShapeDisc | (lamp.both_sides ? kRtShapeDiscBoth : 0u) | octahedral_way(way);
    } else if (lamp.kind == kRtEmitterStrand) {
        // A glowing line: its segments in the eye's space.
        const std::size_t count = lamp.strand != nullptr ? lamp.strand->size() : 0u, first = segments_.size();
        const float bound = std::ceil(std::max(lamp.bound, 0.0f) / kRtStrandBoundStep);
        if (count == 0u || count >= 0x2000u || first + rt_joined_count(count) > 0x10000u || !(bound < 65536.0f)) {
            emitters_.pop_back();
            return false;
        }
        for (const RtSegment& segment : *lamp.strand) {
            RtSegment& s = segments_.emplace_back(segment);
            for (unsigned r = 0; r < 3u; ++r) {
                s.middle[r] = eye[r * 4u] * segment.middle[0] + eye[r * 4u + 1u] * segment.middle[1] + eye[r * 4u + 2u] * segment.middle[2] + eye[r * 4u + 3u];
                s.way[r] = eye[r * 4u] * segment.way[0] + eye[r * 4u + 1u] * segment.way[1] + eye[r * 4u + 2u] * segment.way[2];
            }
        }
        rt_join_segments(segments_, first);
        e.kind = kRtEmitterStrand | static_cast<std::uint32_t>(count) << 16u | (lamp.bare ? kRtStrandBare : 0u) | (lamp.flame ? kRtStrandFlame : 0u);
        e.shape = static_cast<std::uint32_t>(first) | static_cast<std::uint32_t>(bound) << 16u;
        laid_.push_back(lamp.strand);
    }
    macro_.push_back(lamp.macro);
    whole_.push_back(lamp.whole > 0.0f ? lamp.whole / candela : 0.0f);
    ids_.push_back(lamp.id);
    return true;
}

void RtEmitterList::finish(float white_nits) noexcept {
    // pi W: the illuminance at which a white face shows white.
    const float white_lux = 3.14159265f * (std::isfinite(white_nits) ? std::max(white_nits, 1.0f) : 100.0f);
    for (std::size_t n = 0; n < emitters_.size(); ++n) {
        RtEmitter& e = emitters_[n];
        if ((e.kind & 0xFFFFu) == kRtEmitterBeam) {
            // A cone: emitter_light gives colour x (r / R)^2 at a radius R along it, R = r + spread x d, so far along
            // (R near spread x d) its light is I / d^2 over pi W when the colour is I spread^2 / r^2 (metres)
            // over it. A beam as wide as its disc: a share and a reach already.
            const float spread = static_cast<float>(e.kind >> 16u) / kRtBeamSpreadUnit;
            if (spread > 0.0f) {
                const float metres = e.radius / kRtUnitsPerMetre;
                const float at_source = spread * spread / (white_lux * metres * metres);
                for (float& c : e.colour) {
                    c *= at_source;
                }
            }
            continue;
        }
        const bool macro = n < macro_.size() && macro_[n];
        const float metres = e.radius / kRtUnitsPerMetre;
        const float candela = std::max(kLumaRgb[0] * e.colour[0] + kLumaRgb[1] * e.colour[1] + kLumaRgb[2] * e.colour[2], 0.0f);
        // emitter_light adds colour x r^2 / (d^2 + r^2): the colour is what it gives at d = 0, I / r^2 (in metres), over
        // pi W, so far off it is I / d^2 over pi W.
        const float at_source = 1.0f / (white_lux * metres * metres);
        for (float& c : e.colour) {
            c *= at_source;
        }
        // Where it adds under a fiftieth of a lit surface: I / d^2 = 0.02 E.
        // A part of a wider light (RtLamp::whole) where the whole adds that little: a hundred metres from a town each of its
        // windows is far under it, and all of them light the square.
        const float parts = n < whole_.size() ? whole_[n] : 0.0f;
        e.reach = std::clamp(kRtUnitsPerMetre * std::sqrt(candela * std::max(parts, 1.0f) / (0.02f * white_lux)), e.radius * 2.0f,
                             macro || parts > 0.0f ? kRtMacroMostReach : kRtLampMostReach);
        // A strand lights so far from every point of its line: from its middle, its bound further.
        if ((e.kind & 0xFFFFu) == kRtEmitterStrand) {
            e.reach += static_cast<float>(e.shape >> 16u) * kRtStrandBoundStep;
        }
    }
    // The strands first, in their order (rt_glue.cpp adds them so already).
    strands_ = 0u;
    for (std::size_t n = 0; n < emitters_.size(); ++n) {
        if ((emitters_[n].kind & 0xFFFFu) != kRtEmitterStrand) {
            continue;
        }
        if (n != strands_) {
            const auto forward = [&](auto& list) {
                if (n < list.size()) {
                    const auto from = list.begin() + static_cast<std::ptrdiff_t>(n);
                    std::rotate(list.begin() + static_cast<std::ptrdiff_t>(strands_), from, from + 1);
                }
            };
            forward(emitters_);
            forward(macro_);
            forward(whole_);
            forward(ids_);
        }
        ++strands_;
    }
}

namespace {

#if defined(_MSC_VER)
#define RT_RESTRICT __restrict
#else
#define RT_RESTRICT __restrict__
#endif

// One row of tiles' four strongest emitters so far, each tile's strongest first (rt_lights.hlsl tries a tile's four
// strongest for certain): four strengths and four emitter numbers a tile, as rows of across_ each.
struct RowBest {
    float* RT_RESTRICT s0;
    float* RT_RESTRICT s1;
    float* RT_RESTRICT s2;
    float* RT_RESTRICT s3;
    std::uint32_t* RT_RESTRICT n0;
    std::uint32_t* RT_RESTRICT n1;
    std::uint32_t* RT_RESTRICT n2;
    std::uint32_t* RT_RESTRICT n3;
};

// An emitter's strength at a tile's middle ray (RtStrengthTerms), its terms worked out once a frame.
RtStrengthTerms strength_terms(const RtEmitter& e) noexcept {
    RtStrengthTerms t{};
    t.cx = e.centre[0];
    t.cy = e.centre[1];
    t.depth = std::max(-e.centre[2], 1.0f);
    t.r2 = e.radius * e.radius;
    t.reach2 = rt_emitter_covers(e) * rt_emitter_covers(e);
    const float luminance = 0.2126f * e.colour[0] + 0.7152f * e.colour[1] + 0.0722f * e.colour[2];
    t.luminance_r2 = luminance * t.r2;
    return t;
}

// Whether strength c of emitter k goes above b of emitter m: stronger, or as strong and earlier in the list (the order
// the tiles' four keep, whatever order the emitters are entered in).
inline bool goes_above(float c, std::uint32_t k, float b, std::uint32_t m) noexcept {
    return c > b || (c == b && k < m);
}

// Emitter `n`'s strength at the middle ray of each tile x0..x1 of a row, entered among the row's four strongest. No
// branch on the data: a tile's four are a sorting network's four levels, eight tiles at once with AVX2, four with SSE2
// or NEON, the last few one at a time. Every lane takes the same IEEE operations in the same order as one tile alone
// (the build fuses no multiply and add), so the strengths are the same bits on every CPU, and the same as the sort's.
// A run of tiles where it cannot go above the fourth is passed over without its division: its strength there,
// luminance r^2 / (d^2 + r^2), is over the fourth b only where luminance r^2 is over b (d^2 + r^2), and that product is
// held a ten-thousandth low (kRankMargin), far past its rounding, so no tile it would enter is passed over. Returns the
// least fourth strongest over x0..x1 after it.
constexpr float kRankMargin = 0.9999f;
// The lanes past a row's last tile its arrays keep spare (slope_x_ and the four strongest): a run of tiles ending
// inside a vector's width is taken as a whole vector, its lanes past the end never above anything.
constexpr std::uint32_t kRowPad = 8u;
float enter_row(const float* RT_RESTRICT slope_x, std::uint32_t x0, std::uint32_t x1, const RtStrengthTerms& t, float dyy,
                std::uint32_t n, const RowBest& best) noexcept {
    float least = 3.4e38f;
    std::uint32_t x = x0;
    const std::uint32_t end = x1 + 1u;
    float* const strengths[4] = {best.s0, best.s1, best.s2, best.s3};
    std::uint32_t* const emitters[4] = {best.n0, best.n1, best.n2, best.n3};
    // In two passes over each 64 runs of tiles: which runs it may go above a fourth in (a bit each, no branch), then
    // those runs only, by their bits. The least fourth is taken before it enters: it can only rise, so that stays under
    // the row's.
#if defined(__AVX2__)
    {
        constexpr std::uint32_t kWide = 8u;
        const __m256 cx = _mm256_set1_ps(t.cx), depth = _mm256_set1_ps(t.depth), row = _mm256_set1_ps(dyy);
        const __m256 r2 = _mm256_set1_ps(t.r2), reach2 = _mm256_set1_ps(t.reach2), lr2 = _mm256_set1_ps(t.luminance_r2);
        const __m256i mine = _mm256_set1_epi32(static_cast<int>(n));
        const __m256 margin = _mm256_set1_ps(kRankMargin);
        __m256 low = _mm256_set1_ps(3.4e38f);
        const std::uint32_t runs = (end - x0 + kWide - 1u) / kWide, last = runs - 1u;
        // The last run's lanes past x1 (the row's arrays have kRowPad lanes spare): never above anything, no fourth.
        const __m256i lane = _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7);
        const __m256 last_valid = _mm256_castsi256_ps(_mm256_cmpgt_epi32(_mm256_set1_epi32(static_cast<int>(end - (x0 + last * kWide))), lane));
        const __m256 none = _mm256_set1_ps(-2.0f), most = _mm256_set1_ps(3.4e38f);
        for (std::uint32_t block = 0; block < runs; block += 64u) {
            const std::uint32_t in_block = std::min(runs - block, 64u);
            std::uint64_t may = 0u;
            for (std::uint32_t r = 0; r < in_block; ++r) {
                const std::uint32_t at = x0 + (block + r) * kWide;
                const __m256 valid = block + r == last ? last_valid : _mm256_castsi256_ps(_mm256_set1_epi32(-1));
                const __m256 dx = _mm256_sub_ps(cx, _mm256_mul_ps(_mm256_loadu_ps(slope_x + at), depth));
                const __m256 denominator = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(dx, dx), row), r2);
                const __m256 fourth = _mm256_loadu_ps(strengths[3] + at);
                low = _mm256_min_ps(low, _mm256_blendv_ps(most, fourth, valid));
                const __m256 may_above = _mm256_cmp_ps(lr2, _mm256_mul_ps(_mm256_mul_ps(fourth, denominator), margin), _CMP_GE_OQ);
                const int above = _mm256_movemask_ps(_mm256_and_ps(may_above, valid));
                may |= static_cast<std::uint64_t>(above != 0) << r;
            }
            while (may != 0u) {
                const std::uint32_t r = static_cast<std::uint32_t>(std::countr_zero(may));
                const std::uint32_t at = x0 + (block + r) * kWide;
                may &= may - 1u;
                const __m256 dx = _mm256_sub_ps(cx, _mm256_mul_ps(_mm256_loadu_ps(slope_x + at), depth));
                const __m256 far2 = _mm256_add_ps(_mm256_mul_ps(dx, dx), row);
                const __m256 past = _mm256_cmp_ps(far2, reach2, _CMP_GT_OQ);
                __m256 c = _mm256_andnot_ps(past, _mm256_div_ps(lr2, _mm256_add_ps(far2, r2)));
                if (block + r == last) {
                    c = _mm256_blendv_ps(none, c, last_valid);
                }
                __m256i k = mine;
                for (unsigned level = 0; level < 4u; ++level) {
                    float* const sp = strengths[level] + at;
                    __m256i* const np = reinterpret_cast<__m256i*>(emitters[level] + at);
                    const __m256 b = _mm256_loadu_ps(sp);
                    const __m256i m = _mm256_loadu_si256(np);
                    const __m256i over_i = _mm256_or_si256(
                        _mm256_castps_si256(_mm256_cmp_ps(c, b, _CMP_GT_OQ)),
                        _mm256_and_si256(_mm256_castps_si256(_mm256_cmp_ps(c, b, _CMP_EQ_OQ)), _mm256_cmpgt_epi32(m, k)));
                    const __m256 over = _mm256_castsi256_ps(over_i);
                    _mm256_storeu_ps(sp, _mm256_blendv_ps(b, c, over));
                    _mm256_storeu_si256(np, _mm256_blendv_epi8(m, k, over_i));
                    c = _mm256_blendv_ps(c, b, over);
                    k = _mm256_blendv_epi8(k, m, over_i);
                }
            }
        }
        x = end;
        alignas(32) float lanes[8];
        _mm256_store_ps(lanes, low);
        for (const float v : lanes) {
            least = std::min(least, v);
        }
    }
#elif defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
    {
        constexpr std::uint32_t kWide = 4u;
        const __m128 cx = _mm_set1_ps(t.cx), depth = _mm_set1_ps(t.depth), row = _mm_set1_ps(dyy);
        const __m128 r2 = _mm_set1_ps(t.r2), reach2 = _mm_set1_ps(t.reach2), lr2 = _mm_set1_ps(t.luminance_r2);
        const __m128i mine = _mm_set1_epi32(static_cast<int>(n));
        const __m128 margin = _mm_set1_ps(kRankMargin);
        const auto pick = [](__m128 when, __m128 yes, __m128 no) { return _mm_or_ps(_mm_and_ps(when, yes), _mm_andnot_ps(when, no)); };
        const auto pick_i = [](__m128i when, __m128i yes, __m128i no) {
            return _mm_or_si128(_mm_and_si128(when, yes), _mm_andnot_si128(when, no));
        };
        __m128 low = _mm_set1_ps(3.4e38f);
        const std::uint32_t runs = (end - x0 + kWide - 1u) / kWide, last = runs - 1u;
        const __m128i lane = _mm_setr_epi32(0, 1, 2, 3);
        const __m128 last_valid = _mm_castsi128_ps(_mm_cmpgt_epi32(_mm_set1_epi32(static_cast<int>(end - (x0 + last * kWide))), lane));
        const __m128 none = _mm_set1_ps(-2.0f), most = _mm_set1_ps(3.4e38f);
        for (std::uint32_t block = 0; block < runs; block += 64u) {
            const std::uint32_t in_block = std::min(runs - block, 64u);
            std::uint64_t may = 0u;
            for (std::uint32_t r = 0; r < in_block; ++r) {
                const std::uint32_t at = x0 + (block + r) * kWide;
                const __m128 valid = block + r == last ? last_valid : _mm_castsi128_ps(_mm_set1_epi32(-1));
                const __m128 dx = _mm_sub_ps(cx, _mm_mul_ps(_mm_loadu_ps(slope_x + at), depth));
                const __m128 denominator = _mm_add_ps(_mm_add_ps(_mm_mul_ps(dx, dx), row), r2);
                const __m128 fourth = _mm_loadu_ps(strengths[3] + at);
                low = _mm_min_ps(low, pick(valid, fourth, most));
                const int above = _mm_movemask_ps(_mm_and_ps(_mm_cmpge_ps(lr2, _mm_mul_ps(_mm_mul_ps(fourth, denominator), margin)), valid));
                may |= static_cast<std::uint64_t>(above != 0) << r;
            }
            while (may != 0u) {
                const std::uint32_t r = static_cast<std::uint32_t>(std::countr_zero(may));
                const std::uint32_t at = x0 + (block + r) * kWide;
                may &= may - 1u;
                const __m128 dx = _mm_sub_ps(cx, _mm_mul_ps(_mm_loadu_ps(slope_x + at), depth));
                const __m128 far2 = _mm_add_ps(_mm_mul_ps(dx, dx), row);
                const __m128 past = _mm_cmpgt_ps(far2, reach2);
                __m128 c = _mm_andnot_ps(past, _mm_div_ps(lr2, _mm_add_ps(far2, r2)));
                if (block + r == last) {
                    c = pick(last_valid, c, none);
                }
                __m128i k = mine;
                for (unsigned level = 0; level < 4u; ++level) {
                    float* const sp = strengths[level] + at;
                    __m128i* const np = reinterpret_cast<__m128i*>(emitters[level] + at);
                    const __m128 b = _mm_loadu_ps(sp);
                    const __m128i m = _mm_loadu_si128(np);
                    const __m128i over_i = _mm_or_si128(_mm_castps_si128(_mm_cmpgt_ps(c, b)),
                                                        _mm_and_si128(_mm_castps_si128(_mm_cmpeq_ps(c, b)), _mm_cmpgt_epi32(m, k)));
                    const __m128 over = _mm_castsi128_ps(over_i);
                    _mm_storeu_ps(sp, pick(over, c, b));
                    _mm_storeu_si128(np, pick_i(over_i, k, m));
                    c = pick(over, b, c);
                    k = pick_i(over_i, m, k);
                }
            }
        }
        x = end;
        alignas(16) float lanes[4];
        _mm_store_ps(lanes, low);
        for (const float v : lanes) {
            least = std::min(least, v);
        }
    }
#elif defined(__ARM_NEON) && defined(__aarch64__)
    {
        constexpr std::uint32_t kWide = 4u;
        const float32x4_t cx = vdupq_n_f32(t.cx), depth = vdupq_n_f32(t.depth), row = vdupq_n_f32(dyy);
        const float32x4_t r2 = vdupq_n_f32(t.r2), reach2 = vdupq_n_f32(t.reach2), lr2 = vdupq_n_f32(t.luminance_r2);
        const uint32x4_t mine = vdupq_n_u32(n);
        const float32x4_t margin = vdupq_n_f32(kRankMargin);
        float32x4_t low = vdupq_n_f32(3.4e38f);
        const std::uint32_t runs = (end - x0 + kWide - 1u) / kWide, last = runs - 1u;
        const std::uint32_t lane_numbers[4] = {0u, 1u, 2u, 3u};
        const uint32x4_t last_valid = vcltq_u32(vld1q_u32(lane_numbers), vdupq_n_u32(end - (x0 + last * kWide)));
        const float32x4_t none = vdupq_n_f32(-2.0f), most = vdupq_n_f32(3.4e38f);
        for (std::uint32_t block = 0; block < runs; block += 64u) {
            const std::uint32_t in_block = std::min(runs - block, 64u);
            std::uint64_t may = 0u;
            for (std::uint32_t r = 0; r < in_block; ++r) {
                const std::uint32_t at = x0 + (block + r) * kWide;
                const uint32x4_t valid = block + r == last ? last_valid : vdupq_n_u32(0xFFFFFFFFu);
                const float32x4_t dx = vsubq_f32(cx, vmulq_f32(vld1q_f32(slope_x + at), depth));
                const float32x4_t denominator = vaddq_f32(vaddq_f32(vmulq_f32(dx, dx), row), r2);
                const float32x4_t fourth = vld1q_f32(strengths[3] + at);
                low = vminq_f32(low, vbslq_f32(valid, fourth, most));
                const std::uint32_t above = vmaxvq_u32(vandq_u32(vcgeq_f32(lr2, vmulq_f32(vmulq_f32(fourth, denominator), margin)), valid));
                may |= static_cast<std::uint64_t>(above != 0u) << r;
            }
            while (may != 0u) {
                const std::uint32_t r = static_cast<std::uint32_t>(std::countr_zero(may));
                const std::uint32_t at = x0 + (block + r) * kWide;
                may &= may - 1u;
                const float32x4_t dx = vsubq_f32(cx, vmulq_f32(vld1q_f32(slope_x + at), depth));
                const float32x4_t far2 = vaddq_f32(vmulq_f32(dx, dx), row);
                const uint32x4_t past = vcgtq_f32(far2, reach2);
                float32x4_t c = vreinterpretq_f32_u32(vbicq_u32(vreinterpretq_u32_f32(vdivq_f32(lr2, vaddq_f32(far2, r2))), past));
                if (block + r == last) {
                    c = vbslq_f32(last_valid, c, none);
                }
                uint32x4_t k = mine;
                for (unsigned level = 0; level < 4u; ++level) {
                    float* const sp = strengths[level] + at;
                    std::uint32_t* const np = emitters[level] + at;
                    const float32x4_t b = vld1q_f32(sp);
                    const uint32x4_t m = vld1q_u32(np);
                    const uint32x4_t over = vorrq_u32(vcgtq_f32(c, b), vandq_u32(vceqq_f32(c, b), vcltq_u32(k, m)));
                    vst1q_f32(sp, vbslq_f32(over, c, b));
                    vst1q_u32(np, vbslq_u32(over, k, m));
                    c = vbslq_f32(over, b, c);
                    k = vbslq_u32(over, m, k);
                }
            }
        }
        x = end;
        least = std::min(least, vminvq_f32(low));
    }
#endif
    for (; x < end; ++x) {
        const float dx = t.cx - slope_x[x] * t.depth;
        const float far2 = dx * dx + dyy;
        float c = far2 > t.reach2 ? 0.0f : t.luminance_r2 / (far2 + t.r2);
        std::uint32_t k = n;
        for (unsigned level = 0; level < 4u; ++level) {
            const float b = strengths[level][x];
            const std::uint32_t m = emitters[level][x];
            if (goes_above(c, k, b, m)) {
                strengths[level][x] = c;
                emitters[level][x] = k;
                c = b;
                k = m;
            }
        }
        least = std::min(least, strengths[3][x]);
    }
    return least;
}

#if defined(__AVX2__)
// Each byte's set bits as numbers 0-7 in order, and how many: a run's bits become its emitters' numbers eight at a time.
struct ByteLists {
    std::uint8_t index[256][8];
    std::uint8_t count[256];
};
constexpr ByteLists make_byte_lists() {
    ByteLists lists{};
    for (unsigned b = 0; b < 256u; ++b) {
        std::uint8_t k = 0u;
        for (unsigned bit = 0; bit < 8u; ++bit) {
            if ((b >> bit & 1u) != 0u) {
                lists.index[b][k++] = static_cast<std::uint8_t>(bit);
            }
        }
        lists.count[b] = k;
    }
    return lists;
}
constexpr ByteLists kByteLists = make_byte_lists();
#endif
// The words a list may write past its end (a byte's eight at once), kept spare at the entries' end.
constexpr std::size_t kListSpare = 8u;

// A run's emitters (`words` 64-bit words of bits, an emitter each by its number) into `to`, in the list's order;
// returns where the list ends. It may write up to kListSpare words past that.
std::uint32_t* list_from_bits(const std::uint64_t* bits, std::size_t words, std::uint32_t* to) noexcept {
#if defined(__AVX2__)
    // Each byte's eight written where the bits under it end (a count of them, so no byte waits for the one before);
    // a byte with none is written over by the next.
    for (std::size_t w = 0; w < words; ++w) {
        const std::uint64_t b = bits[w];
        if (b == 0u) {
            continue;
        }
        for (unsigned byte = 0; byte < 8u; ++byte) {
            const unsigned v = static_cast<unsigned>(b >> (byte * 8u)) & 0xFFu;
            const std::uint64_t under = byte != 0u ? b & ((std::uint64_t{1} << (byte * 8u)) - 1u) : 0u;
            const __m128i small = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(kByteLists.index[v]));
            const __m256i numbers = _mm256_add_epi32(_mm256_cvtepu8_epi32(small), _mm256_set1_epi32(static_cast<int>(w * 64u + byte * 8u)));
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(to + std::popcount(under)), numbers);
        }
        to += std::popcount(b);
    }
#else
    for (std::size_t w = 0; w < words; ++w) {
        std::uint64_t b = bits[w];
        const std::uint32_t base = static_cast<std::uint32_t>(w * 64u);
        while (b != 0u) {
            *to++ = base + static_cast<std::uint32_t>(std::countr_zero(b));
            b &= b - 1u;
        }
    }
#endif
    return to;
}

}  // namespace

void RtEmitterList::bin(unsigned width, unsigned height, const float ray[4]) {
    across_ = (width + kRtEmitterTile - 1u) / kRtEmitterTile;
    down_ = (height + kRtEmitterTile - 1u) / kRtEmitterTile;
    const std::size_t tile_count = std::size_t{across_} * down_;
    tiles_.assign(std::max<std::size_t>(tile_count * 2u, 2u), 0u);
    // The entries keep their size from frame to frame (growing only), the list's own count apart: no fill each frame.
    const auto no_entries = [&] {
        entries_.resize(std::max<std::size_t>(entries_.size(), 1u));
        entries_[0] = 0u;
        entry_count_ = 1u;
    };
    // A ray that is not a number, or flat, places nothing on the screen: no tile lists anything.
    if (tile_count == 0u || emitters_.empty() || !std::isfinite(ray[0] + ray[1] + ray[2] + ray[3]) || ray[0] == 0.0f ||
        ray[2] == 0.0f) {
        no_entries();
        return;
    }
    const std::size_t count = emitters_.size();
    // Each emitter's box of tiles: the corners of the cube it lights within (rt_emitter_covers), nearest and farthest, on the screen.
    boxes_.resize(count);
    std::size_t total = 0u;
    for (std::size_t n = 0; n < count; ++n) {
        const RtEmitter& e = emitters_[n];
        TileBox& box = boxes_[n];
        box = {1u, 1u, 0u, 0u};  // no tile
        if (n < strands_) {
            continue;  // (the lights pass adds each of them whole)
        }
        if (!std::isfinite(e.centre[0] + e.centre[1] + e.centre[2] + e.radius + e.reach + e.colour[0] + e.colour[1] + e.colour[2]) ||
            !(std::max({e.colour[0], e.colour[1], e.colour[2]}) > 0.0f)) {
            continue;  // not a number anywhere (its strength would be none), or it gives no light: a try adds nothing
        }
        const float covers = rt_emitter_covers(e);
        const float nearest = -e.centre[2] - covers, farthest = -e.centre[2] + covers;
        if (!(farthest > 1.0f)) {
            continue;  // behind the eye
        }
        if (!(nearest > 1.0f)) {
            box = {0u, 0u, across_ - 1u, down_ - 1u};  // about the eye: every tile
        } else {
            float low_x = 1e30f, low_y = 1e30f, high_x = -1e30f, high_y = -1e30f;
            for (unsigned corner = 0; corner < 8u; ++corner) {
                const float x = e.centre[0] + ((corner & 1u) != 0u ? covers : -covers);
                const float y = e.centre[1] + ((corner & 2u) != 0u ? covers : -covers);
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
            box.x0 = static_cast<std::uint32_t>(std::max(low_x, 0.0f)) / kRtEmitterTile;
            box.y0 = static_cast<std::uint32_t>(std::max(low_y, 0.0f)) / kRtEmitterTile;
            box.x1 = std::min(static_cast<std::uint32_t>(std::min(high_x, static_cast<float>(width - 1u))) / kRtEmitterTile, across_ - 1u);
            box.y1 = std::min(static_cast<std::uint32_t>(std::min(high_y, static_cast<float>(height - 1u))) / kRtEmitterTile, down_ - 1u);
        }
        if (box.x0 <= box.x1 && box.y0 <= box.y1) {
            total += std::size_t{box.x1 - box.x0 + 1u} * (box.y1 - box.y0 + 1u);
        }
    }
    if (total == 0u) {
        no_entries();
        return;
    }
    if (entries_.size() < total + kListSpare) {
        entries_.resize(total + kListSpare);  // the lists, and room for list_from_bits' last eight
    }
    // Each tile column's middle ray across.
    slope_x_.resize(std::size_t{across_} + kRowPad);
    for (std::uint32_t x = 0; x < across_ + kRowPad; ++x) {
        slope_x_[x] = (static_cast<float>(x) * kRtEmitterTile + 0.5f * kRtEmitterTile) * ray[0] + ray[1];
    }
    // Each listed emitter's terms and the most it can be in any tile of its box: its strength with d^2 no less than the
    // least dx^2 over its columns (dx is monotone along a row, rounded too, so the least is at an end or 0 where it
    // changes sign) and dy^2 0. Rounding is monotone, so no tile's strength is over it. The emitters are entered by their
    // light far off, luminance r^2, most first: the lamps that light most of the screen raise every tile's fourth
    // soonest, and the runs of tiles a small one cannot reach above it are then passed over.
    terms_.resize(count);
    peak_.resize(count);
    least_dx2_.resize(count);
    order_.clear();
    for (std::size_t n = 0; n < count; ++n) {
        const TileBox& box = boxes_[n];
        if (box.x0 > box.x1) {
            continue;
        }
        const RtStrengthTerms t = strength_terms(emitters_[n]);
        terms_[n] = t;
        const float dx0 = t.cx - slope_x_[box.x0] * t.depth, dx1 = t.cx - slope_x_[box.x1] * t.depth;
        const float least_dx = (dx0 <= 0.0f) != (dx1 <= 0.0f) || dx0 == 0.0f || dx1 == 0.0f ? 0.0f : std::min(std::fabs(dx0), std::fabs(dx1));
        const float least_dx2 = least_dx * least_dx;
        least_dx2_[n] = least_dx2;
        peak_[n] = t.luminance_r2 / (least_dx2 + t.r2);
        order_.push_back(static_cast<std::uint32_t>(n));
    }
    std::sort(order_.begin(), order_.end(), [&](std::uint32_t a, std::uint32_t b) {
        return terms_[a].luminance_r2 > terms_[b].luminance_r2 || (terms_[a].luminance_r2 == terms_[b].luminance_r2 && a < b);
    });
    const std::size_t stride = std::size_t{across_} + kRowPad;
    best_strength_.resize(stride * 4u);
    best_emitter_.resize(stride * 4u);
    const RowBest best{best_strength_.data(), best_strength_.data() + stride, best_strength_.data() + 2u * stride,
                       best_strength_.data() + 3u * stride, best_emitter_.data(), best_emitter_.data() + stride,
                       best_emitter_.data() + 2u * stride, best_emitter_.data() + 3u * stride};
    const std::size_t words = (count + 63u) / 64u;  // the run's bits: kRtMostEmitters emitters at most
    // The rows where an emitter's box starts or ends: between them a row's emitters are the row before's, and so is its
    // setup below.
    row_changes_.assign(std::size_t{down_} + 1u, 0u);
    for (std::size_t n = 0; n < count; ++n) {
        const TileBox& box = boxes_[n];
        if (box.x0 <= box.x1) {
            ++row_changes_[box.y0];
            ++row_changes_[box.y1 + 1u];
        }
    }
    // A row's emitters not spanning it (partial_), by first and by last tile: partial_open_[x] and partial_close_[x]
    // end tile x's runs in partial_start_ and partial_end_ (each starts at x - 1's end). Returns the most any tile of
    // the row lists, with `spanning` more in every tile.
    const auto row_setup = [&](std::uint32_t spanning_count) {
        std::size_t row_most = spanning_count;
        if (partial_.empty()) {
            return row_most;
        }
        partial_open_.assign(std::size_t{across_} + 1u, 0u);
        partial_close_.assign(std::size_t{across_} + 1u, 0u);
        for (const std::uint32_t n : partial_) {
            ++partial_open_[boxes_[n].x0 + 1u];
            ++partial_close_[boxes_[n].x1 + 1u];
        }
        std::size_t open = 0u;
        for (std::uint32_t x = 0; x < across_; ++x) {
            open += partial_open_[x + 1u];
            row_most = std::max(row_most, spanning_count + open);
            open -= partial_close_[x + 1u];
        }
        for (std::uint32_t x = 0; x < across_; ++x) {
            partial_open_[x + 1u] += partial_open_[x];
            partial_close_[x + 1u] += partial_close_[x];
        }
        partial_start_.resize(partial_.size());
        partial_end_.resize(partial_.size());
        for (const std::uint32_t n : partial_) {
            partial_start_[partial_open_[boxes_[n].x0]++] = n;
            partial_end_[partial_close_[boxes_[n].x1]++] = n;
        }
        return row_most;
    };
    std::uint32_t* const out = entries_.data();
    std::uint32_t written = 0u;
    std::uint64_t row_spanning[kRtMostEmitters / 64u] = {};
    std::uint32_t spanning = 0u;
    std::size_t most = 0u;
    bool above_ranked = false;  // the row before ranked its tiles past eight
    std::fill(std::begin(seed_), std::end(seed_), std::uint64_t{0});
    for (std::uint32_t y = 0; y < down_; ++y) {
        // The run: the row's emitters reaching a tile, a bit each by its number, so a tile's list comes out in the list's
        // order. The spanning ones always; the others set at their first tile and cleared past their last (each list by
        // that tile, a counting sort). Set up again only where the row's emitters changed.
        std::uint32_t* const row_tiles = tiles_.data() + std::size_t{y} * across_ * 2u;
        // The same emitters as the row before, by the same tiles: each tile's run is the tile above's.
        const bool same_as_above = y != 0u && row_changes_[y] == 0u;
        const std::uint32_t* const above_tiles = same_as_above ? row_tiles - std::size_t{across_} * 2u : nullptr;
        if (!same_as_above) {
            std::fill(std::begin(row_spanning), std::end(row_spanning), std::uint64_t{0});
            spanning = 0u;
            partial_.clear();
            for (std::size_t n = 0; n < count; ++n) {
                const TileBox& box = boxes_[n];
                if (box.x0 > box.x1 || y < box.y0 || y > box.y1) {
                    continue;
                }
                if (box.x0 == 0u && box.x1 == across_ - 1u) {
                    row_spanning[n / 64u] |= std::uint64_t{1} << (n % 64u);
                    ++spanning;
                } else {
                    partial_.push_back(static_cast<std::uint32_t>(n));
                }
            }
            most = row_setup(spanning);
        }
        std::uint64_t run[kRtMostEmitters / 64u];
        std::copy(std::begin(row_spanning), std::end(row_spanning), run);
        std::uint32_t run_size = spanning;
        if (run_size == 0u && partial_.empty()) {
            for (std::uint32_t x = 0; x < across_; ++x) {
                row_tiles[x * 2u] = written;
            }
            above_ranked = false;
            continue;
        }
        // Past eight in any tile: each tile's four strongest. An emitter whose most, or whose most in this row (dy^2 its
        // row's), is under the least fourth strongest of the row (it can rise only) goes into no tile's four: passed over.
        // The row before's four (some of its tiles') are entered first: most are this row's four too, so the fourths
        // rise at once and the rest are mostly passed over. The order changes no tile's four (equals go by number).
        const bool ranked = most > 8u;
        if (ranked) {
            std::fill(best_strength_.begin(), best_strength_.end(), -1.0f);
            std::fill(best_emitter_.begin(), best_emitter_.end(), 0xFFFFFFFFu);
            const float slope_y = (static_cast<float>(y) * kRtEmitterTile + 0.5f * kRtEmitterTile) * ray[2] + ray[3];
            float row_least = -1.0f;  // the least fourth strongest of the row, or under it
            for (unsigned pass = 0; pass < 2u; ++pass) {
                if (pass == 1u) {
                    // The row's least fourth now: past it nothing enters.
                    float least = 3.4e38f;
                    for (std::uint32_t x = 0; x < across_; ++x) {
                        least = std::min(least, best.s3[x]);
                    }
                    row_least = std::max(row_least, least);
                }
                for (const std::uint32_t n : order_) {
                    if (((seed_[n / 64u] >> (n % 64u)) & 1u) != (pass == 0u ? 1u : 0u)) {
                        continue;  // the row before's four in the first pass, the others in the second
                    }
                    if (peak_[n] < row_least) {
                        continue;
                    }
                    const TileBox& box = boxes_[n];
                    if (y < box.y0 || y > box.y1) {
                        continue;
                    }
                    const RtStrengthTerms& t = terms_[n];
                    const float dy = t.cy - slope_y * t.depth;
                    const float dyy = dy * dy;
                    if (t.luminance_r2 < ((least_dx2_[n] + dyy) + t.r2) * row_least * kRankMargin) {
                        continue;  // its most here is under row_least, past rounding (kRankMargin), with no division
                    }
                    const float least = enter_row(slope_x_.data(), box.x0, box.x1, t, dyy, n, best);
                    if (box.x0 == 0u && box.x1 == across_ - 1u) {
                        row_least = std::max(row_least, least);
                    }
                }
            }
        }
        // This row's four, every fourth tile's, for the next row to enter first.
        std::fill(std::begin(seed_), std::end(seed_), std::uint64_t{0});
        if (ranked) {
            for (std::uint32_t x = 0; x < across_; x += 4u) {
                for (const std::uint32_t e : {best.n0[x], best.n1[x], best.n2[x], best.n3[x]}) {
                    if (e < count) {
                        seed_[e / 64u] |= std::uint64_t{1} << (e % 64u);
                    }
                }
            }
        }
        std::uint32_t opened = 0u, closed = 0u;
        bool run_changed = true;
        std::uint32_t last_chosen[4] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
        const std::uint32_t* last_list = nullptr;
        for (std::uint32_t x = 0; x < across_; ++x) {
            if (!partial_.empty()) {
                // Out: those whose last tile was the one before. In: those whose first tile is this one.
                for (const std::uint32_t end = x != 0u ? partial_close_[x - 1u] : 0u; closed < end; ++closed) {
                    const std::uint32_t n = partial_end_[closed];
                    run[n / 64u] &= ~(std::uint64_t{1} << (n % 64u));
                    --run_size;
                    run_changed = true;
                }
                for (const std::uint32_t end = partial_open_[x]; opened < end; ++opened) {
                    const std::uint32_t n = partial_start_[opened];
                    run[n / 64u] |= std::uint64_t{1} << (n % 64u);
                    ++run_size;
                    run_changed = true;
                }
            }
            row_tiles[x * 2u + 1u] = run_size;
            if (!ranked || run_size <= 8u) {
                row_tiles[x * 2u] = written;
                written = static_cast<std::uint32_t>(list_from_bits(run, words, out + written) - out);
                last_list = nullptr;
                continue;
            }
            // Past eight: the four strongest first, then the run without them, in its order. The same run and the same
            // four in the same order as the tile before: its list, read where it is (the lights pass only reads a
            // tile's first and count).
            std::uint32_t chosen[4] = {best.n0[x], best.n1[x], best.n2[x], best.n3[x]};
            if (!run_changed && last_list != nullptr && last_list[0] == chosen[0] && last_list[1] == chosen[1] &&
                last_list[2] == chosen[2] && last_list[3] == chosen[3]) {
                row_tiles[x * 2u] = static_cast<std::uint32_t>(last_list - out);
                continue;
            }
            // Else the tile above's: the same run (the same emitters by the same tiles), and the same four.
            if (same_as_above && above_ranked) {
                const std::uint32_t* const above = out + above_tiles[x * 2u];
                if (above[0] == chosen[0] && above[1] == chosen[1] && above[2] == chosen[2] && above[3] == chosen[3]) {
                    row_tiles[x * 2u] = above_tiles[x * 2u];
                    last_list = above;
                    std::sort(chosen, chosen + 4);
                    std::copy(chosen, chosen + 4, last_chosen);
                    run_changed = false;
                    continue;
                }
            }
            row_tiles[x * 2u] = written;
            std::uint32_t* const list = out + written;
            written += run_size;
            list[0] = chosen[0];
            list[1] = chosen[1];
            list[2] = chosen[2];
            list[3] = chosen[3];
            // The four by number (a sorting network), to compare with the tile before's.
            const auto order = [&](unsigned a, unsigned b) {
                const std::uint32_t low = std::min(chosen[a], chosen[b]), high = std::max(chosen[a], chosen[b]);
                chosen[a] = low;
                chosen[b] = high;
            };
            order(0u, 1u);
            order(2u, 3u);
            order(0u, 2u);
            order(1u, 3u);
            order(1u, 2u);
            if (!run_changed && last_list != nullptr && std::equal(chosen, chosen + 4, last_chosen)) {
                // The same run and the same four as the tile before, in another order: the same rest.
                std::copy(last_list + 4, last_list + run_size, list + 4);
            } else {
                std::uint64_t rest[kRtMostEmitters / 64u];
                std::copy(run, run + words, rest);
                for (const std::uint32_t n : chosen) {
                    rest[n / 64u] &= ~(std::uint64_t{1} << (n % 64u));
                }
                list_from_bits(rest, words, list + 4);
            }
            std::copy(chosen, chosen + 4, last_chosen);
            last_list = list;
            run_changed = false;
        }
        above_ranked = ranked;
    }
    entry_count_ = written;  // less than the counts summed where tiles share a list
}

namespace {

// Whether two strands are the same to the eye over the frames a pixel keeps their light (rt_line_light.hlsl): their segments, colour and thickness.
bool strand_stayed(const std::vector<RtSegment>& a, const std::vector<RtSegment>& b, const RtEmitter& now, const RtEmitter& then) noexcept {
    const auto near = [](const float* x, const float* y, std::size_t count, float room) {
        return std::equal(x, x + count, y, [room](float p, float q) { return std::abs(p - q) <= room; });
    };
    const float bright = std::max({now.colour[0], now.colour[1], now.colour[2]});
    return near(now.colour, then.colour, 3u, 0.0005f * bright) && std::abs(now.radius - then.radius) <= 0.01f &&
           (&a == &b || std::equal(a.begin(), a.end(), b.begin(), b.end(), [&](const RtSegment& p, const RtSegment& q) {
                return near(p.middle, q.middle, 4u, 0.01f) && near(p.way, q.way, 4u, 0.0001f);
            }));
}

}  // namespace

void RtEmitterList::link(bool history) {
    remap_.clear();
    bool gone = true;  // no frame before, or a strand of it is no more
    // Two lamps of one name (a caller's, a slot used twice in a frame) are told apart by their order: by the name alone both took the
    // first one's history, and the second's was lost.
    {
        std::unordered_map<std::uint64_t, std::uint32_t> named;
        named.reserve(ids_.size());
        for (std::uint64_t& id : ids_) {
            if (const std::uint32_t nth = named[id]++; nth != 0u) {
                id = mixed(id ^ mixed(std::uint64_t{nth} << 32u | 0x4E54u));
            }
        }
    }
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
        gone = false;
        for (std::size_t n = 0; n < before_.size(); ++n) {
            const auto found = now.find(ids_before_[n]);
            remap_[n] = found != now.end() ? found->second : 0xFFFFFFFFu;
            gone |= n < laid_before_.size() && found == now.end();
            was.try_emplace(ids_before_[n], static_cast<std::uint32_t>(n));
        }
        for (std::size_t n = 0; n < emitters_.size(); ++n) {
            const auto found = was.find(ids_[n]);
            if (n < strands_ && (found == was.end() || found->second >= laid_before_.size() ||
                                 !strand_stayed(*laid_[n], *laid_before_[found->second], emitters_[n], before_[found->second]))) {
                emitters_[n].kind |= kRtStrandChanged;
            }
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
    for (std::size_t n = 0; gone && n < strands_; ++n) {
        emitters_[n].kind |= kRtStrandChanged;
    }
    before_ = emitters_;
    ids_before_ = ids_;
    laid_before_ = laid_;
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
        const float reach = std::max(rt_emitter_covers(emitter), emitter.radius) / kRtGridCell;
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
                    with((static_cast<std::uint32_t>(z) * kRtGridUp + static_cast<std::uint32_t>(y)) * kRtGridAcross + static_cast<std::uint32_t>(x), x, y, z);
                }
            }
        }
    };
    // Count, then place (a counting sort by cell).
    grid_words_.assign(std::size_t{kRtGridCells} * 2u, 0u);
    for (std::size_t e = 0; e < count; ++e) {
        if (kept(e)) {
            each_cell(ranges[e], [&](std::uint32_t cell, int, int, int) { ++grid_words_[cell * 2u + 1u]; });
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
    // A cell's strongest first, by the light each lays at the cell's middle: a binary heap, each entry pushed as it is placed (rt_grid_draw.hlsli
    // asks no more order of it, and a sort of every cell took the render thread as long as the rest of the grid).
    grid_light_.resize(std::max<std::size_t>(first, 1u));
    for (std::size_t e = 0; e < count; ++e) {
        if (!kept(e)) {
            continue;
        }
        const std::uint32_t stands_for = emitters_[e].kind == 2u ? keep_every : 1u;
        const RtEmitter& emitter = emitters_[e];
        float at[3];  // in cells
        for (unsigned a = 0; a < 3u; ++a) {
            at[a] = emitter.centre[0] * grid_axis_[a][0] + emitter.centre[1] * grid_axis_[a][1] + emitter.centre[2] * grid_axis_[a][2] + grid_axis_[a][3] - 0.5f;
        }
        const float across = emitter.radius / kRtGridCell;
        const float strength = std::max({emitter.colour[0], emitter.colour[1], emitter.colour[2], 0.0f}) * across * across * static_cast<float>(stands_for);
        const float covers = std::max(rt_emitter_covers(emitter) / kRtGridCell, 1e-3f);
        const float bound = (emitter.kind & 0xFFFFu) == kRtEmitterStrand ? static_cast<float>(emitter.shape >> 16u) * kRtStrandBoundStep / kRtGridCell : 0.0f;
        each_cell(ranges[e], [&](std::uint32_t cell, int x, int y, int z) {
            const float to[3] = {at[0] - static_cast<float>(x), at[1] - static_cast<float>(y), at[2] - static_cast<float>(z)};
            // Its falloff there (rt_falloff.hlsli), no nearer than half a cell: within it any may be the point's nearest.
            const float near_ = std::max(std::sqrt(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]) - bound, 0.5f);  // (a strand's: from its bound)
            const float far2 = near_ * near_, out = far2 / (covers * covers), inside = std::max(1.0f - out * out, 0.0f);
            const float light = strength / (far2 + across * across) * inside * inside;
            std::uint32_t* const of = entry + grid_words_[cell * 2u];
            float* const lights = grid_light_.data() + grid_words_[cell * 2u];
            std::uint32_t k = grid_words_[cell * 2u + 1u]++;
            for (; k != 0u && lights[(k - 1u) / 2u] < light; k = (k - 1u) / 2u) {
                of[k] = of[(k - 1u) / 2u];
                lights[k] = lights[(k - 1u) / 2u];
            }
            of[k] = static_cast<std::uint32_t>(e) | stands_for << 16u;
            lights[k] = light;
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

float rt_round_radius(const float lo[3], const float hi[3], const float (*rows)[4]) noexcept {
    float sum = 0.0f;
    for (unsigned a = 0; a < 3u; ++a) {
        const float along = std::sqrt(rows[0][a] * rows[0][a] + rows[1][a] * rows[1][a] + rows[2][a] * rows[2][a]);
        sum += 0.5f * (hi[a] - lo[a]) * along;
    }
    return std::isfinite(sum) && sum > 0.0f ? sum / 3.0f : 0.0f;
}

float rt_round_candela(float luminance, float radius_units) noexcept {
    const float metres = radius_units / kRtUnitsPerMetre;
    return luminance * 3.14159265f * metres * metres;
}

void rt_share_candela(std::span<RtLamp* const> lamps, std::span<const float> row) noexcept {
    const std::size_t count = std::min(lamps.size(), row.size());
    for (std::size_t first = 0; first < count; ++first) {
        const std::uint32_t slot = lamps[first]->slot;
        const float candela = row[first];
        const auto same = [&](std::size_t n) { return lamps[n]->slot == slot && row[n] == candela; };
        bool done = false;  // its group was shared with an earlier one of it
        for (std::size_t n = 0; n < first; ++n) {
            done |= same(n);
        }
        if (done || !(candela > 0.0f)) {
            continue;
        }
        float total = 0.0f;
        for (std::size_t n = first; n < count; ++n) {
            total += same(n) ? std::max(lamps[n]->radius * lamps[n]->radius, 1.0f) : 0.0f;
        }
        for (std::size_t n = first; n < count; ++n) {
            if (same(n)) {
                lamps[n]->candela = candela * std::max(lamps[n]->radius * lamps[n]->radius, 1.0f) / total;
            }
        }
    }
}

std::size_t rt_drop_owned(std::vector<RtLamp>& lamps, std::span<const std::array<float, 4>> glowing) noexcept {
    return std::erase_if(lamps, [&](const RtLamp& lamp) {
        return lamp.owned && std::any_of(glowing.begin(), glowing.end(), [&](const std::array<float, 4>& body) {
                   const float x = lamp.position[0] - body[0], y = lamp.position[1] - body[1], z = lamp.position[2] - body[2];
                   const float within = body[3] + lamp.radius;
                   return body[3] > 0.0f && x * x + y * y + z * z <= within * within;
               });
    });
}

// A bent line's links are each its own cell's line: their ends stand a few units past or short of one another, and a ring lit the floor by it
// unevenly (4 % round a circle a sixth off its line). Neighbours' ends are brought to one corner (each the other's nearest, nearer than a quarter
// of the shorter link), and a row of links that bends gently everywhere is laid anew: the smooth curve that touches each link at its middle (the
// quadratic B-spline of the corners), in pieces of one length, as many as a strand holds. A row with a sharp corner keeps its links.
static void rt_round_chain(std::vector<RtGlowLink>& chain) {
    constexpr float kLeastBend = 0.02f, kMostBend = 0.6f;  // radians between two links
    constexpr std::size_t kSteps = 8u;                     // the curve's own points a corner
    constexpr unsigned kSmooth = 6u;
    using Point = std::array<float, 3>;
    const auto between = [](const Point& a, const Point& b, float t) {
        return Point{a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t};
    };
    const auto apart = [](const Point& a, const Point& b) { return std::hypot(b[0] - a[0], b[1] - a[1], b[2] - a[2]); };
    const std::size_t count = chain.size(), none = 2u * count;
    std::vector<Point> ends(none);
    for (std::size_t n = 0; n < none; ++n) {
        for (unsigned r = 0; r < 3u; ++r) {
            ends[n][r] = chain[n / 2u].at[r] + (n % 2u == 0u ? -chain[n / 2u].half : chain[n / 2u].half) * chain[n / 2u].way[r];
        }
    }
    std::vector<std::size_t> to(none, none);  // the end each meets
    for (std::size_t n = 0; n < none; ++n) {
        float nearest = INFINITY;
        for (std::size_t m = 0; m < none; ++m) {
            const float far_ = apart(ends[n], ends[m]);
            if (m / 2u != n / 2u && far_ < 0.5f * std::min(chain[n / 2u].half, chain[m / 2u].half) && far_ < nearest) {
                nearest = far_;
                to[n] = m;
            }
        }
    }
    std::vector<std::size_t> meets(none, none);
    for (std::size_t n = 0; n < none; ++n) {
        meets[n] = to[n] != none && to[to[n]] == n ? to[n] : none;
    }
    std::vector<RtGlowLink> laid;
    laid.reserve(kRtGlowChainMost);
    std::vector<bool> walked(count, false);
    // The rows with two loose ends first, then what is left: loops.
    for (const bool loops : {false, true}) {
        for (std::size_t from = 0; from < none; ++from) {
            if (walked[from / 2u] || (!loops && meets[from] != none)) {
                continue;
            }
            std::vector<Point> corners;
            std::vector<std::size_t> row;
            for (std::size_t end = from; end != none && !walked[end / 2u]; end = meets[end ^ 1u]) {
                walked[end / 2u] = true;
                row.push_back(end);
                corners.push_back(meets[end] == none ? ends[end] : between(ends[end], ends[meets[end]], 0.5f));
            }
            const bool closed = loops;
            corners.push_back(closed ? corners.front() : ends[row.back() ^ 1u]);
            const auto lay = [&](const Point& a, const Point& b, float radius) {
                const float size = apart(a, b);
                RtGlowLink link;
                for (unsigned r = 0; r < 3u; ++r) {
                    link.at[r] = 0.5f * (a[r] + b[r]);
                    link.way[r] = (b[r] - a[r]) / size;
                }
                link.radius = radius;
                link.half = 0.5f * size;
                laid.push_back(link);
            };
            float least = INFINITY, most = 0.0f, radius = 0.0f;
            const std::size_t links = row.size();
            for (std::size_t k = 0; k < links; ++k) {
                radius += chain[row[k] / 2u].radius / static_cast<float>(links);
                least = std::min(least, apart(corners[k], corners[k + 1u]));
                if (k + 1u < links || closed) {
                    const Point& a = corners[k];
                    const Point& b = corners[k + 1u];
                    const Point& c = corners[k + 2u <= links ? k + 2u : 1u];
                    const float size = std::max(apart(a, b) * apart(b, c), 1e-6f);
                    most = std::max(most, std::acos(std::clamp(((b[0] - a[0]) * (c[0] - b[0]) + (b[1] - a[1]) * (c[1] - b[1]) + (b[2] - a[2]) * (c[2] - b[2])) / size, -1.0f, 1.0f)));
                }
            }
            if (!(least >= 2.0f)) {  // a round link among them: as they were
                for (const std::size_t end : row) {
                    laid.push_back(chain[end / 2u]);
                }
                continue;
            }
            if (links < 3u || most < kLeastBend || most > kMostBend) {
                for (std::size_t k = 0; k < links; ++k) {
                    lay(corners[k], corners[k + 1u], chain[row[k] / 2u].radius);
                }
                continue;
            }
            std::vector<Point> curve;
            const auto bend = [&](const Point& a, const Point& b, const Point& c) {
                for (std::size_t q = 0; q < kSteps; ++q) {
                    const float t = static_cast<float>(q) / static_cast<float>(kSteps);
                    curve.push_back(between(between(between(a, b, 0.5f), b, t), between(b, between(b, c, 0.5f), t), t));
                }
            };
            if (!closed) {
                curve.push_back(corners.front());
            }
            for (std::size_t k = closed ? 0u : 1u; k < links; ++k) {
                bend(corners[k == 0u ? links - 1u : k - 1u], corners[k], corners[k + 1u]);
            }
            curve.push_back(closed ? curve.front() : between(corners[links - 1u], corners[links], 0.5f));
            if (!closed) {
                curve.push_back(corners.back());
            }
            float whole = 0.0f;
            for (std::size_t k = 1; k < curve.size(); ++k) {
                whole += apart(curve[k - 1u], curve[k]);
            }
            const std::size_t pieces = std::max(links * kRtGlowChainMost / count, links);
            std::vector<Point> even(1u, curve.front());
            float gone = 0.0f;
            std::size_t at = 1u;
            for (std::size_t k = 1; k <= pieces; ++k) {
                const float want = whole * static_cast<float>(k) / static_cast<float>(pieces);
                while (at + 1u < curve.size() && gone + apart(curve[at - 1u], curve[at]) < want) {
                    gone += apart(curve[at - 1u], curve[at]);
                    ++at;
                }
                even.push_back(k == pieces ? curve.back()
                                           : between(curve[at - 1u], curve[at], (want - gone) / std::max(apart(curve[at - 1u], curve[at]), 1e-6f)));
            }
            // What is left of the cells' own steps, taken out of it: the fourth difference (a curve of the third degree stays as it is).
            for (unsigned pass = 0; pass < kSmooth && pieces >= 8u; ++pass) {
                const std::vector<Point> was = even;
                for (std::size_t k = closed ? 0u : 2u; k <= (closed ? pieces - 1u : pieces - 2u); ++k) {
                    for (unsigned r = 0; r < 3u; ++r) {
                        even[k][r] = 0.625f * was[k][r] + 0.25f * (was[(k + pieces - 1u) % pieces][r] + was[(k + 1u) % (closed ? pieces : pieces + 1u)][r]) -
                                     0.0625f * (was[(k + pieces - 2u) % pieces][r] + was[(k + 2u) % (closed ? pieces : pieces + 1u)][r]);
                    }
                }
                even.back() = closed ? even.front() : even.back();
            }
            for (std::size_t k = 0; k < pieces; ++k) {
                lay(even[k], even[k + 1u], radius);
            }
        }
    }
    chain = std::move(laid);
}

// A thick straight rod (a fire beam, a pole of light) as one link down its middle, end to end: its longest side four times its width or
// more, every eighth of it as wide as the whole and about the same middle. `places` along the part's own axes, in the world's units. Its
// rings of corners stand further apart than they are wide, so by cells each was a line of its own across the rod: five short bars in place
// of one line, and the light between them a fraction of theirs.
static bool rt_rod_of(const std::vector<std::array<float, 3>>& places, float from[3], float to[3], float& thick) {
    if (places.size() < 6u) {
        return false;
    }
    std::array<double, 3> mean{}, way{};
    for (const auto& p : places) {
        for (unsigned r = 0; r < 3u; ++r) {
            mean[r] += p[r] / static_cast<double>(places.size());
        }
    }
    std::array<double, 6> q{};  // xx yy zz xy xz yz
    double farthest = 0.0;
    for (const auto& p : places) {
        const std::array<double, 3> d = {p[0] - mean[0], p[1] - mean[1], p[2] - mean[2]};
        q = {q[0] + d[0] * d[0], q[1] + d[1] * d[1], q[2] + d[2] * d[2], q[3] + d[0] * d[1], q[4] + d[0] * d[2], q[5] + d[1] * d[2]};
        const double far2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        if (far2 > farthest * 1.001) {  // (the first of equals, whatever the last bit)
            farthest = far2;
            way = d;
        }
    }
    for (int step = 0; step < 16; ++step) {
        const std::array<double, 3> w = {q[0] * way[0] + q[3] * way[1] + q[4] * way[2], q[3] * way[0] + q[1] * way[1] + q[5] * way[2],
                                         q[4] * way[0] + q[5] * way[1] + q[2] * way[2]};
        const double size = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
        if (!(size > 1e-9)) {
            return false;
        }
        way = {w[0] / size, w[1] / size, w[2] / size};
    }
    // Two ways across it, and its box along the three.
    const unsigned least = std::fabs(way[0]) <= std::fabs(way[1]) && std::fabs(way[0]) <= std::fabs(way[2]) ? 0u : std::fabs(way[1]) <= std::fabs(way[2]) ? 1u : 2u;
    std::array<double, 3> across[2]{};
    double size2 = 0.0;
    for (unsigned r = 0; r < 3u; ++r) {
        across[0][r] = (r == least ? 1.0 : 0.0) - way[least] * way[r];
        size2 += across[0][r] * across[0][r];
    }
    for (double& c : across[0]) {
        c /= std::sqrt(size2);
    }
    across[1] = {way[1] * across[0][2] - way[2] * across[0][1], way[2] * across[0][0] - way[0] * across[0][2], way[0] * across[0][1] - way[1] * across[0][0]};
    struct Box {
        double lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
        void take(const std::array<double, 3>& at) {
            for (unsigned r = 0; r < 3u; ++r) {
                lo[r] = std::min(lo[r], at[r]);
                hi[r] = std::max(hi[r], at[r]);
            }
        }
    };
    const auto own = [&](const std::array<float, 3>& p) {
        std::array<double, 3> at{};
        for (unsigned r = 0; r < 3u; ++r) {
            at[0] += (p[r] - mean[r]) * way[r];
            at[1] += (p[r] - mean[r]) * across[0][r];
            at[2] += (p[r] - mean[r]) * across[1][r];
        }
        return at;
    };
    Box whole, eighths[8];
    for (const auto& p : places) {
        whole.take(own(p));
    }
    const double length = whole.hi[0] - whole.lo[0], wide = std::max(whole.hi[1] - whole.lo[1], whole.hi[2] - whole.lo[2]);
    if (!(length >= 4.0 * wide) || !(std::min(whole.hi[1] - whole.lo[1], whole.hi[2] - whole.lo[2]) > 0.5 * wide)) {
        return false;
    }
    for (const auto& p : places) {
        const std::array<double, 3> at = own(p);
        eighths[std::clamp(static_cast<int>((at[0] - whole.lo[0]) / length * 8.0), 0, 7)].take(at);
    }
    for (const Box& piece : eighths) {
        for (unsigned r = 1u; r < 3u && piece.hi[0] >= piece.lo[0]; ++r) {
            const double off = 0.5 * std::fabs((piece.hi[r] + piece.lo[r]) - (whole.hi[r] + whole.lo[r]));
            if (piece.hi[r] - piece.lo[r] < 0.5 * wide || off > 0.1 * wide) {
                return false;  // bent, pointed or a spiral: a line of more than one link
            }
        }
    }
    thick = 0.0f;
    for (const auto& p : places) {
        const std::array<double, 3> at = own(p);
        thick = std::max(thick, static_cast<float>(std::hypot(at[1] - 0.5 * (whole.hi[1] + whole.lo[1]), at[2] - 0.5 * (whole.hi[2] + whole.lo[2]))));
    }
    for (unsigned r = 0; r < 3u; ++r) {
        const double middle = mean[r] + 0.5 * ((whole.hi[1] + whole.lo[1]) * across[0][r] + (whole.hi[2] + whole.lo[2]) * across[1][r]);
        from[r] = static_cast<float>(middle + whole.lo[0] * way[r]);
        to[r] = static_cast<float>(middle + whole.hi[0] * way[r]);
    }
    return true;
}

std::vector<RtGlowLink> rt_glow_chain(const std::byte* vertices, std::uint32_t count, std::uint32_t stride, const float (*rows)[4]) {
    struct Place {
        float world[3], own[3];       // own: along the part's own axes, in the world's units
        float mid[3], mid_world[3];  // its clump's middle, the same two ways
    };
    std::vector<Place> places;
    places.reserve(count);
    float along[3], lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
    for (unsigned a = 0; a < 3u; ++a) {
        along[a] = std::sqrt(rows[0][a] * rows[0][a] + rows[1][a] * rows[1][a] + rows[2][a] * rows[2][a]);
    }
    for (std::uint32_t v = 0; v < count; ++v) {
        float p[3];
        std::memcpy(p, vertices + std::size_t{v} * stride, sizeof(p));
        Place q{};
        for (unsigned r = 0; r < 3u; ++r) {
            q.world[r] = rows[r][0] * p[0] + rows[r][1] * p[1] + rows[r][2] * p[2] + rows[r][3];
            q.own[r] = p[r] * along[r];
            lo[r] = std::min(lo[r], q.own[r]);
            hi[r] = std::max(hi[r], q.own[r]);
        }
        if (!std::isfinite(q.world[0] + q.world[1] + q.world[2] + q.own[0] + q.own[1] + q.own[2])) {
            return {};
        }
        places.push_back(q);
    }
    if (places.empty()) {
        return {};
    }
    const float longest = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]});
    {
        std::vector<std::array<float, 3>> own(places.size());
        for (std::size_t n = 0; n < places.size(); ++n) {
            std::copy_n(places[n].own, 3u, own[n].data());
        }
        float ends[2][3], thick = 0.0f;
        if (rt_rod_of(own, ends[0], ends[1], thick)) {
            float at[2][3], far2 = 0.0f;
            for (unsigned r = 0; r < 3u; ++r) {
                for (unsigned e = 0; e < 2u; ++e) {
                    at[e][r] = rows[r][3];
                    for (unsigned a = 0; a < 3u; ++a) {
                        at[e][r] += along[a] > 0.0f ? rows[r][a] * ends[e][a] / along[a] : 0.0f;
                    }
                }
                far2 += (at[1][r] - at[0][r]) * (at[1][r] - at[0][r]);
            }
            const float length = std::sqrt(far2);
            const std::size_t pieces = static_cast<std::size_t>(length / (2.0f * kRtSegmentMostHalf)) + 1u;
            if (length > 2.0f && pieces <= kRtGlowChainMost) {
                std::vector<RtGlowLink> rod(pieces);
                for (std::size_t n = 0; n < pieces; ++n) {
                    for (unsigned r = 0; r < 3u; ++r) {
                        rod[n].at[r] = at[0][r] + (at[1][r] - at[0][r]) * (static_cast<float>(n) + 0.5f) / static_cast<float>(pieces);
                        rod[n].way[r] = (at[1][r] - at[0][r]) / length;
                    }
                    rod[n].half = 0.5f * length / static_cast<float>(pieces);
                    rod[n].radius = std::clamp(thick, kRtGlowChainNarrowest, kRtGlowMostRadius);
                }
                return rod;
            }
        }
    }
    // Vertices closer than a 25th of the part's longest side are one clump: a tube's ring of corners is one place on its
    // line. A clump goes whole into one cell, and a cell's line and bend are its clumps', so how thick the part is turns no
    // line across it (the RingBeamer's ring: lines up, down and across the ring where a cube cut a sliver of its tube). A
    // part of more clumps than kClumps is no line: each vertex is its own.
    {
        constexpr std::size_t kClumps = 128u;
        struct Clump {
            float seed[3];
            double own[3], world[3];
            std::uint32_t count;
        };
        std::vector<Clump> clumps;
        std::vector<std::size_t> of(places.size());
        const float near2 = (longest / 25.0f) * (longest / 25.0f);
        bool line = true;
        for (std::size_t n = 0; n < places.size() && line; ++n) {
            const Place& q = places[n];
            std::size_t c = 0;
            for (; c < clumps.size(); ++c) {
                const float d[3] = {q.own[0] - clumps[c].seed[0], q.own[1] - clumps[c].seed[1], q.own[2] - clumps[c].seed[2]};
                if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] <= near2) {
                    break;
                }
            }
            if (c == clumps.size()) {
                line = c < kClumps;
                clumps.push_back({{q.own[0], q.own[1], q.own[2]}, {}, {}, 0u});
            }
            of[n] = c;
            for (unsigned r = 0; r < 3u; ++r) {
                clumps[c].own[r] += q.own[r];
                clumps[c].world[r] += q.world[r];
            }
            ++clumps[c].count;
        }
        for (std::size_t n = 0; n < places.size(); ++n) {
            Place& q = places[n];
            for (unsigned r = 0; r < 3u; ++r) {
                q.mid[r] = line ? static_cast<float>(clumps[of[n]].own[r] / clumps[of[n]].count) : q.own[r];
                q.mid_world[r] = line ? static_cast<float>(clumps[of[n]].world[r] / clumps[of[n]].count) : q.world[r];
            }
        }
    }
    struct Gathered {
        std::int32_t key[3];
        std::uint32_t count;
        double sum[3], own[3];
        double axis[3];   // the line's way along the part's own axes
        float reach[3];   // the farthest vertex from the mean, along the part's own axes: the way's first guess
        float farthest;   // its distance squared
    };
    std::vector<Gathered> cells;
    std::vector<std::size_t> in(places.size());
    std::vector<bool> thin;  // by cell: its clumps lie on a line, not across a surface
    // Gathers by cells of `cell` units; false where they are more than kRtGlowChainMost.
    const auto gather = [&](float cell) {
        cells.clear();
        for (std::size_t n = 0; n < places.size(); ++n) {
            std::int32_t key[3];
            for (unsigned r = 0; r < 3u; ++r) {
                key[r] = static_cast<std::int32_t>(std::floor((places[n].mid[r] - lo[r]) / cell));
            }
            const auto found = std::find_if(cells.begin(), cells.end(), [&](const Gathered& g) {
                return g.key[0] == key[0] && g.key[1] == key[1] && g.key[2] == key[2];
            });
            in[n] = static_cast<std::size_t>(found - cells.begin());
            if (found == cells.end()) {
                if (cells.size() == kRtGlowChainMost) {
                    return false;
                }
                cells.push_back({{key[0], key[1], key[2]}, 0u, {}, {}, {}, {}, 0.0f});
            }
            Gathered& g = cells[in[n]];
            for (unsigned r = 0; r < 3u; ++r) {
                g.sum[r] += places[n].world[r];
                g.own[r] += places[n].own[r];
            }
            ++g.count;
        }
        return true;
    };
    // Each cell's line: its main axis (the largest eigenvector of its vertices' covariance, by repeated multiplication from
    // the way to its farthest vertex), along the part's own axes, so a turning part's lines turn with it. Returns the
    // most a line-like cell bends.
    const auto lines = [&] {
        for (std::size_t n = 0; n < places.size(); ++n) {
            Gathered& g = cells[in[n]];
            float d[3], far2 = 0.0f;
            for (unsigned r = 0; r < 3u; ++r) {
                d[r] = places[n].mid[r] - static_cast<float>(g.own[r] / g.count);
                far2 += d[r] * d[r];
            }
            if (far2 > g.farthest * 1.001f) {  // (the first of equals, whatever the last bit)
                g.farthest = far2;
                std::copy_n(d, 3u, g.reach);
            }
        }
        std::vector<std::array<double, 6>> spread(cells.size());  // xx yy zz xy xz yz
        for (std::size_t n = 0; n < places.size(); ++n) {
            const Gathered& g = cells[in[n]];
            const double x = places[n].mid[0] - g.own[0] / g.count, y = places[n].mid[1] - g.own[1] / g.count,
                         z = places[n].mid[2] - g.own[2] / g.count;
            std::array<double, 6>& s = spread[in[n]];
            s = {s[0] + x * x, s[1] + y * y, s[2] + z * z, s[3] + x * y, s[4] + x * z, s[5] + y * z};
        }
        for (std::size_t c = 0; c < cells.size(); ++c) {
            const std::array<double, 6>& s = spread[c];
            double v[3] = {cells[c].reach[0], cells[c].reach[1], cells[c].reach[2]};
            for (int step = 0; step < 16; ++step) {
                const double w[3] = {s[0] * v[0] + s[3] * v[1] + s[4] * v[2], s[3] * v[0] + s[1] * v[1] + s[5] * v[2],
                                     s[4] * v[0] + s[5] * v[1] + s[2] * v[2]};
                const double size = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
                if (!(size > 1e-9)) {
                    break;
                }
                for (unsigned r = 0; r < 3u; ++r) {
                    v[r] = w[r] / size;
                }
            }
            const double size = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            for (unsigned r = 0; r < 3u; ++r) {
                cells[c].axis[r] = size > 1e-9 ? v[r] / size : 0.0;
            }
        }
        // Its bend: how far the middle half of its vertices stands off the two end quarters, across its line (a part as
        // thick as it is long, a flame or a lamp's glass, is no line and has none).
        struct Parts {
            double lo = 0.0, hi = 0.0, sum[2][3]{};
            std::uint32_t count[2]{};
        };
        std::vector<Parts> parts(cells.size());
        const auto along_line = [&](std::size_t n, double d[3]) {
            const Gathered& g = cells[in[n]];
            double on = 0.0;
            for (unsigned r = 0; r < 3u; ++r) {
                d[r] = places[n].mid[r] - g.own[r] / g.count;
                on += d[r] * g.axis[r];
            }
            return on;
        };
        for (std::size_t n = 0; n < places.size(); ++n) {
            double d[3];
            const double on = along_line(n, d);
            parts[in[n]].lo = std::min(parts[in[n]].lo, on);
            parts[in[n]].hi = std::max(parts[in[n]].hi, on);
        }
        for (std::size_t n = 0; n < places.size(); ++n) {
            double d[3];
            const double on = along_line(n, d);
            Parts& t = parts[in[n]];
            const unsigned end = std::fabs(on - 0.5 * (t.lo + t.hi)) > (t.hi - t.lo) / 4.0 ? 1u : 0u;
            for (unsigned r = 0; r < 3u; ++r) {
                t.sum[end][r] += d[r] - on * cells[in[n]].axis[r];
            }
            ++t.count[end];
        }
        double worst = 0.0;
        thin.assign(cells.size(), false);
        for (std::size_t c = 0; c < cells.size(); ++c) {
            const std::array<double, 6>& q = spread[c];
            const double* v = cells[c].axis;
            const double main = q[0] * v[0] * v[0] + q[1] * v[1] * v[1] + q[2] * v[2] * v[2] +
                                2.0 * (q[3] * v[0] * v[1] + q[4] * v[0] * v[2] + q[5] * v[1] * v[2]);
            const Parts& t = parts[c];
            thin[c] = (q[0] + q[1] + q[2]) - main <= 0.25 * main;
            if (t.count[0] == 0u || t.count[1] == 0u || !thin[c]) {
                continue;
            }
            double off2 = 0.0;
            for (unsigned r = 0; r < 3u; ++r) {
                const double off = t.sum[0][r] / t.count[0] - t.sum[1][r] / t.count[1];
                off2 += off * off;
            }
            worst = std::max(worst, off2);
        }
        return static_cast<float>(std::sqrt(worst));
    };
    // A hair past a whole number of cells, so a side that ends on a cell's edge does not make and lose a cell by its last bit.
    float cell = std::clamp(longest * 0.25f, kRtGlowChainNarrowest * 2.0f,
                            std::max(kRtGlowChainCell * 2.0f, longest / static_cast<float>(kRtGlowChainMost))) *
                 1.0005f;
    while (!gather(cell)) {
        cell *= 2.0f;
    }
    // Halved while a line bends (a ring's, a rail's about a corner), by the part's own measure: a growing part's links stay.
    for (float bend = lines(); bend > longest / 512.0f && cell > longest / 32.0f; bend = lines()) {
        if (!gather(cell * 0.5f)) {
            gather(cell);
            lines();
            break;
        }
        cell *= 0.5f;
    }
    std::vector<RtGlowLink> links(cells.size());
    for (std::size_t c = 0; c < cells.size(); ++c) {
        const Gathered& g = cells[c];
        RtGlowLink& link = links[c];
        for (unsigned r = 0; r < 3u; ++r) {
            link.at[r] = static_cast<float>(g.sum[r] / g.count);
            // own = place x along: the way in the world is rows x (axis / along).
            link.way[r] = 0.0f;
            for (unsigned a = 0; a < 3u; ++a) {
                link.way[r] += along[a] > 0.0f ? rows[r][a] * static_cast<float>(g.axis[a]) / along[a] : 0.0f;
            }
        }
        float size = std::sqrt(link.way[0] * link.way[0] + link.way[1] * link.way[1] + link.way[2] * link.way[2]);
        if (!(size > 1e-6f)) {  // a lone clump: from its nearest neighbour of another cell to the nearest on its other side
            float near_[2][3] = {};
            for (unsigned side = 0; side < 2u; ++side) {
                float nearest = INFINITY;
                for (std::size_t n = 0; n < places.size(); ++n) {
                    float d[3], far2 = 0.0f, back = 0.0f;
                    for (unsigned r = 0; r < 3u; ++r) {
                        d[r] = places[n].mid_world[r] - link.at[r];
                        far2 += d[r] * d[r];
                        back += d[r] * near_[0][r];
                    }
                    if (in[n] != c && far2 > 0.0f && far2 < nearest && (side == 0u || back < 0.0f)) {
                        nearest = far2;
                        std::copy_n(d, 3u, near_[side]);
                    }
                }
            }
            for (unsigned r = 0; r < 3u; ++r) {
                link.way[r] = near_[0][r] - near_[1][r];
            }
            size = std::sqrt(link.way[0] * link.way[0] + link.way[1] * link.way[1] + link.way[2] * link.way[2]);
        }
        for (unsigned r = 0; r < 3u; ++r) {
            link.way[r] = size > 1e-6f ? link.way[r] / size : (r == 0u ? 1.0f : 0.0f);
        }
        // Its ends: half way from its last clump's middle to the nearest of another cell that lies on past it, within a
        // sixth of the part's longest side (the mesh's own spacing: further off is a break), so two links meet at one place;
        // with none past it, its farthest vertex along the way.
        float ends[2] = {0.0f, 0.0f}, clump[2] = {0.0f, 0.0f};
        std::size_t end_at[2] = {places.size(), places.size()};
        bool out_seen = false;
        for (std::size_t n = 0; n < places.size(); ++n) {
            if (in[n] != c) {
                continue;
            }
            float on = 0.0f, mid = 0.0f;
            for (unsigned r = 0; r < 3u; ++r) {
                on += (places[n].world[r] - link.at[r]) * link.way[r];
                mid += (places[n].mid_world[r] - link.at[r]) * link.way[r];
            }
            for (unsigned e = 0; e < 2u; ++e) {
                const float out = e == 0u ? -on : on, middle = e == 0u ? -mid : mid;
                ends[e] = out_seen ? std::max(ends[e], out) : out;
                if (end_at[e] == places.size() || middle > clump[e]) {
                    clump[e] = middle;
                    end_at[e] = n;
                }
            }
            out_seen = true;
        }
        for (unsigned e = 0; e < 2u; ++e) {
            float nearest = longest * longest / 36.0f, on_past = -1.0f;
            for (std::size_t n = 0; n < places.size() && end_at[e] < places.size(); ++n) {
                float far2 = 0.0f, on = 0.0f;
                for (unsigned r = 0; r < 3u; ++r) {
                    const float d = places[n].mid_world[r] - places[end_at[e]].mid_world[r];
                    far2 += d * d;
                    on += d * (e == 0u ? -link.way[r] : link.way[r]);
                }
                if (in[n] != c && on > 0.0f && far2 < nearest) {
                    nearest = far2;
                    on_past = on;
                }
            }
            if (on_past >= 0.0f) {
                ends[e] = clump[e] + 0.5f * on_past;
            }
        }
        for (unsigned r = 0; r < 3u; ++r) {
            link.at[r] += link.way[r] * 0.5f * (ends[1] - ends[0]);
        }
        link.half = std::min(std::max(0.5f * (ends[1] + ends[0]), 0.0f), kRtSegmentMostHalf);
        link.half = link.half >= 1.0f ? link.half : 0.0f;
        link.radius = kRtGlowChainNarrowest;
    }
    // Its thickness: its vertices off its line, a line's from their clump's middle (a bend's sag is no thickness, and
    // softened by it each link of a ring lit by its own amount).
    for (std::size_t n = 0; n < places.size(); ++n) {
        RtGlowLink& link = links[in[n]];
        float d[3], on = 0.0f, far2 = 0.0f;
        for (unsigned r = 0; r < 3u; ++r) {
            d[r] = places[n].world[r] - (thin[in[n]] && link.half > 0.0f ? places[n].mid_world[r] : link.at[r]);
            on += d[r] * link.way[r];
            far2 += d[r] * d[r];
        }
        const float off2 = link.half > 0.0f ? std::max(far2 - on * on, 0.0f) : far2;
        link.radius = std::min(std::max(link.radius, std::sqrt(off2)), kRtGlowMostRadius);
    }
    rt_round_chain(links);
    return links;
}

std::vector<RtGlowLink> rt_ribbon_chain(const std::byte* vertices, std::uint32_t count, std::uint32_t stride, const std::uint32_t* indices,
                                        std::uint32_t index_count, const float (*rows)[4]) {
    constexpr std::uint32_t kMostPairs = 4096u;
    const std::uint32_t pairs = count / 2u;
    if (indices == nullptr || index_count < 3u || count % 2u != 0u || pairs < 2u || pairs > kMostPairs) {
        return {};
    }
    // Which pairs the triangles join: a strip's each to the next. Any other join is no ribbon's.
    std::vector<bool> joined(pairs, false);
    for (std::uint32_t t = 0; t + 2u < index_count; t += 3u) {
        const std::uint32_t a = indices[t], b = indices[t + 1u], c = indices[t + 2u];
        if (std::max({a, b, c}) >= count) {
            return {};
        }
        const std::uint32_t first = std::min({a, b, c}) / 2u, last = std::max({a, b, c}) / 2u;
        if (last > first + 1u) {
            return {};
        }
        if (last > first) {
            joined[first] = true;
        }
    }
    using Point = std::array<double, 3>;
    const auto apart = [](const Point& a, const Point& b) {
        const double d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
        return std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    };
    const auto corner = [&](std::uint32_t v) {
        float p[3];
        std::memcpy(p, vertices + std::size_t{v} * stride, sizeof(p));
        Point w;
        for (unsigned r = 0; r < 3u; ++r) {
            w[r] = double{rows[r][0]} * p[0] + double{rows[r][1]} * p[1] + double{rows[r][2]} * p[2] + rows[r][3];
        }
        return w;
    };
    struct Line {
        std::vector<Point> at;      // its posts' middles
        std::vector<double> width;  // the farthest corner from each
    };
    std::vector<Line> lines;
    double across = 0.0, length = 0.0;
    std::size_t spans = 0;
    for (std::uint32_t n = 0; n < pairs; ++n) {
        const Point a = corner(2u * n), b = corner(2u * n + 1u);
        const Point mid = {0.5 * (a[0] + b[0]), 0.5 * (a[1] + b[1]), 0.5 * (a[2] + b[2])};
        if (!std::isfinite(mid[0] + mid[1] + mid[2])) {
            return {};
        }
        if (n == 0u || !joined[n - 1u]) {
            lines.emplace_back();
        } else {
            length += apart(lines.back().at.back(), mid);
            ++spans;
        }
        lines.back().at.push_back(mid);
        lines.back().width.push_back(0.5 * apart(a, b));
        across += apart(a, b);
    }
    std::erase_if(lines, [](const Line& l) { return l.at.size() < 2u; });
    if (spans == 0u || lines.empty() || length / static_cast<double>(spans) < 0.75 * across / pairs) {
        return {};
    }
    // Strips that run beside one another, post by post within two spans, are one line at their middle: a wire's crossed planes, and the wires.
    const double beside = 2.0 * std::max(length / static_cast<double>(spans), across / pairs);
    std::vector<Line> whole;
    for (std::vector<bool> taken(lines.size(), false); std::find(taken.begin(), taken.end(), false) != taken.end();) {
        std::vector<std::size_t> group = {static_cast<std::size_t>(std::find(taken.begin(), taken.end(), false) - taken.begin())};
        taken[group[0]] = true;
        for (std::size_t g = 0; g < group.size(); ++g) {
            for (std::size_t o = 0; o < lines.size(); ++o) {
                const Line &one = lines[group[g]], &other = lines[o];
                bool near = !taken[o] && other.at.size() == one.at.size();
                for (std::size_t n = 0; near && n < one.at.size(); ++n) {
                    near = apart(one.at[n], other.at[n]) <= beside;
                }
                if (near) {
                    taken[o] = true;
                    group.push_back(o);
                }
            }
        }
        Line sum;
        sum.at.assign(lines[group[0]].at.size(), Point{});
        sum.width.assign(sum.at.size(), 0.0);
        for (std::size_t n = 0; n < sum.at.size(); ++n) {
            for (const std::size_t g : group) {
                for (unsigned r = 0; r < 3u; ++r) {
                    sum.at[n][r] += lines[g].at[n][r] / static_cast<double>(group.size());
                }
            }
            for (const std::size_t g : group) {
                sum.width[n] = std::max(sum.width[n], apart(sum.at[n], lines[g].at[n]) + lines[g].width[n]);
            }
        }
        whole.push_back(std::move(sum));
    }
    std::size_t together = 1u;  // spans a link
    const auto links_of = [&](std::size_t by) {
        std::size_t links = 0;
        for (const Line& l : whole) {
            links += (l.at.size() - 1u + by - 1u) / by;
        }
        return links;
    };
    while (links_of(together) > kRtGlowChainMost) {
        if (together > kMostPairs) {
            return {};  // more lines than links
        }
        ++together;
    }
    std::vector<RtGlowLink> links;
    for (const Line& l : whole) {
        const std::size_t last = l.at.size() - 1u;
        for (std::size_t from = 0; from < last; from += together) {
            const std::size_t to = std::min(from + together, last);
            double run = 0.0, mid[3]{}, thick = 0.0;
            for (std::size_t n = from; n < to; ++n) {
                const double span = apart(l.at[n], l.at[n + 1u]);
                run += span;
                for (unsigned r = 0; r < 3u; ++r) {
                    mid[r] += span * 0.5 * (l.at[n][r] + l.at[n + 1u][r]);
                }
                thick = std::max({thick, l.width[n], l.width[n + 1u]});
            }
            const double chord = apart(l.at[from], l.at[to]);
            if (!(run > 1.0) || !(chord > 1e-3 * run)) {
                continue;  // posts in one place (a moving rail's past its end)
            }
            RtGlowLink link{};
            for (unsigned r = 0; r < 3u; ++r) {
                link.at[r] = static_cast<float>(mid[r] / run);
                link.way[r] = static_cast<float>((l.at[to][r] - l.at[from][r]) / chord);
            }
            link.half = std::min(static_cast<float>(0.5 * run), kRtSegmentMostHalf);
            link.radius = std::clamp(static_cast<float>(thick), kRtGlowChainNarrowest, kRtGlowMostRadius);
            links.push_back(link);
        }
    }
    return links;
}

std::vector<float> rt_glow_chain_lengths(const std::vector<RtGlowLink>& chain) {
    std::vector<float> at(chain.size() * 3u), size(chain.size());
    for (std::size_t c = 0; c < chain.size(); ++c) {
        std::copy_n(chain[c].at, 3u, at.data() + c * 3u);
        size[c] = chain[c].half > 0.0f ? chain[c].half : chain[c].radius;
    }
    std::vector<float> lengths = rt_chain_lengths(at.data(), size.data(), chain.size());
    for (std::size_t c = 0; c < chain.size(); ++c) {
        lengths[c] = std::max(lengths[c], 2.0f * size[c]);
    }
    return lengths;
}

void rt_join_segments(std::vector<RtSegment>& segments, std::size_t first) {
    const std::size_t count = segments.size() - first, leaves = std::bit_ceil(std::max<std::size_t>(count, 1u));
    segments.resize(first + count + leaves - 1u);
    const RtSegment* const pieces = segments.data() + first;
    for (std::size_t joint = 1u; joint < leaves; ++joint) {
        const int row = std::bit_width(joint) - 1;
        const std::size_t across = leaves >> row, from = (joint - (std::size_t{1u} << row)) * across, until = std::min(from + across, count);
        if (from >= until) {
            continue;  // no piece under it: no walk comes here
        }
        RtSegment whole;
        for (std::size_t n = from; n < until; ++n) {
            whole.share += pieces[n].share;
        }
        const float each = whole.share > 0.0f ? 1.0f / whole.share : 0.0f;
        for (std::size_t n = from; n < until; ++n) {
            for (unsigned a = 0; a < 3u; ++a) {
                whole.middle[a] += pieces[n].middle[a] * pieces[n].share * each;
            }
        }
        // Its way: from its first piece's middle to its last's; a closed ring's is any.
        float way[3], size = 0.0f;
        for (unsigned a = 0; a < 3u; ++a) {
            way[a] = pieces[until - 1u].middle[a] - pieces[from].middle[a];
            size += way[a] * way[a];
        }
        size = std::sqrt(size);
        const bool apart = size > pieces[from].half;
        float spread = 0.0f;
        for (unsigned a = 0; a < 3u; ++a) {
            way[a] = apart ? way[a] / size : pieces[from].way[a];
        }
        const auto along = [&](const float (&v)[3]) { return v[0] * way[0] + v[1] * way[1] + v[2] * way[2]; };
        for (std::size_t n = from; n < until; ++n) {
            const float off = along(pieces[n].middle) - along(whole.middle), half = along(pieces[n].way) * pieces[n].half;
            spread += (off * off + half * half / 3.0f) * pieces[n].share * each;
        }
        whole.half = std::max(std::sqrt(3.0f * spread), 1.0f);
        float before = 0.0f, stray2 = 0.0f;
        for (std::size_t n = from; n < until; ++n) {
            const float turned = along(pieces[n].way) < 0.0f ? -pieces[n].half : pieces[n].half;
            for (const float end : {-1.0f, 1.0f}) {
                const float at = (2.0f * (before + (end > 0.0f ? pieces[n].share * each : 0.0f)) - 1.0f) * whole.half;
                float away2 = 0.0f;
                for (unsigned a = 0; a < 3u; ++a) {
                    const float off = pieces[n].middle[a] + pieces[n].way[a] * turned * end - whole.middle[a] - way[a] * at;
                    away2 += off * off;
                }
                stray2 = std::max(stray2, away2);
            }
            before += pieces[n].share * each;
        }
        for (unsigned a = 0; a < 3u; ++a) {
            whole.way[a] = way[a] * (1.0f + std::sqrt(stray2));
        }
        segments[first + count + joint - 1u] = whole;
    }
}

float rt_lay_strand(RtLamp& lamp, const std::vector<RtGlowLink>& chain) {
    if (chain.empty()) {
        return 0.0f;
    }
    const std::vector<float> lengths = rt_glow_chain_lengths(chain);
    float length = 0.0f, thick = 0.0f, lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
    for (std::size_t c = 0; c < chain.size(); ++c) {
        length += lengths[c];
        thick += lengths[c] * chain[c].radius;
        for (unsigned a = 0; a < 3u; ++a) {
            const float half = std::fabs(chain[c].way[a]) * chain[c].half;
            lo[a] = std::min(lo[a], chain[c].at[a] - half);
            hi[a] = std::max(hi[a], chain[c].at[a] + half);
        }
    }
    if (!(length > 0.0f) || !std::isfinite(length + thick)) {
        return 0.0f;
    }
    for (unsigned a = 0; a < 3u; ++a) {
        lamp.position[a] = 0.5f * (lo[a] + hi[a]);
    }
    lamp.radius = thick / length;
    if (chain.size() == 1u && chain[0].half < 1.0f) {
        lamp.kind = 1u;
        return length;
    }
    auto strand = std::make_shared<std::vector<RtSegment>>(chain.size());
    lamp.bound = 0.0f;
    for (std::size_t c = 0; c < chain.size(); ++c) {
        RtSegment& s = (*strand)[c];
        std::copy_n(chain[c].at, 3u, s.middle);
        std::copy_n(chain[c].way, 3u, s.way);
        s.half = std::max(chain[c].half, 1.0f);  // (a round link: a line of no length is a lamp)
        s.share = lengths[c] / length;
        float ends[2] = {};
        for (unsigned a = 0; a < 3u; ++a) {
            const float to = s.middle[a] - lamp.position[a];
            ends[0] += (to - s.way[a] * s.half) * (to - s.way[a] * s.half);
            ends[1] += (to + s.way[a] * s.half) * (to + s.way[a] * s.half);
        }
        lamp.bound = std::max(lamp.bound, std::sqrt(std::max(ends[0], ends[1])));
    }
    lamp.strand = std::move(strand);
    lamp.kind = kRtEmitterStrand;
    return length;
}

bool rt_beam_has_body(const RtLamp& beam, const RtLamp& body) noexcept {
    if (beam.kind != kRtEmitterBeam || body.kind != kRtEmitterStrand || body.strand == nullptr) {
        return false;
    }
    const float length = 0.5f * beam.reach;
    float inside = 0.0f;
    for (const RtSegment& s : *body.strand) {
        float to[3], along = 0.0f, way = 0.0f;
        for (unsigned a = 0; a < 3u; ++a) {
            to[a] = s.middle[a] - beam.position[a];
            along += to[a] * beam.direction[a];
            way += s.way[a] * beam.direction[a];
        }
        float off2 = 0.0f;
        for (unsigned a = 0; a < 3u; ++a) {
            off2 += (to[a] - along * beam.direction[a]) * (to[a] - along * beam.direction[a]);
        }
        if (along >= 0.0f && along <= length && off2 <= beam.radius * beam.radius) {
            inside += 2.0f * s.half * std::fabs(way);
        }
    }
    return inside >= 0.5f * length;
}

void rt_keep_panes(std::vector<RtLamp>& panes, std::size_t most, const float world_from_eye[3][4]) {
    const auto score = [&](const RtLamp& lamp) { return rt_lamp_score(lamp, world_from_eye); };
    double all = 0.0, kept = 0.0, candela = 0.0, whole = 0.0;
    for (const RtLamp& lamp : panes) {
        all += double{score(lamp)};
    }
    rt_keep_strongest(panes, most, score);
    for (const RtLamp& lamp : panes) {
        kept += double{score(lamp)};
        candela += double{lamp.candela};
    }
    const double rest = std::max(all - kept, 0.0);  // what the others would light at the eye
    for (RtLamp& lamp : panes) {
        const double own = double{score(lamp)};
        lamp.candela = own > 0.0 && candela > 0.0 ? static_cast<float>(lamp.candela * (1.0 + rest * (lamp.candela / candela) / own)) : lamp.candela;
        whole += double{lamp.candela};
    }
    for (RtLamp& lamp : panes) {
        lamp.whole = static_cast<float>(whole);
    }
}

bool rt_place_pane(RtLamp& lamp, const RtGlowPane& pane, const float (*rows)[4], float luminance) noexcept {
    float at[3], way[3], scale2 = 0.0f, length2 = 0.0f;
    for (unsigned r = 0; r < 3u; ++r) {
        at[r] = rows[r][0] * pane.at[0] + rows[r][1] * pane.at[1] + rows[r][2] * pane.at[2] + rows[r][3];
        way[r] = rows[r][0] * pane.way[0] + rows[r][1] * pane.way[1] + rows[r][2] * pane.way[2];
        scale2 += (rows[r][0] * rows[r][0] + rows[r][1] * rows[r][1] + rows[r][2] * rows[r][2]) / 3.0f;
        length2 += way[r] * way[r];
    }
    const float candela = luminance * pane.area * scale2 / (kRtUnitsPerMetre * kRtUnitsPerMetre);
    if (!std::isfinite(at[0] + at[1] + at[2] + length2 + candela) || !(length2 > 1e-12f) || !(candela > 0.0f)) {
        return false;
    }
    for (unsigned r = 0; r < 3u; ++r) {
        lamp.position[r] = at[r];
        lamp.direction[r] = way[r] / std::sqrt(length2);
    }
    lamp.radius = pane.radius * std::sqrt(scale2);
    lamp.candela = candela;
    lamp.kind = 1u;
    lamp.disc = true;
    lamp.both_sides = pane.both_sides;
    return true;
}

bool rt_sphere_in_view(const float at[3], float radius, const float eye_from_world[3][4], const float ray[4]) noexcept {
    float e[3];
    for (unsigned r = 0; r < 3u; ++r) {
        e[r] = eye_from_world[r][0] * at[0] + eye_from_world[r][1] * at[1] + eye_from_world[r][2] * at[2] + eye_from_world[r][3];
    }
    const float across = std::fabs(ray[1]), up = std::fabs(ray[3]);
    if (!std::isfinite(e[0] + e[1] + e[2] + across + up + radius) || e[2] > radius) {
        return false;  // behind the eye
    }
    return std::fabs(e[0]) + across * e[2] <= radius * std::sqrt(1.0f + across * across) &&
           std::fabs(e[1]) + up * e[2] <= radius * std::sqrt(1.0f + up * up);
}

void rt_landmark_hue(const float seen[3], float light[3]) noexcept {
    const float most = std::max({seen[0], seen[1], seen[2]});
    for (unsigned c = 0; c < 3u; ++c) {
        light[c] = most > 0.0f && std::isfinite(most) ? 1.0f - kRtLandmarkHue * (1.0f - std::max(seen[c], 0.0f) / most) : 1.0f;
    }
}

bool rt_landmark_light(std::vector<RtLamp>& lamps, const RtLandmarkLight& drawn, RtLandmarkLight& last) {
    if (std::none_of(lamps.begin(), lamps.end(), [](const RtLamp& lamp) { return lamp.macro; })) {
        last = {};
        return false;
    }
    if (drawn.known || drawn.stage != last.stage || drawn.step < last.step) {
        last = drawn;
    }
    last.step = drawn.step;
    if (!last.known) {
        return false;
    }
    for (RtLamp& lamp : lamps) {
        if (lamp.macro) {
            std::copy_n(last.colour, 3u, lamp.colour);
            std::copy_n(last.body, 3u, lamp.position);
            lamp.radius = last.body[3];
            lamp.candela = last.candela;
        }
    }
    return true;
}

std::uint32_t rt_hold_unseen_lamps(const std::vector<RtLamp>& drawn, std::vector<RtHeldLamp>& held, std::uint32_t now,
                                   const float eye_from_world[3][4], const float ray[4], std::vector<RtLamp>& unseen) {
    std::vector<std::uint64_t> ids;
    ids.reserve(drawn.size());
    for (const RtLamp& lamp : drawn) {
        ids.push_back(lamp.id);
    }
    std::sort(ids.begin(), ids.end());
    std::vector<RtHeldLamp> kept;
    kept.reserve(held.size() + drawn.size());
    std::uint32_t added = 0u;
    for (const RtHeldLamp& h : held) {
        const std::uint32_t age = now - h.seen;
        if (std::binary_search(ids.begin(), ids.end(), h.lamp.id) || age >= kRtUnseenLampSteps ||
            rt_sphere_in_view(h.lamp.position, h.lamp.radius + h.lamp.bound, eye_from_world, ray)) {
            continue;  // drawn again (its new place is below), held its longest, or gone where the eye sees
        }
        RtLamp lamp = h.lamp;
        if (age > kRtUnseenLampSteps - kRtUnseenLampFade) {
            lamp.candela *= static_cast<float>(kRtUnseenLampSteps - age) / static_cast<float>(kRtUnseenLampFade);
        }
        unseen.push_back(lamp);
        kept.push_back(h);
        ++added;
    }
    for (const RtLamp& lamp : drawn) {
        kept.push_back({lamp, now});
    }
    if (kept.size() > kRtUnseenLampsMost) {  // the longest unseen go first
        std::stable_sort(kept.begin(), kept.end(), [now](const RtHeldLamp& a, const RtHeldLamp& b) { return now - a.seen < now - b.seen; });
        kept.resize(kRtUnseenLampsMost);
    }
    held = std::move(kept);
    return added;
}

std::uint32_t rt_steady_lamps(std::vector<RtLamp>& lamps, std::vector<RtSteadyLamp>& steady, std::uint32_t steps) {
    const float keep = std::exp(-static_cast<float>(steps) / kRtEffectLightSteps);
    // A lamp met in a picture between two steps begins with its first step's share: at none it was not listed until the
    // next step, and the pictures before it had the effect with no light.
    const float begins = 1.0f - std::exp(-static_cast<float>(std::max(steps, 1u)) / kRtEffectLightSteps);
    std::vector<std::pair<std::uint64_t, std::size_t>> drawn;
    drawn.reserve(lamps.size());
    for (std::size_t n = 0; n < lamps.size(); ++n) {
        drawn.push_back({lamps[n].id, n});
    }
    std::sort(drawn.begin(), drawn.end());
    std::vector<bool> known(lamps.size(), false);
    std::vector<RtSteadyLamp> next;
    next.reserve(steady.size() + lamps.size());
    std::uint32_t fading = 0u;
    for (const RtSteadyLamp& was : steady) {
        RtSteadyLamp now = was;
        float target = 0.0f;
        for (auto at = std::lower_bound(drawn.begin(), drawn.end(), std::make_pair(was.lamp.id, std::size_t{0}));
             at != drawn.end() && at->first == was.lamp.id; ++at) {
            if (!known[at->second]) {  // two of one name: each its own, in order
                known[at->second] = true;
                now.lamp = lamps[at->second];
                target = lamps[at->second].candela;
                break;
            }
        }
        now.candela = target + (was.candela - target) * keep;
        if (target == 0.0f) {
            if (!(now.candela > kRtEffectLightGone * std::max(was.lamp.candela, 1e-3f))) {
                continue;  // faded out
            }
            ++fading;
        }
        next.push_back(now);
    }
    for (std::size_t n = 0; n < lamps.size(); ++n) {
        if (!known[n]) {
            next.push_back({lamps[n], lamps[n].candela * begins});
        }
    }
    lamps.clear();
    for (const RtSteadyLamp& e : next) {
        if (e.candela > 0.0f) {
            lamps.push_back(e.lamp);
            lamps.back().candela = e.candela;
        }
    }
    steady = std::move(next);
    return fading;
}

}  // namespace galaxy::render::core
