// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The water's per-frame decisions (audit 03 §11.5, §11.7): O9's visible-amplitude gate for displacement and refits,
// O10's culling of unseen bodies, R1's path cut on the expected contribution (T18), and the frame plan that puts the
// water's compute work beside Pass 2 and the shadow maps (O1).

#include "galaxy/render/water/water_types.h"
#include "galaxy/render/water/water_waves.h"

#include <array>
#include <cstdint>
#include <vector>

namespace galaxy::render::water {

// ---------------------------------------------------------------------------------------------------------------
// O10: the view.

struct Plane {
    Vec3 n{};
    float d = 0.0f;  // n . p + d >= 0 inside
};

struct Frustum {
    std::array<Plane, 6> planes{};
    // From a row-major view-projection matrix (clip = M * [p, 1]) with D3D's 0..1 depth.
    [[nodiscard]] static Frustum from_view_projection(const std::array<float, 16>& m) noexcept;
    [[nodiscard]] bool intersects_sphere(Vec3 centre, float radius) const noexcept;
};

struct WaterView {
    Vec3 eye{};
    Frustum frustum{};
    float viewport_height = 1440.0f;   // pixels
    float fov_y = 1.0f;                // radians
    float near_plane = 10.0f;
    [[nodiscard]] float pixels_per_radian() const noexcept;
};

// A body's bounding sphere (frame and size, by kind).
struct BodyBounds {
    Vec3 centre{};
    float radius = 0.0f;
};
[[nodiscard]] BodyBounds body_bounds(const FluidBodyDesc& body) noexcept;
// True when the eye is inside the body's volume (the medium test of §5.6 by the body's own shape).
[[nodiscard]] bool eye_inside(const FluidBodyDesc& body, Vec3 eye) noexcept;

// O10: drawn, displaced or refitted only when in the frustum and not hidden by last frame's Hi-Z, or with the eye in it.
[[nodiscard]] bool body_visible(const FluidBodyDesc& body, const WaterView& view, bool occluded_last_frame) noexcept;

// ---------------------------------------------------------------------------------------------------------------
// O9: the visible-amplitude gate.

inline constexpr float kRefitPixels = 0.5f;

// The body's largest wave amplitude projected at its nearest visible point (pixels).
[[nodiscard]] float visible_amplitude_pixels(float amplitude, float distance, const WaterView& view) noexcept;
// The distance from the eye to the body's nearest point (0 inside), at least the near plane.
[[nodiscard]] float nearest_distance(const FluidBodyDesc& body, const WaterView& view) noexcept;
// The body's largest detail amplitude: the cascades' significant heights times its waves share (half each: amplitude).
[[nodiscard]] float body_amplitude(const FluidBodyDesc& body, const std::array<CascadeConstants, 3>& cascades) noexcept;

// ---------------------------------------------------------------------------------------------------------------
// R1: the path cut on the expected contribution (T18).

inline constexpr float kPathCut = 0.05f;  // audit 05 §9.5: paths below 5% of the light are not traced

// The two paths at a water interface: the mirror (weight F) and the refraction (weight (1 - F) T). Each path's
// estimate is its prefiltered radiance along the lobe (the sky cube or probe, already resident) for the mirror, and the
// other path's running estimate for the refraction (luminance).
struct InterfacePaths {
    float fresnel = 0.0f;
    float transmittance = 1.0f;
    float reflect_prefiltered = 0.0f;
    float refract_estimate = 0.0f;
};
struct PathDecision {
    bool trace_reflection = true;
    bool trace_refraction = true;
    // A path not traced takes its prefiltered value (never zero): the reflection's lobe value; the refraction's estimate.
    float reflection_fallback = 0.0f;
    float refraction_fallback = 0.0f;
};
[[nodiscard]] PathDecision decide_paths(const InterfacePaths& paths) noexcept;
// The planted fault of T18: the cut on the raw weight (F < 5% drops the mirror and adds nothing for it).
[[nodiscard]] PathDecision decide_paths_raw_weight(const InterfacePaths& paths) noexcept;
// The pixel's radiance from the decision, the traced values given for paths that are traced.
[[nodiscard]] float shade_paths(const InterfacePaths& paths, const PathDecision& d, float reflect_traced,
                                float refract_traced) noexcept;

// Exact dielectric Fresnel, both polarizations averaged (water_optics.hlsli fresnel_dielectric).
[[nodiscard]] float fresnel_dielectric(float cos_i, float n1, float n2) noexcept;

// ---------------------------------------------------------------------------------------------------------------
// The frame plan (O1, O3, O4, O5, O9, O10).

struct WaterFrameInput {
    double time = 0.0;         // the frame's display time
    double frame_dt = 1.0 / 60.0;
    bool game_step = false;    // a game step reached the render thread since the last frame
    std::uint64_t game_step_index = 0;
    bool bed_seen_last_frame = false;    // O5: last frame's clear tiles saw a bed under water
    bool sun_lit = true;                 // O5: a celestial body lights the scene
    float player_distance_to_water = 0.0f;  // O4: the ripple simulation stops past 3000 units
};

class WaterPlanner {
public:
    explicit WaterPlanner(std::array<CascadeConstants, 3> cascades) noexcept : cascades_(cascades) {}
    [[nodiscard]] WaterFramePlan plan(const WaterFrameInput& input, const std::vector<FluidBodyDesc>& bodies,
                                      const WaterView& view, const std::vector<bool>& occluded_last_frame);

private:
    std::array<CascadeConstants, 3> cascades_;
    CascadeStagger stagger_{};
    std::uint64_t caustic_frames_ = 0;
    double ripple_rest_since_ = -1.0;
};

inline constexpr float kRippleStopDistance = 3000.0f;
inline constexpr float kRippleRestSeconds = 3.0f;

}  // namespace galaxy::render::water
