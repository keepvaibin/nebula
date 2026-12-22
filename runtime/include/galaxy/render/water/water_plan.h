// SPDX-FileCopyrightText: 2026 keepvaibin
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
#include <string_view>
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
// The optics' twins (water_optics.hlsli, water_meniscus.hlsli): the tracer's water takes these from the shader library; water_tests.cpp proves them here and holds the shader's numbers equal to these (its source guard).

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
// What kind of water a stage has (rt_stages.tsv water: the owner's classes, 12-17), and its optics: the absorption's colour
// ratios to green (in units of the stage's clear way, green's 1/e way), the share of that colour the loss keeps (0 a grey
// loss), what the water sends back where it is deep (its scattering colour under the stage's light) and its particles' way
// in clear ways. One table for the tracer (rt_frame.hlsli g_water_absorb, g_water_body) and the raster's twin, so no class
// is a filter laid over a picture: the colour grows with the way through the water, shallows nearly colourless.
//   sea     an open sea: pure water's red and green (Pope and Fry 1997) and a coastal sea's blue as much as its green
//           (Jerlov's coastal types take blue first)
//   lagoon  a tropical lagoon or reef (Beach Bowl, Sea Slide, the surfing slides, Bigmouth's reef) and its falls:
//           the clearest water, its little dissolved matter taking blue at 0.024 a metre against green's 0.0565, so a
//           white bed under metres of it reads luminous cyan; more particles over its sand than the open sea's
//   fresh   water that is incidental to its place (Honeyhive's streams and falls, a garden's pond, a fountain): pure
//           water's red, its blue taken a little more than green as a clear lake's humic matter takes it, and deep
//           water dark and near grey, so it reads as clear water over its bed with no sea's colour laid on it
//   cave    a sea in a cave: the sea's
//   still   a ball of water the game draws with no absorption at all (Bonefin's arena): the sea's, with a grey loss
// A fall of each kind (rt_transmit.hlsl fall_water_light): its sheet a thin slab of that water, aerated, its optical depth
// at a strand's way (kFallStrand, 18 units, rt_waves.hlsli: a sheet's middle) authored, green's absorption
// `fall_absorb` (the other colours by `absorb`'s ratios, at `hue`) and its bubbles' scattering `fall_scatter`, every colour
// alike. Over `d` units of the sheet: sigma_t = sigma_a + sigma_s, T = exp(-sigma_t d), and the light it scatters toward
// the eye (sigma_s / sigma_t)(1 - T) of the light about it: none as d goes to 0 (TO-PEER Batch A). A stage's own clear
// way (thousands of units) gives a sheet no colour: a grey veil. A lagoon's: green 0.09 + 0.02 = 0.11 (0.085 to 0.133),
// red 6.0 x 0.09 + 0.02, 57% kept (45 to 60%): the lagoon's sea glass. Fresh: 0.012 + 0.012, clear and bright.
enum class WaterKind : std::uint8_t { Sea = 0, Lagoon = 1, Fresh = 2, Cave = 3, Still = 4 };
struct WaterOptics {
    Vec3 absorb{};          // to green
    float hue = 1.0f;       // the share of its colour in its loss
    Vec3 deep{};            // what it sends back where deep, linear
    float particle_ways = 8.0f;
    float fall_absorb = 0.07f;   // a fall's green optical depth by absorption over kFallStrandWay
    float fall_scatter = 0.02f;  // and by its bubbles' scattering, every colour alike
};
inline constexpr float kFallStrandWay = 18.0f;  // rt_waves.hlsli kFallStrand
// What deep water sends back of the light it takes in: R = 0.33 b_b / a a colour (Morel and Prieur 1977; 0.33 the factor
// Morel and Maritorena 2001 take), b_b the backscatter a metre of the water and its particles (`backscatter`, a choice
// within what clear coastal water holds), a its absorption a metre (`absorb`, to green's 0.0565). Its blue is taken
// by green's absorption at the least, so deep water is cyan and never blue (the owner, 12-08 and 12-21). Its own numbers
// give a dim water: a bright turquoise painted for all stages stood here to match the game's picture.
// A lagoon is no deep water: it lies shallow over white sand, and where the game draws no floor under it (Beach Bowl's
// bay past its island) it is seen as water over sand kLagoonDepth down: kSandAlbedo x exp(-2 depth a), down and back.
[[nodiscard]] constexpr Vec3 water_deep(Vec3 absorb, float backscatter) noexcept {
    const float green = 0.33f * backscatter / 0.0565f;
    return {green / absorb.x, green / absorb.y, green / (absorb.z > absorb.y ? absorb.z : absorb.y)};
}
inline constexpr Vec3 kSeaAbsorb{0.340f / 0.0565f, 1.0f, 0.038f / 0.0565f};
inline constexpr Vec3 kLagoonAbsorb{0.340f / 0.0565f, 1.0f, 0.024f / 0.0565f};
inline constexpr float kSeaBackscatter = 0.005f;  // a metre
inline constexpr float kSandAlbedo = 0.4f, kLagoonDepth = 5.0f;  // metres
inline constexpr Vec3 kLagoonDeep{0.01335f, 0.2273f, 0.2273f};
inline constexpr std::array<WaterOptics, 5> kWaterOptics{{
    {kSeaAbsorb, 1.0f, water_deep(kSeaAbsorb, kSeaBackscatter), 8.0f, 0.070f, 0.020f},
    {kLagoonAbsorb, 1.0f, kLagoonDeep, 8.0f, 0.090f, 0.020f},
    {{0.300f / 0.0565f, 1.0f, 0.062f / 0.0565f}, 1.0f, {0.0400f, 0.0600f, 0.0550f}, 8.0f, 0.012f, 0.012f},
    {kSeaAbsorb, 1.0f, water_deep(kSeaAbsorb, kSeaBackscatter), 8.0f, 0.070f, 0.020f},
    {kSeaAbsorb, 0.0f, water_deep(kSeaAbsorb, kSeaBackscatter), 8.0f, 0.050f, 0.020f},
}};
[[nodiscard]] constexpr const WaterOptics& water_optics(WaterKind kind) noexcept {
    return kWaterOptics[static_cast<std::size_t>(kind) < kWaterOptics.size() ? static_cast<std::size_t>(kind) : 0u];
}
// The water rt_stages.tsv's word names (any case); false for none of them. Inline: the stage table's reader links no water.
[[nodiscard]] inline bool water_kind_named(std::string_view word, WaterKind& kind) noexcept {
    constexpr std::array<std::string_view, 5> kWords{"sea", "lagoon", "fresh", "cave", "still"};
    for (std::size_t i = 0; i < kWords.size(); ++i) {
        bool same = word.size() == kWords[i].size();
        for (std::size_t j = 0; same && j < word.size(); ++j) {
            same = static_cast<char>(word[j] | 0x20) == kWords[i][j];
        }
        if (same) {
            kind = static_cast<WaterKind>(i);
            return true;
        }
    }
    return false;
}
// The sea's, which a pak with no stage row takes.
inline constexpr Vec3 kClearAbsorbRatio = kWaterOptics[0].absorb;
inline constexpr float kClearParticleWays = kWaterOptics[0].particle_ways;
inline constexpr Vec3 kWaterDeepBody = kWaterOptics[0].deep;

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
// bounds (clearer, never bluer) of the stage's water `optics`, or that water's own (water_optics.hlsli clear_medium).
struct ClearMedium {
    Vec3 sigma_a{};
    Vec3 sigma_s{};
};
[[nodiscard]] ClearMedium clear_medium(Vec3 pak_a, Vec3 pak_s, float clear_way, bool given,
                                       const WaterOptics& optics = kWaterOptics[0]) noexcept;

// ---------------------------------------------------------------------------------------------------------------
// The frame plan (O1, O3, O4, O5, O9, O10).

struct WaterFrameInput {
    double time = 0.0;         // the frame's display time
    double frame_dt = 1.0 / 60.0;
    bool game_step = false;    // a game step reached the render thread since the last frame
    std::uint64_t game_step_index = 0;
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
