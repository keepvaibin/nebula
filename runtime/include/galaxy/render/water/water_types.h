// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The native water engine's descriptions (audit 03 §5, §6 and §11; PHASE2-MASTER-ARCHITECTURE water rows): a fluid
// body as the cook writes it (FluidBodies.tsv, nebula-import cook/fluid_bodies.rs), its medium, its wave spectrum, the
// ripple injections and IceStep tiles of one game step, a fall's ribbon, and the plan of one frame's water work. No
// Windows or GPU includes: the planners and generators that use these are unit-tested offline.
//
// Units are the game's: 100 units = 1 metre, times in seconds. Rule W0: nothing here feeds the game's water physics
// (WaterAreaHolder, WaterInfo, calcWaterInfo, isInWater, MarioSwim); the engine reads the gameplay height function
// and draws on top of it.

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace galaxy::render::water {

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

[[nodiscard]] constexpr Vec2 operator+(Vec2 a, Vec2 b) noexcept { return {a.x + b.x, a.y + b.y}; }
[[nodiscard]] constexpr Vec2 operator-(Vec2 a, Vec2 b) noexcept { return {a.x - b.x, a.y - b.y}; }
[[nodiscard]] constexpr Vec2 operator*(Vec2 a, float s) noexcept { return {a.x * s, a.y * s}; }
[[nodiscard]] constexpr float dot(Vec2 a, Vec2 b) noexcept { return a.x * b.x + a.y * b.y; }
[[nodiscard]] constexpr float cross(Vec2 a, Vec2 b) noexcept { return a.x * b.y - a.y * b.x; }
[[nodiscard]] inline float length(Vec2 a) noexcept { return std::sqrt(dot(a, a)); }

[[nodiscard]] constexpr Vec3 operator+(Vec3 a, Vec3 b) noexcept { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
[[nodiscard]] constexpr Vec3 operator-(Vec3 a, Vec3 b) noexcept { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
[[nodiscard]] constexpr Vec3 operator-(Vec3 a) noexcept { return {-a.x, -a.y, -a.z}; }
[[nodiscard]] constexpr Vec3 operator*(Vec3 a, float s) noexcept { return {a.x * s, a.y * s, a.z * s}; }
[[nodiscard]] constexpr float dot(Vec3 a, Vec3 b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }
[[nodiscard]] constexpr Vec3 cross(Vec3 a, Vec3 b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
[[nodiscard]] inline float length(Vec3 a) noexcept { return std::sqrt(dot(a, a)); }
// The unit vector along a; the zero vector stays zero.
[[nodiscard]] inline Vec3 normalize(Vec3 a) noexcept {
    const float l = length(a);
    return l > 0.0f ? a * (1.0f / l) : Vec3{};
}

// Game constants the engine shares with the game and the cook.
inline constexpr float kUnitsPerMetre = 100.0f;
inline constexpr float kGravity = 981.0f;          // units/s^2 (9.81 m/s^2; cook FALL_GRAVITY)
inline constexpr float kGameStepRate = 60.0f;      // the game's fixed step
inline constexpr float kWaterIor = 1.333f;
inline constexpr float kScatterG = 0.9f;           // Henyey-Greenstein anisotropy of water's single scattering

// W4: the six fluid classes, never inferred from a name (fluid.tsv's class column).
enum class FluidClass : std::uint8_t { Water, Toxic, Lava, Honey, Quicksand, Mud };
inline constexpr std::array<FluidClass, 6> kFluidClasses{FluidClass::Water, FluidClass::Toxic, FluidClass::Lava,
                                                         FluidClass::Honey, FluidClass::Quicksand, FluidClass::Mud};
[[nodiscard]] const char* fluid_class_name(FluidClass c) noexcept;

// A ball of water in space (OceanSphere: Good Egg's, Bonefin's) has no wind over it: of the open sea's waves it takes a pool's share.
// By the whole of them its crests broke, and white flakes lay all over a clear ball.
inline constexpr float kBallWaves = 0.35f;

// FluidBodies.tsv's kinds. Bowl, Ring, Sphere and Road are code bodies (drawn from the actor's own data); the Area kinds
// are the WaterCube/WaterSphere/WaterCylinder physics volumes; Pool, River, Tunnel, Globe and Fall come from the model's
// own mesh.
enum class FluidBodyKind : std::uint8_t {
    Bowl, Ring, Sphere, Road, AreaBox, AreaSphere, AreaCylinder, Pool, River, Tunnel, Globe, Fall
};

// A medium's optics, per unit (the cook's per_unit: per metre / 100, the stage's water clear taken).
struct FluidMedium {
    FluidClass fluid_class = FluidClass::Water;
    float ior = kWaterIor;
    Vec3 sigma_a{};          // absorption, per unit
    Vec3 sigma_s{};          // scattering, per unit
    float g = kScatterG;     // Henyey-Greenstein anisotropy
};

// The bed depth field the cook bakes under a body (FluidDepth.bin, "NFLD"): an ortho map in the body's surface frame,
// texel = 25 units, depth in quarter units, 0xFFFF where no bed lies within reach.
struct DepthField {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    float texel = 25.0f;
    Vec2 origin{};           // the frame-plane coordinate of texel (0, 0)'s corner
    std::vector<std::uint16_t> fine;
    std::uint32_t coarse_factor = 8;
    std::vector<std::uint16_t> coarse;  // the deepest of each coarse_factor^2 block

    static constexpr std::uint16_t kDeep = 0xFFFF;
    static constexpr float kQuarter = 0.25f;
};

// One body as the engine draws it. The frame is the body's surface frame: `up` its normal (the actor's axis for a bowl,
// R*Y for an area), side and front spanning the surface plane. The origin is on the surface (a bowl's centre, a pool's
// rest level), except for AreaBox and AreaCylinder, whose origin is the placement (their base) with the surface at
// height size.y, and the sphere kinds, whose origin is the centre.
struct FluidBodyDesc {
    FluidBodyKind kind = FluidBodyKind::Pool;
    FluidMedium medium{};
    Vec3 origin{};
    Vec3 side{1.0f, 0.0f, 0.0f};
    Vec3 up{0.0f, 1.0f, 0.0f};
    Vec3 front{0.0f, 0.0f, 1.0f};
    // Bowl, Sphere, AreaSphere: x = radius. AreaBox: half side, height from the base, half front. AreaCylinder: radius,
    // height, radius. Ring, Road: x = the default width. Mesh bodies: half extents in the frame.
    Vec3 size{};
    float waves = 1.0f;              // the share of the open sea's spectrum (0 for a globe or a still pool)
    float base_amplitude = 0.0f;     // the most its swell lifts it (a bowl: water_waves.h kSwellMost)
    bool icestep = false;            // Ice Mario's tiles can lie on it (§11.4)
    bool has_physics_owner = true;   // false for a visual body (Snow Cap's globe, T13)
    const DepthField* depth = nullptr;
};

// JONSWAP with directional spreading (Hasselmann 1973; Mitsuyasu cos^2s spreading), Tessendorf cascades.
struct WaveSpectrum {
    float wind_speed = 900.0f;       // U10, units/s
    float fetch = 300000.0f;         // units
    float direction = 0.0f;          // radians in the body's (side, front) plane
    float peak_enhancement = 3.3f;   // gamma
    float spread = 8.0f;             // s of cos^(2s)
    float choppiness = 0.8f;         // lambda (§5.3)
    float amplitude_cap_open = 0.0f; // 0: no cap past the player zone
    // Incommensurate tiles (§5.3): no repeat lines up.
    static constexpr std::array<float, 3> kTiles{1931.0f, 397.0f, 83.0f};
    static constexpr std::uint32_t kSize = 256;
};

// A bump added to the ripple grids' surface in a game step: half of a body's stroke through it (contact_ripples).
struct RippleInjector {
    Vec3 position{};        // world, or on the grids' plane
    float radius = 30.0f;
    float strength = 0.0f;  // height at the centre, units
};

// The live IceStep tiles of this game step (MarioActorParts.cpp: cIceStepNum = 20 tiles; IceStep.cpp: radius
// 90 * scale). The ripple simulation is held at zero under each footprint (§11.4, T15).
struct IceStepTile {
    Vec3 position{};
    float radius = 90.0f;
};
struct IceStepMask {
    static constexpr std::uint32_t kMaxTiles = 20;
    std::uint32_t count = 0;
    std::array<IceStepTile, kMaxTiles> tiles{};
};

// A fall's ribbon (§6.1): the lip curve at the top, the fall direction, its drop, the lip speed from the art's scroll.
struct WaterfallRibbonDesc {
    std::vector<Vec3> lip;           // lip curve, ordered across the fall
    Vec3 down{0.0f, -1.0f, 0.0f};    // the fall direction (gravity)
    float drop = 0.0f;               // lip to base, units
    float v0 = 0.0f;                 // lip speed, units/s (from the MAT3 scroll)
    Vec2 scroll_dir{0.0f, -1.0f};    // the art's flow in texture space
    float aeration_length = 400.0f;  // L_a (§6.3), per fall in fluid.tsv
    static constexpr float kThicknessLip = 40.0f;
    static constexpr float kThicknessBase = 120.0f;
};

// The water work of one frame: what each queue does (O1: compute, overlapped with Pass 2 and the shadow maps), which
// cascades are recomputed (O3), which bodies are displaced and refitted (O9) or skipped (O10).
struct WaterBodyPlan {
    std::uint32_t body = 0;
    bool visible = false;     // O10
    bool displaced = false;   // O9 (and visible)
    bool refit = false;       // its BLAS refits this frame
    float amplitude_px = 0.0f;
};

struct WaterFramePlan {
    // The three wave sets computed for this frame's own time, together. Each due on its own beat, the long waves stepped 11
    // times a second and the short ones 55, the surface jerking between them at a high frame rate.
    bool waves = false;
    bool ripple_step = false;             // a game step reached the render thread (O4)
    bool wake_substep = false;            // the wake grid's substep (every 2nd game step)
    bool ripple_decay = false;            // the player is past 3000 units from every body: the grids decay to rest
    bool ripple_reset = false;            // the 3 s of decay are over: the grids are zeroed and the simulation stops
    std::vector<WaterBodyPlan> bodies;
    // The queue order (O1): the compute work is submitted as soon as the game step reaches the render thread, beside
    // Pass 2 (visibility) and the shadow maps; the graphics queue waits on one fence before frame N's TLAS build.
    // Never beside the previous frame's denoiser (+15-17% there on the 5090).
    enum class Overlap : std::uint8_t { VisibilityAndShadows };
    Overlap overlap = Overlap::VisibilityAndShadows;
};

}  // namespace galaxy::render::water
