// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/pbr/celestial.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace galaxy::pbr {
namespace {

constexpr std::uint32_t kVersion = 1;
constexpr std::size_t kName = 32;
constexpr std::uint32_t kStagesMost = 4096;

std::uint32_t word_at(std::span<const std::byte> bytes, std::size_t at) {
    std::uint32_t v = 0;
    std::memcpy(&v, bytes.data() + at, sizeof v);
    return v;
}

// A name in its cell: up to the first zero, which must be there.
std::optional<std::string> name_at(std::span<const std::byte> bytes, std::size_t at) {
    const char* text = reinterpret_cast<const char*>(bytes.data() + at);
    const void* end = std::memchr(text, 0, kName);
    if (end == nullptr || end == text) {
        return std::nullopt;
    }
    return std::string(text, static_cast<const char*>(end));
}

bool finite(float3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool unit(float3 v) { return finite(v) && std::fabs(dot(v, v) - 1.0f) < 1e-3f; }
bool light(float3 v) { return finite(v) && v.x >= 0.0f && v.y >= 0.0f && v.z >= 0.0f; }
bool size(float radians) { return radians > 0.0f && radians < 1.5707964f; }
bool eye(float low, float high) { return std::isfinite(high) && low > 0.0f && low <= high; }

// What is wrong with a record; null: nothing.
const char* fault(const Celestial& c, std::uint32_t skies) {
    if (c.body_count > Celestial::kBodies || c.portal_count > Celestial::kPortals || c.phase_count > Celestial::kPhases) {
        return "more bodies, portals or phases than a record holds";
    }
    for (const CelestialBody& b : c.bodies()) {
        if (!unit(b.toward) || !size(b.angular_radius) || !light(b.illuminance)) {
            return "a body with no direction, size or light";
        }
        if (static_cast<std::uint32_t>(b.kind) > static_cast<std::uint32_t>(CelestialKind::AuthoredSkySun)) {
            return "a body of an unknown kind";
        }
    }
    for (const CelestialPortal& p : c.portals()) {
        if (!unit(p.toward) || !size(p.angular_radius) || !light(p.illuminance)) {
            return "a portal with no direction, size or light";
        }
    }
    for (const CelestialPhase& p : c.phases()) {
        if (p.id == 0 || !light(p.light) || !(p.sky >= 0.0f) || !eye(p.exposure_low, p.exposure_high)) {
            return "a phase with no number, light or exposure";
        }
    }
    if (!eye(c.exposure_low, c.exposure_high) || !(c.sky_scale >= 0.0f)) {
        return "no exposure";
    }
    if (c.sky_radiance != kNoSky && c.sky_radiance >= skies) {
        return "a sky the file does not hold";
    }
    if (c.interior() ? c.body_count != 0 : c.body_count == 0) {
        return "a room with a sun, or a stage with none";
    }
    for (int k = 0; k < 3; ++k) {
        const float4& row = c.sky_rotation[k];
        if (!unit({row.x, row.y, row.z})) {
            return "a sky that is not turned but bent";
        }
    }
    return nullptr;
}

float3 row(const float4& r) { return {r.x, r.y, r.z}; }

}  // namespace

float3 sky_to_stage(const Celestial& stage, float3 in_sky) {
    const float4* r = stage.sky_rotation;
    return {dot(row(r[0]), in_sky), dot(row(r[1]), in_sky), dot(row(r[2]), in_sky)};
}

float3 stage_to_sky(const Celestial& stage, float3 in_stage) {
    const float4* r = stage.sky_rotation;
    return row(r[0]) * in_stage.x + row(r[1]) * in_stage.y + row(r[2]) * in_stage.z;
}

std::optional<CelestialFile> CelestialFile::read(std::span<const std::byte> bytes, std::string& why) {
    if (bytes.size() < 16 || std::memcmp(bytes.data(), "NCEL", 4) != 0) {
        why = "not a file of celestial records";
        return std::nullopt;
    }
    if (const std::uint32_t version = word_at(bytes, 4); version != kVersion) {
        why = "celestial records of version " + std::to_string(version) + ", this game reads " + std::to_string(kVersion);
        return std::nullopt;
    }
    const std::uint32_t stages = word_at(bytes, 8), skies = word_at(bytes, 12);
    if (stages > kStagesMost || skies > kStagesMost ||
        bytes.size() != 16 + std::size_t{skies} * kName + std::size_t{stages} * (kName + sizeof(Celestial))) {
        why = "the file is not as long as its records";
        return std::nullopt;
    }
    CelestialFile out;
    std::size_t at = 16;
    for (std::uint32_t n = 0; n < skies; ++n, at += kName) {
        std::optional<std::string> name = name_at(bytes, at);
        if (!name) {
            why = "sky " + std::to_string(n) + " has no name";
            return std::nullopt;
        }
        out.skies_.push_back(std::move(*name));
    }
    for (std::uint32_t n = 0; n < stages; ++n, at += kName + sizeof(Celestial)) {
        std::optional<std::string> name = name_at(bytes, at);
        if (!name || out.stage(*name) != nullptr) {
            why = "stage " + std::to_string(n) + " has no name of its own";
            return std::nullopt;
        }
        Named one{std::move(*name), {}};
        std::memcpy(static_cast<void*>(&one.record), bytes.data() + at + kName, sizeof(Celestial));
        if (const char* what = fault(one.record, skies)) {
            why = one.name + ": " + what;
            return std::nullopt;
        }
        out.stages_.push_back(std::move(one));
    }
    return out;
}

const Celestial* CelestialFile::stage(std::string_view name) const {
    const auto at = std::find_if(stages_.begin(), stages_.end(), [name](const Named& s) { return s.name == name; });
    return at == stages_.end() ? nullptr : &at->record;
}

std::string_view CelestialFile::sky_name(std::uint32_t sky) const {
    return sky < skies_.size() ? std::string_view(skies_[sky]) : std::string_view();
}

void CelestialState::load(const Celestial& record) {
    record_ = record;
    to_ = CelestialPhase{{1.0f, 1.0f, 1.0f}, 1.0f, record.exposure_low, record.exposure_high, 0, 0};
    from_ = to_;
    time_ = length_ = 0.0f;
}

bool CelestialState::set_phase(std::uint32_t id, float seconds) {
    CelestialPhase next{{1.0f, 1.0f, 1.0f}, 1.0f, record_.exposure_low, record_.exposure_high, 0, 0};
    if (id != 0) {
        const std::span<const CelestialPhase> list = record_.phases();
        const auto at = std::find_if(list.begin(), list.end(), [id](const CelestialPhase& p) { return p.id == id; });
        if (at == list.end()) {
            return false;
        }
        next = *at;
    }
    // From where it is, in the middle of another change or not.
    from_ = now();
    to_ = next;
    time_ = 0.0f;
    length_ = seconds > 0.0f ? seconds : 0.0f;
    return true;
}

void CelestialState::advance(float seconds) { time_ = std::min(time_ + std::max(seconds, 0.0f), length_); }

CelestialPhase CelestialState::now() const {
    if (settled()) {
        return to_;
    }
    const float x = time_ / length_;
    const float t = x * x * (3.0f - 2.0f * x);
    return {lerp(from_.light, to_.light, t),
            lerp(from_.sky, to_.sky, t),
            lerp(from_.exposure_low, to_.exposure_low, t),
            lerp(from_.exposure_high, to_.exposure_high, t),
            to_.id,
            0};
}

float3 CelestialState::illuminance(std::uint32_t body) const {
    return body < record_.body_count ? record_.body[body].illuminance * now().light : float3{};
}
float CelestialState::sky_scale() const { return record_.sky_scale * now().sky; }
float CelestialState::exposure_low() const { return now().exposure_low; }
float CelestialState::exposure_high() const { return now().exposure_high; }

std::optional<SkyCube> SkyCube::read(std::span<const std::byte> bytes, std::string& why) {
    constexpr std::size_t kHead = 32;
    constexpr std::size_t kCells = std::size_t{6} * kStarCells * kStarCells;
    if (bytes.size() < kHead || std::memcmp(bytes.data(), "NSKY", 4) != 0 || word_at(bytes, 4) != kVersion) {
        why = "not a sky this game reads";
        return std::nullopt;
    }
    if (reinterpret_cast<std::uintptr_t>(bytes.data()) % alignof(std::uint32_t) != 0) {
        why = "the sky does not start at a word";
        return std::nullopt;
    }
    SkyCube out;
    out.side = word_at(bytes, 8);
    const std::size_t stars = word_at(bytes, 12);
    if (out.side == 0 || out.side > 4096) {
        why = "a sky of no size";
        return std::nullopt;
    }
    const std::size_t texels = std::size_t{6} * out.side * out.side;
    const std::size_t mask = (texels / 8 + (texels % 8 != 0) + 3) / 4 * 4;
    if (bytes.size() != kHead + texels * 4 + mask + kCells * sizeof(Cell) + stars * sizeof(Star)) {
        why = "the sky is not as long as its parts";
        return std::nullopt;
    }
    std::memcpy(static_cast<void*>(&out.fill), bytes.data() + 16, sizeof out.fill);
    const std::byte* at = bytes.data() + kHead;
    out.light = {reinterpret_cast<const std::uint32_t*>(at), texels};
    at += texels * 4;
    out.bodies = {reinterpret_cast<const std::uint8_t*>(at), mask};
    at += mask;
    out.cells = {reinterpret_cast<const Cell*>(at), kCells};
    at += kCells * sizeof(Cell);
    out.stars = {reinterpret_cast<const Star*>(at), stars};
    for (const Cell& c : out.cells) {
        if (c.first > stars || c.count > stars - c.first) {
            why = "a cell of stars the sky does not hold";
            return std::nullopt;
        }
    }
    return out;
}

}  // namespace galaxy::pbr
