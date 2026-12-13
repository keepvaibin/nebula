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
        const bool based = b.kind == FluidBodyKind::AreaBox || b.kind == FluidBodyKind::AreaCylinder;
        const Vec3 surface = based ? b.origin + b.up * b.size.y : b.origin;
        const Vec3 p = view.eye - surface;
        const float h = dot(p, b.up);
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
// The frame plan.

WaterFramePlan WaterPlanner::plan(const WaterFrameInput& input, const std::vector<FluidBodyDesc>& bodies,
                                  const WaterView& view, const std::vector<bool>& occluded_last_frame) {
    WaterFramePlan out;
    out.bodies.resize(bodies.size());
    bool any_waves = false;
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
        p.displaced = p.amplitude_px >= kRefitPixels;
        p.refit = p.displaced;
        any_waves = any_waves || b.waves > 0.0f;
    }
    // O3 (and O10: no FFT while no body with waves is seen; the stagger then recomputes when one is).
    if (any_waves) {
        out.fft_cascades = stagger_.plan(input.time, input.frame_dt);
    }
    out.fft_dispatches = (out.fft_cascades[0] || out.fft_cascades[1] || out.fft_cascades[2]) ? 3u : 0u;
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
    // O5.
    if (input.sun_lit && input.bed_seen_last_frame) {
        out.caustics_fine = true;
        out.caustics_coarse = (caustic_frames_ % 2u) == 0u;
        ++caustic_frames_;
    }
    return out;
}

}  // namespace galaxy::render::water
