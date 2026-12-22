// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A stage's sun, moons and planets: one fixed record, read as the stage loads and the same until the next one does. The
// light on the ground, its shadow, the disc the eye sees and the flare read one `toward`, in the stage's own space;
// nothing here knows the camera, the player or an area. The importer cooks the records (crates/nebula-import/data/
// celestial.tsv, cook/celestial.rs) and refuses a stage that has none or has two suns (C-14); they are read from the
// pak's section (pbr_pak.h), and pbr_pak_golden.txt holds both sides to the same bytes.
//
// Units: lux and cd/m2. 314 lux light a white wall to 100 cd/m2, the scene's 1.0.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include "galaxy/render/pbr/shader_words.h"

namespace galaxy::pbr {

enum class CelestialKind : std::uint32_t {
    Sun,
    PlanetShine,    // a lit planet that fills part of the sky: a wide soft light
    LavaSun,
    GalaxyCore,
    Moon,
    AuthoredSkySun  // a sun the sky's picture does not show and the renderer draws
};

inline constexpr std::uint32_t kNoSkyMesh = 0xFFFFFFFFu;
inline constexpr std::uint32_t kNoSky = 0xFFFFFFFFu;
// Celestial::flags. INTERIOR: no body and no sky light comes in but through the portals.
inline constexpr std::uint32_t kCelestialInterior = 1u;

struct CelestialBody {
    float3 toward;                    // unit, STAGE space
    float angular_radius = 0.0f;      // radians: the penumbra, and the disc the eye sees
    float3 illuminance;               // lux on a face square to it, linear Rec.709
    CelestialKind kind = CelestialKind::Sun;
    std::uint32_t sky_mesh_material = kNoSkyMesh;  // the painted body it stands for in the sky's model
    std::uint32_t spare[3] = {};
};
static_assert(sizeof(CelestialBody) == 48);

// A window of a room: the light from outside that comes by one place.
struct CelestialPortal {
    float3 toward;
    float angular_radius = 0.0f;
    float3 illuminance;
    std::uint32_t spare = 0;
};
static_assert(sizeof(CelestialPortal) == 32);

// A scripted change of the light, the only kind there is.
struct CelestialPhase {
    float3 light;                     // what the bodies' illuminance is times
    float sky = 1.0f;                 // and the sky's
    float exposure_low = 0.0f;
    float exposure_high = 0.0f;
    std::uint32_t id = 0;             // from 1; 0 is the stage's own light
    std::uint32_t spare = 0;
};
static_assert(sizeof(CelestialPhase) == 32);

// The record. A room's air (its haze) stays with the stage's medium (rt_stages.tsv), which nothing here repeats.
struct Celestial {
    static constexpr std::uint32_t kBodies = 4;
    static constexpr std::uint32_t kPortals = 8;
    static constexpr std::uint32_t kPhases = 4;

    CelestialBody body[kBodies];
    CelestialPortal portal[kPortals];
    CelestialPhase phase[kPhases];
    float4 sky_rotation[3];           // rows: a point of the sky's model, turned, is where the stage has it
    float sky_scale = 0.0f;           // cd/m2 a unit of the sky's cube
    float exposure_low = 0.0f;        // the least and the most luminance the eye settles to as white, cd/m2
    float exposure_high = 0.0f;
    std::uint32_t sky_radiance = kNoSky;  // the sky's cube, by its number in the pak
    std::uint32_t body_count = 0;
    std::uint32_t portal_count = 0;
    std::uint32_t phase_count = 0;
    std::uint32_t flags = 0;

