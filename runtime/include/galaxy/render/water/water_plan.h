// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The water's per-frame decisions (audit 03 §11.5, §11.7): O9's visible-amplitude gate for displacement and refits,
// O10's culling of unseen bodies, R1's path cut on the expected contribution (T18), and the frame plan that puts the
// water's compute work beside Pass 2 and the shadow maps (O1).

#include "galaxy/render/water/water_geometry.h"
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
// The middle of a body's still surface: a water area's and a pool's stand over their origin by their height (an area's origin is
// its base's, a pool mesh's its middle: fluid_bodies.rs frame_of), any other's at it. What lies on the surface (its mesh, its
// ripples, its light) is placed from here; what asks whether a point is inside the body (eye_inside, body_bounds) is not.
[[nodiscard]] Vec3 body_surface(const FluidBodyDesc& body) noexcept;
[[nodiscard]] BodyBounds body_bounds(const FluidBodyDesc& body) noexcept;
// True when the eye is inside the body's volume (the medium test of §5.6 by the body's own shape).
[[nodiscard]] bool eye_inside(const FluidBodyDesc& body, Vec3 eye) noexcept;

// O10: drawn, displaced or refitted only when in the frustum and not hidden by last frame's Hi-Z, or with the eye in it.
[[nodiscard]] bool body_visible(const FluidBodyDesc& body, const WaterView& view, bool occluded_last_frame) noexcept;

// ---------------------------------------------------------------------------------------------------------------
// O9: the visible-amplitude gate.

// A body takes its waves' shape once they stand this high on the screen, and keeps it until they are half that: the change is under
// a pixel's quarter, and an eye that stays about the limit does not turn it on and off.
inline constexpr float kRefitPixels = 0.25f;
inline constexpr float kRestPixels = 0.125f;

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
// The optics' twins (water_optics.hlsli, water_meniscus.hlsli): the tracer's and the raster's water take these from the
// shader library; water_tests.cpp proves them here and holds the shader's numbers equal to these (its source guard).

inline constexpr std::uint32_t kPanesLow = 2;    // Low and Medium: the panes a walk crosses
inline constexpr std::uint32_t kPanesHigh = 4;   // High and Ultra
inline constexpr float kMeniscusPixels = 1.5f;
inline constexpr float kFallRoughnessLip = 0.05f;
inline constexpr float kFallRoughnessAerated = 0.5f;
inline constexpr float kFallOpacityLip = 0.2f;
inline constexpr float kFallOpacityAerated = 0.9f;
inline constexpr float kFallAerationLength = 400.0f;   // fluid_pack.rs FALL_AERATION_LENGTH
inline constexpr float kFallFlowPeriod = 1.0f;         // seconds a flow phase
inline constexpr float kFallFlowSpeed = 1800.0f;       // units/s down a fall's sheet
// The calibrated water (rt_common.hlsli kWaterAbsorb, kWaterScatterWay, kWaterBody): its absorption's colour ratios to
// green, its particles' way in clear ways, and what it sends back where deep.
inline constexpr Vec3 kClearAbsorbRatio{0.340f / 0.0565f, 1.0f, 0.038f / 0.0565f};
inline constexpr float kClearParticleWays = 8.0f;
inline constexpr Vec3 kWaterDeepBody{0.0300f, 0.2960f, 0.3560f};

[[nodiscard]] float luminance(Vec3 c) noexcept;
// Snell's window from below: the cosine to the vertical at its edge (asin(1 / n) from it: 48.6 degrees at 1.333).
[[nodiscard]] float snell_window_cos(float ior) noexcept;
// Snell's law; false (and the mirror direction) past the critical angle.
[[nodiscard]] bool refract_dielectric(Vec3 incident, Vec3 normal, float eta, Vec3& refracted) noexcept;

// R1 over a walk's panes: which branch a pixel follows and what the others give (never zero; water_optics.hlsli).
struct PaneChoice {
    bool traced = false;    // a branch is followed (a pane was left)
    bool reflect = false;   // the mirror (else the refraction)
    float weight = 0.0f;    // the followed branch's weight over the probability it was picked with
    Vec3 fallback{};        // the branches not followed, each its share times its prefiltered radiance
};
[[nodiscard]] PaneChoice choose_pane(float fresnel, Vec3 reflect_prefiltered, Vec3 refract_prefiltered, float xi,
                                     std::uint32_t panes_left) noexcept;

// Flow (Vlachos 2010): two phases half a period apart.
struct FlowPhases {
    Vec2 offset0{};
    Vec2 offset1{};
    float weight0 = 0.0f;   // weight1 = 1 - weight0
};
[[nodiscard]] FlowPhases flow_phases(Vec2 flow, float time, float period) noexcept;

// What a fall's aeration (water_geometry.h fall_aeration: a(s) = 1 - exp(-s / L_a)) sets.
[[nodiscard]] float fall_roughness(float aeration) noexcept;
[[nodiscard]] float fall_opacity(float aeration) noexcept;
// The view through a fall's sheet by its flow-advected face `n` (in by it, out by it mirrored over the sheet's normal).
[[nodiscard]] Vec3 fall_refract(Vec3 look, Vec3 n, Vec3 sheet, float ior) noexcept;

// The water's medium as the passes show it: the pak's held to the stage's clear way and the calibrated water's hue
// bounds (clearer, never bluer), or the calibrated water's (water_optics.hlsli clear_medium). The froxels' constants.
struct ClearMedium {
    Vec3 sigma_a{};
    Vec3 sigma_s{};
};
[[nodiscard]] ClearMedium clear_medium(Vec3 pak_a, Vec3 pak_s, float clear_way, bool given) noexcept;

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
    bool waves_wanted = false;           // water no body of the stage's takes is drawn: it needs the sea's waves too
    bool waves_held = true;              // the pass still holds the waves of the last plan that computed them
};

class WaterPlanner {
public:
    explicit WaterPlanner(std::array<CascadeConstants, 3> cascades) noexcept : cascades_(cascades) {}
    [[nodiscard]] WaterFramePlan plan(const WaterFrameInput& input, const std::vector<FluidBodyDesc>& bodies,
                                      const WaterView& view, const std::vector<bool>& occluded_last_frame);

private:
    std::array<CascadeConstants, 3> cascades_;
    double waves_at_ = -1.0;   // the time the waves were last computed for
    double ripple_rest_since_ = -1.0;
    std::vector<bool> moving_;  // by body: displaced when last seen
};

inline constexpr float kRippleStopDistance = 3000.0f;
inline constexpr float kRippleRestSeconds = 3.0f;

}  // namespace galaxy::render::water
