// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/pbr/celestial.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace galaxy::pbr {
namespace {

bool finite(float3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool unit(float3 v) { return finite(v) && std::fabs(dot(v, v) - 1.0f) < 1e-3f; }
bool light(float3 v) { return finite(v) && v.x >= 0.0f && v.y >= 0.0f && v.z >= 0.0f; }
bool size(float radians) { return radians > 0.0f && radians < 1.5707964f; }
bool eye(float low, float high) { return std::isfinite(high) && low > 0.0f && low <= high; }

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

const char* celestial_fault(const Celestial& c, std::uint32_t skies) {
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
    if (std::count_if(c.bodies().begin(), c.bodies().end(), [](const CelestialBody& b) { return is_sun(b.kind); }) > 1) {
        return "more than one sun";
    }
    for (const CelestialPortal& p : c.portals()) {
        if (!unit(p.toward) || !size(p.angular_radius) || !light(p.illuminance)) {
            return "a portal with no direction, size or light";
        }
    }
    for (const CelestialPhase& p : c.phases()) {
        if (p.id == 0 || !light(p.light) || !(std::isfinite(p.sky) && p.sky >= 0.0f) || !eye(p.exposure_low, p.exposure_high)) {
            return "a phase with no number, light or exposure";
        }
    }
    if (!eye(c.exposure_low, c.exposure_high) || !(std::isfinite(c.sky_scale) && c.sky_scale >= 0.0f)) {
        return "no exposure";
    }
    if (c.sky_radiance != kNoSky && c.sky_radiance >= skies) {
        return "a sky the pak does not hold";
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

std::uint32_t sun_of(const Celestial& stage) {
    for (std::uint32_t k = 0; k < std::min(stage.body_count, Celestial::kBodies); ++k) {
        if (is_sun(stage.body[k].kind)) {
            return k;
        }
    }
    return kNoSun;
}

namespace {
bool fills_the_sky(CelestialKind kind) {
    return kind == CelestialKind::PlanetShine || kind == CelestialKind::LavaSun || kind == CelestialKind::GalaxyCore;
}
// Rec.709's luminance.
float light_of(const CelestialBody& b) { return 0.2126f * b.illuminance.x + 0.7152f * b.illuminance.y + 0.0722f * b.illuminance.z; }
}  // namespace

std::uint32_t opposite_of(const Celestial& stage, std::uint32_t key) {
    constexpr float kAcross = -0.9961947f;  // cos 175 degrees
    const std::uint32_t bodies = std::min(stage.body_count, Celestial::kBodies);
    if (key >= bodies || !fills_the_sky(stage.body[key].kind)) {
        return kNoSun;
    }
    for (std::uint32_t k = 0; k < bodies; ++k) {
        const CelestialBody& b = stage.body[k];
        if (k != key && fills_the_sky(b.kind) && light_of(b) > 0.0f && dot(b.toward, stage.body[key].toward) < kAcross) {
            return k;
        }
    }
    return kNoSun;
}

std::uint32_t key_of(const Celestial& stage) {
    if (const std::uint32_t sun = sun_of(stage); sun != kNoSun) {
        return sun;
    }
    std::uint32_t found = kNoSun;
    float most = 0.0f;
    for (std::uint32_t k = 0; k < std::min(stage.body_count, Celestial::kBodies); ++k) {
        const CelestialBody& b = stage.body[k];
        if (!fills_the_sky(b.kind)) {
            continue;
        }
        const float light = light_of(b);  // the first of two alike
        if (std::isfinite(light) && light > most) {
            most = light;
            found = k;
        }
    }
    return found;
}

std::optional<StageLight> StageLight::resolve(const Celestial& stage, const StageSky& sky, std::string& why) {
    if (const char* what = celestial_fault(stage, stage.sky_radiance == kNoSky ? 0 : stage.sky_radiance + 1)) {
        why = what;
        return std::nullopt;
    }
    if (sky.sun != sun_of(stage)) {
        why = "its sun is not the one it names";
        return std::nullopt;
    }
    StageLight out;
    if (sky.sun != kNoSun) {
        const CelestialBody& body = stage.body[sky.sun];
        out.sun_ = {body.toward, body.angular_radius, body.illuminance, sky.sun, body.kind};
    }
    if (const std::uint32_t key = key_of(stage); key != kNoSun) {
        const CelestialBody& body = stage.body[key];
        out.key_ = {body.toward, body.angular_radius, body.illuminance, key, body.kind, opposite_of(stage, key) != kNoSun};
    }
    out.air_low_ = sky.air_low;
    out.air_high_ = sky.air_high;
    out.air_density_ = sky.air_density;
    return out;
}

AirGrade StageLight::air(const AreaLight& area, float inside) const {
    // A number that is none (a mod's area) asks for nothing.
    const auto held = [](float v, float low, float high) { return std::isfinite(v) ? std::clamp(v, low, high) : 1.0f; };
    const float t = std::isfinite(inside) ? saturate(inside) : 0.0f;
    const float3 tint{held(area.tint.x, air_low_.x, air_high_.x), held(area.tint.y, air_low_.y, air_high_.y), held(area.tint.z, air_low_.z, air_high_.z)};
    return {lerp(float3(1.0f, 1.0f, 1.0f), tint, t), lerp(1.0f, held(area.density, 0.0f, air_density_), t)};
}

const char* StageLight::fault(std::span<const float3> taken) const {
    for (const float3& way : taken) {
        const float3 off = way - sun_.toward;
        if (!(dot(off, off) < 1e-8f)) {
            return "a pass has another way to the sun than the stage's record";
        }
    }
    return nullptr;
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

}  // namespace galaxy::pbr