    bool interior() const { return (flags & kCelestialInterior) != 0; }
    std::span<const CelestialBody> bodies() const { return {body, body_count}; }
    std::span<const CelestialPortal> portals() const { return {portal, portal_count}; }
    std::span<const CelestialPhase> phases() const { return {phase, phase_count}; }
};
static_assert(sizeof(Celestial) == 656);

// The stage's direction for one of the sky's, and back.
float3 sky_to_stage(const Celestial& stage, float3 in_sky);
float3 stage_to_sky(const Celestial& stage, float3 in_stage);

// A body with a disc of its own and a hard-edged shadow. A stage has one at most; the others (a planet, a lava sun, a
// galaxy's core) fill a part of the sky, are painted in its cube and light softly.
constexpr bool is_sun(CelestialKind kind) {
    return kind == CelestialKind::Sun || kind == CelestialKind::Moon || kind == CelestialKind::AuthoredSkySun;
}
// Which body is the stage's sun; kNoSun: none has a disc.
inline constexpr std::uint32_t kNoSun = 0xFFFFFFFFu;
std::uint32_t sun_of(const Celestial& stage);
// The body a stage's light comes from: its sun, else the brightest of the bodies that fill a part of its sky (a lit
// planet, a lava sun, a galaxy's core) by the luminance of its light, as Battlerock has its planet and Melty Molten its
// suns of lava; kNoSun: none (a room).
std::uint32_t key_of(const Celestial& stage);
// The wide body across the sky from wide body `key` (its way within 5 degrees of the other's, reversed): a stage between
// two such is lit from both sides, each surface by the one it faces (Melty Molten's lava suns); kNoSun: none.
std::uint32_t opposite_of(const Celestial& stage, std::uint32_t key);
// What is wrong with a record read from a pak of so many skies; null: nothing (celestial.rs `check`, rule for rule).
const char* celestial_fault(const Celestial& stage, std::uint32_t skies);

// What a stage's air and its stars take from its sky, in the stage's space and cd/m2 (pbr_pack.rs StageSky).
struct StageSky {
    float3 zenith;                    // the sky's mean light overhead, about the horizon and underfoot, its bodies left out
    float star_density = 0.0f;        // the catalogue's stars a steradian
    float3 horizon;
    std::uint32_t star_seed = 0;
    float3 nadir;
    std::uint32_t sun = kNoSun;       // sun_of the record
    float3 air_low;                   // the tint an area may give the stage's air, channel by channel over the air's own
    float air_density = 1.0f;         // and the most times its own density
    float3 air_high;
    float lighting = 0.0f;            // the lighting sky's least mean, cd/m2 (celestial.tsv lighting); 0: the drawn sky as it is
};
static_assert(sizeof(StageSky) == 80);

// What an area of a stage asks for. The game's areas carry lights with directions of their own (a sun for each planet,
// for each side of a ship); all of that a stage here takes is the tint and the density of its air.
struct AreaLight {
    float3 tint{1.0f, 1.0f, 1.0f};    // over the stage's own air
    float density = 1.0f;
    float3 toward;                    // read by nothing: no area turns a sun or adds one
    float3 light;
};
struct AirGrade {
    float3 tint{1.0f, 1.0f, 1.0f};
    float density = 1.0f;
};

// A stage's light as every pass takes it: the surfaces' light and its shadow, the disc, the reflections of it, the flare
// and the bloom all ask this object, and it has one answer for as long as the stage is loaded. Nothing here takes a
// camera or a player.
class StageLight {
public:
    struct Sun {
        float3 toward{0.0f, 1.0f, 0.0f};
        float angular_radius = 0.0f;
        float3 illuminance;           // lux; 0: the stage has no disc
        std::uint32_t body = kNoSun;
        CelestialKind kind = CelestialKind::Sun;
        bool both_ways = false;       // key() alone: a wide body whose like stands across from it (opposite_of)
    };

    // Takes a checked record (PbrPak::stage). Nothing, with why: the record breaks the rule of one sun.
    static std::optional<StageLight> resolve(const Celestial& stage, const StageSky& sky, std::string& why);

    const Sun& sun() const { return sun_; }
    // The light the stage is lit by from outside (key_of): its sun where it has one, else its brightest wide body, with
    // that body's way, size and light. The disc, the flare and the sun's maps read sun(); a traced key light reads this.
    const Sun& key() const { return key_; }
    // A way of the stage's in the camera's space: the view's turn alone. The sun a pass reads is this one's.
    static float3 to_eye(const float3 (&view)[3], float3 in_stage) {
        return {dot(view[0], in_stage), dot(view[1], in_stage), dot(view[2], in_stage)};
    }
    // The stage's air inside an area, `inside` 0 to 1: what it asks for, held to the stage's bounds.
    AirGrade air(const AreaLight& area, float inside) const;
    // What the passes of a frame took as the way to the sun, in the stage's space: null, or why one of them is wrong.
    const char* fault(std::span<const float3> taken) const;

private:
    Sun sun_;
    Sun key_;
    float3 air_low_, air_high_;
    float air_density_ = 1.0f;
};

// The stage's light as it is now. The record itself never changes: a phase scales what the bodies and the sky give and
// moves the eye's range, and no phase can turn a body.
class CelestialState {
public:
    // A new stage, with its own light.
    void load(const Celestial& record);
    // Goes over to a phase of the record in so many seconds (0: at once); 0 is the stage's own light. False: the record
    // lists no such phase, and nothing changes.
    bool set_phase(std::uint32_t id, float seconds);
    void advance(float seconds);

    const Celestial& record() const { return record_; }
    float3 illuminance(std::uint32_t body) const;
    float sky_scale() const;
    float exposure_low() const;
    float exposure_high() const;
    bool settled() const { return time_ >= length_; }
    // What the record's light is times now.
    CelestialPhase now() const;

private:

    Celestial record_;
    CelestialPhase from_, to_;
    float time_ = 0.0f, length_ = 0.0f;
};

// The one call a scripted event makes (a sunrise, a boss's phase).
inline bool celestial_set_phase(CelestialState& state, std::uint32_t id, float seconds) { return state.set_phase(id, seconds); }

}  // namespace galaxy::pbr
