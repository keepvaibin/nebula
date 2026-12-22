// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The water's per-frame decisions (water_plan.h; audit 03 §11.5 R1, §11.7 O1, O3, O4, O5, O9, O10).
#include "galaxy/render/water/water_plan.h"

#include <algorithm>
#include <cmath>

namespace galaxy::render::water {
namespace {

Plane plane_of(float a, float b, float c, float d) {
    const float l = std::sqrt(a * a + b * b + c * c);
    if (l <= 0.0f) {
        return {};
    }
    return {{a / l, b / l, c / l}, d / l};
}

struct Local {
    float u = 0.0f;  // along side
    float v = 0.0f;  // along up
    float w = 0.0f;  // along front
};
Local local_of(const FluidBodyDesc& b, Vec3 p) {
    const Vec3 d = p - b.origin;
    return {dot(d, b.side), dot(d, b.up), dot(d, b.front)};
}

bool sphere_kind(FluidBodyKind k) {
    return k == FluidBodyKind::Sphere || k == FluidBodyKind::AreaSphere || k == FluidBodyKind::Globe;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// O10.

Frustum Frustum::from_view_projection(const std::array<float, 16>& m) noexcept {
    const auto row = [&](int r, int c) { return m[static_cast<std::size_t>(r * 4 + c)]; };
    Frustum f;
    // Gribb-Hartmann, clip = M p, D3D depth 0..1: -w <= x <= w, -w <= y <= w, 0 <= z <= w.
    f.planes[0] = plane_of(row(3, 0) + row(0, 0), row(3, 1) + row(0, 1), row(3, 2) + row(0, 2), row(3, 3) + row(0, 3));
    f.planes[1] = plane_of(row(3, 0) - row(0, 0), row(3, 1) - row(0, 1), row(3, 2) - row(0, 2), row(3, 3) - row(0, 3));
    f.planes[2] = plane_of(row(3, 0) + row(1, 0), row(3, 1) + row(1, 1), row(3, 2) + row(1, 2), row(3, 3) + row(1, 3));
    f.planes[3] = plane_of(row(3, 0) - row(1, 0), row(3, 1) - row(1, 1), row(3, 2) - row(1, 2), row(3, 3) - row(1, 3));
    f.planes[4] = plane_of(row(2, 0), row(2, 1), row(2, 2), row(2, 3));
    f.planes[5] = plane_of(row(3, 0) - row(2, 0), row(3, 1) - row(2, 1), row(3, 2) - row(2, 2), row(3, 3) - row(2, 3));
    return f;
}

bool Frustum::intersects_sphere(Vec3 centre, float radius) const noexcept {
    for (const Plane& p : planes) {
        if (dot(p.n, centre) + p.d < -radius) {
            return false;
        }
    }
    return true;
}

float WaterView::pixels_per_radian() const noexcept {
    return viewport_height / (2.0f * std::tan(0.5f * fov_y));
}

Vec3 body_surface(const FluidBodyDesc& b) noexcept {
    const bool raised = b.kind == FluidBodyKind::AreaBox || b.kind == FluidBodyKind::AreaCylinder || b.kind == FluidBodyKind::Pool;
    return raised ? b.origin + b.up * b.size.y : b.origin;
}

BodyBounds body_bounds(const FluidBodyDesc& b) noexcept {
    const float margin = b.base_amplitude;
    switch (b.kind) {
    case FluidBodyKind::Sphere:
    case FluidBodyKind::AreaSphere:
    case FluidBodyKind::Globe:
        return {b.origin, b.size.x + margin};
    case FluidBodyKind::Bowl:
        return {b.origin, std::sqrt(b.size.x * b.size.x + margin * margin) + margin};
    case FluidBodyKind::AreaBox: {
        const Vec3 c = b.origin + b.up * (0.5f * b.size.y);
        return {c, length(Vec3{b.size.x, 0.5f * b.size.y, b.size.z}) + margin};
    }
    case FluidBodyKind::AreaCylinder: {
        const Vec3 c = b.origin + b.up * (0.5f * b.size.y);
        return {c, std::sqrt(2.0f * b.size.x * b.size.x + 0.25f * b.size.y * b.size.y) + margin};
    }
    default:
        return {b.origin, length(b.size) + margin};
    }
}

bool eye_inside(const FluidBodyDesc& b, Vec3 eye) noexcept {
    const Local l = local_of(b, eye);
    switch (b.kind) {
    case FluidBodyKind::Sphere:
    case FluidBodyKind::AreaSphere:
    case FluidBodyKind::Globe:
        return length(eye - b.origin) < b.size.x;
    case FluidBodyKind::Bowl:
        // OceanBowl::isInWater: within the radius and below the plane.
        return l.u * l.u + l.w * l.w < b.size.x * b.size.x && l.v < 0.0f;
    case FluidBodyKind::AreaBox:
        return std::fabs(l.u) <= b.size.x && l.v >= 0.0f && l.v <= b.size.y && std::fabs(l.w) <= b.size.z;
    case FluidBodyKind::AreaCylinder:
        return l.u * l.u + l.w * l.w <= b.size.x * b.size.x && l.v >= 0.0f && l.v <= b.size.y;
    default:
        return std::fabs(l.u) <= b.size.x && l.v < 0.0f && l.v >= -b.size.y && std::fabs(l.w) <= b.size.z;
    }
}

bool body_visible(const FluidBodyDesc& body, const WaterView& view, bool occluded_last_frame) noexcept {
    if (eye_inside(body, view.eye)) {
        return true;
    }
    const BodyBounds bounds = body_bounds(body);
    if (!view.frustum.intersects_sphere(bounds.centre, bounds.radius)) {
        return false;
    }
    return !occluded_last_frame;
}

// ---------------------------------------------------------------------------------------------------------------
// O9.

float visible_amplitude_pixels(float amplitude, float distance, const WaterView& view) noexcept {
    return amplitude * view.pixels_per_radian() / std::max(distance, view.near_plane);
}

float nearest_distance(const FluidBodyDesc& b, const WaterView& view) noexcept {
    float d = 0.0f;
    if (sphere_kind(b.kind)) {
        d = std::fabs(length(view.eye - b.origin) - b.size.x);
    } else {
        const Vec3 p = view.eye - body_surface(b);
        // A channel's box stands half its height to either side (rt_water_scene.cpp seen_body): its rail climbs and falls.
        const bool channel = b.kind == FluidBodyKind::Ring || b.kind == FluidBodyKind::Road;
        const float h = channel ? std::max(std::fabs(dot(p, b.up)) - b.size.y, 0.0f) : dot(p, b.up);
        const float u = dot(p, b.side);
        const float w = dot(p, b.front);
        float out = 0.0f;
        if (b.kind == FluidBodyKind::Bowl || b.kind == FluidBodyKind::AreaCylinder) {
            out = std::max(std::sqrt(u * u + w * w) - b.size.x, 0.0f);
        } else {
            const float du = std::max(std::fabs(u) - b.size.x, 0.0f);
            const float dw = std::max(std::fabs(w) - b.size.z, 0.0f);
            out = std::sqrt(du * du + dw * dw);
        }
        d = std::sqrt(out * out + h * h);
    }
    return std::max(d, view.near_plane);
}

float body_amplitude(const FluidBodyDesc& body, const std::array<CascadeConstants, 3>& cascades) noexcept {
    float spectral = 0.0f;
    for (const CascadeConstants& c : cascades) {
        spectral += 0.5f * c.significant_height;
    }
    return body.base_amplitude + body.waves * spectral;
}

// ---------------------------------------------------------------------------------------------------------------
// R1.

float fresnel_dielectric(float cos_i, float n1, float n2) noexcept {
    cos_i = std::clamp(cos_i, 0.0f, 1.0f);
    const float eta = n1 / n2;
    const float sin_t2 = eta * eta * (1.0f - cos_i * cos_i);
    if (sin_t2 >= 1.0f) {
        return 1.0f;  // total internal reflection
    }
    const float cos_t = std::sqrt(1.0f - sin_t2);
    const float rs = (n1 * cos_i - n2 * cos_t) / (n1 * cos_i + n2 * cos_t);
    const float rp = (n1 * cos_t - n2 * cos_i) / (n1 * cos_t + n2 * cos_i);
    return 0.5f * (rs * rs + rp * rp);
}

PathDecision decide_paths(const InterfacePaths& p) noexcept {
    const float reflect = p.fresnel * p.reflect_prefiltered;
    const float refract = (1.0f - p.fresnel) * p.transmittance * p.refract_estimate;
    const float total = reflect + refract;
    PathDecision d;
    d.reflection_fallback = p.reflect_prefiltered;
    d.refraction_fallback = p.refract_estimate;
    if (total <= 0.0f) {
        // Nothing is expected from either path: both take their estimates (zero light is the answer).
        d.trace_reflection = false;
        d.trace_refraction = false;
        return d;
    }
    d.trace_reflection = reflect >= kPathCut * total;
    d.trace_refraction = refract >= kPathCut * total;
    return d;
}

PathDecision decide_paths_raw_weight(const InterfacePaths& p) noexcept {
    PathDecision d;
    d.trace_reflection = p.fresnel >= kPathCut;
    d.trace_refraction = (1.0f - p.fresnel) * p.transmittance >= kPathCut;
    d.reflection_fallback = 0.0f;
    d.refraction_fallback = 0.0f;
    return d;
}

float shade_paths(const InterfacePaths& p, const PathDecision& d, float reflect_traced, float refract_traced) noexcept {
    const float r = d.trace_reflection ? reflect_traced : d.reflection_fallback;
    const float t = d.trace_refraction ? refract_traced : d.refraction_fallback;
    return p.fresnel * r + (1.0f - p.fresnel) * p.transmittance * t;
}

// ---------------------------------------------------------------------------------------------------------------
// The optics' twins.

float luminance(Vec3 c) noexcept {
    return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
}

float snell_window_cos(float ior) noexcept {
    const float s = 1.0f / ior;
    return std::sqrt(std::max(1.0f - s * s, 0.0f));
}

bool refract_dielectric(Vec3 incident, Vec3 normal, float eta, Vec3& refracted) noexcept {
    const float cos_i = -dot(incident, normal);
    const float sin_t2 = eta * eta * (1.0f - cos_i * cos_i);
    if (sin_t2 >= 1.0f) {
        refracted = incident - normal * (2.0f * dot(incident, normal));
        return false;
    }
    refracted = incident * eta + normal * (eta * cos_i - std::sqrt(1.0f - sin_t2));
    return true;
}

PaneChoice choose_pane(float fresnel, Vec3 reflect_prefiltered, Vec3 refract_prefiltered, float xi,
                       std::uint32_t panes_left) noexcept {
    InterfacePaths p;
    p.fresnel = std::clamp(fresnel, 0.0f, 1.0f);
    p.transmittance = 1.0f;
    p.reflect_prefiltered = luminance(reflect_prefiltered);
    p.refract_estimate = luminance(refract_prefiltered);
    const PathDecision d = decide_paths(p);
    PaneChoice c;
    c.traced = panes_left > 0;
    const Vec3 r_part = reflect_prefiltered * p.fresnel;
    const Vec3 t_part = refract_prefiltered * (1.0f - p.fresnel);
    if (!c.traced) {
        c.fallback = r_part + t_part;
        return c;
    }
    if (d.trace_reflection && d.trace_refraction) {
        const float lr = p.fresnel * p.reflect_prefiltered;
        const float lt = (1.0f - p.fresnel) * p.refract_estimate;
        const float pick = lr / std::max(lr + lt, 1e-12f);
        c.reflect = xi < pick;
        c.weight = c.reflect ? p.fresnel / pick : (1.0f - p.fresnel) / (1.0f - pick);
    } else if (d.trace_reflection) {
        c.reflect = true;
        c.weight = p.fresnel;
        c.fallback = t_part;
    } else if (d.trace_refraction) {
        c.weight = 1.0f - p.fresnel;
        c.fallback = r_part;
    } else {
        c.reflect = p.fresnel >= 1.0f;
        c.weight = c.reflect ? 1.0f : 1.0f - p.fresnel;
        c.fallback = c.reflect ? t_part : r_part;
    }
    return c;
}

namespace {
float frac(float x) noexcept {
    return x - std::floor(x);
}
}  // namespace

FlowPhases flow_phases(Vec2 flow, float time, float period) noexcept {
    const float t0 = frac(time / period);
    const float t1 = frac(time / period + 0.5f);
    FlowPhases f;
    f.offset0 = flow * ((t0 - 0.5f) * period);
    f.offset1 = flow * ((t1 - 0.5f) * period);
    f.weight0 = 1.0f - std::fabs(2.0f * t0 - 1.0f);
    return f;
}

float fall_roughness(float aeration) noexcept {
    return kFallRoughnessLip + (kFallRoughnessAerated - kFallRoughnessLip) * aeration;
}

float fall_opacity(float aeration) noexcept {
    return kFallOpacityLip + (kFallOpacityAerated - kFallOpacityLip) * aeration;
}

Vec3 fall_refract(Vec3 look, Vec3 n, Vec3 sheet, float ior) noexcept {
    const Vec3 back = normalize(sheet * (2.0f * dot(n, sheet)) - n);
    Vec3 in;
    Vec3 out;
    if (!refract_dielectric(look, n, 1.0f / ior, in)) {
        return look;
    }
    if (!refract_dielectric(normalize(in), back, ior, out)) {
        return look;
    }
    return normalize(out);
}

ClearMedium clear_medium(Vec3 pak_a, Vec3 pak_s, float clear_way, bool given, const WaterOptics& optics) noexcept {
    ClearMedium m;
    const float clear = std::max(clear_way, 1e-3f);
    const float ways = std::max(optics.particle_ways, 1e-3f);
    const float green_t = 1.0f + 1.0f / ways;
    const bool usable = given && pak_a.y > 0.0f && pak_a.x >= 0.0f && pak_a.z >= 0.0f && pak_s.x >= 0.0f &&
                        pak_s.y >= 0.0f && pak_s.z >= 0.0f;
    if (usable) {
        const float scale = green_t / (1.0f + pak_s.y / pak_a.y);
        Vec3 a = pak_a * (scale / pak_a.y);
        Vec3 s = pak_s * (scale / pak_a.y);
        const float red_most = optics.absorb.x + 1.0f / ways;
        const float blue_least = optics.absorb.z + 1.0f / ways;
        s.x = std::min(s.x, red_most);
        a.x = std::min(a.x, red_most - s.x);
        a.z = std::max(a.z, blue_least - s.z);
        m.sigma_a = a * (1.0f / clear);
        m.sigma_s = s * (1.0f / clear);
    } else {
        m.sigma_a = optics.absorb * (1.0f / clear);
        const float s = 1.0f / ways / clear;
        m.sigma_s = {s, s, s};
    }
    return m;
}

// ---------------------------------------------------------------------------------------------------------------
// The frame plan.

WaterFramePlan WaterPlanner::plan(const WaterFrameInput& input, const std::vector<FluidBodyDesc>& bodies,
                                  const WaterView& view, const std::vector<bool>& occluded_last_frame) {
    WaterFramePlan out;
    out.bodies.resize(bodies.size());
    moving_.resize(bodies.size(), false);
    bool any_waves = input.waves_wanted;
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        const FluidBodyDesc& b = bodies[i];
        WaterBodyPlan& p = out.bodies[i];
        p.body = static_cast<std::uint32_t>(i);
        const bool occluded = i < occluded_last_frame.size() && occluded_last_frame[i];
        p.visible = body_visible(b, view, occluded);
        if (!p.visible) {
            continue;
        }
        p.amplitude_px = visible_amplitude_pixels(body_amplitude(b, cascades_), nearest_distance(b, view), view);
        p.displaced = p.amplitude_px >= (moving_[i] ? kRestPixels : kRefitPixels);
        moving_[i] = p.displaced;
        p.refit = p.displaced;
        any_waves = any_waves || b.waves > 0.0f;
    }
    // Every wave set at the frame's own time, while a body with waves is seen (or the tracer has water to light) and the time goes on.
    if (any_waves && (!input.waves_held || input.time != waves_at_)) {
        out.waves = true;
        waves_at_ = input.time;
    }
    // O4: once per game step; decays to rest over 3 s once the player is 3000 units from every body.
    if (input.game_step) {
        if (input.player_distance_to_water <= kRippleStopDistance) {
            ripple_rest_since_ = -1.0;
            out.ripple_step = true;
        } else {
            if (ripple_rest_since_ < 0.0) {
                ripple_rest_since_ = input.time;
            }
            const double resting = input.time - ripple_rest_since_;
            if (resting < kRippleRestSeconds) {
                out.ripple_step = true;
                out.ripple_decay = true;
            } else if (resting < kRippleRestSeconds + 1.0 / kGameStepRate) {
                out.ripple_reset = true;
            }
        }
        out.wake_substep = out.ripple_step && (input.game_step_index % 2u) == 0u;
    }
    return out;
}

}  // namespace galaxy::render::water
