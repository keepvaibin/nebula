// SPDX-License-Identifier: GPL-3.0-only
// A stage's sun, moons and planets: one fixed record, read as the stage loads and the same until the next one does. The
// light on the ground, its shadow, the disc the eye sees and the flare read one `toward`, in the stage's own space;
// nothing here knows the camera, the player or an area. The importer cooks the records (crates/nebula-import/data/
// celestial.tsv, cook/celestial.rs) and refuses a stage that has none (C-14); celestial_golden.txt holds both sides to
// the same bytes.
//
// Units: lux and cd/m2. 314 lux light a white wall to 100 cd/m2, the scene's 1.0.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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
    std::uint32_t sky_radiance = kNoSky;  // the sky's cube, by its number in the file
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

// Every stage's record, read from the importer's file (`NCEL`) and checked: a faulty file is refused whole, with why.
class CelestialFile {
public:
    static std::optional<CelestialFile> read(std::span<const std::byte> bytes, std::string& why);

    // The record of a stage by the game's own name for it; null: there is none, and the caller must not go on without.
    const Celestial* stage(std::string_view name) const;
    // A sky cube's name (the model it was cooked from); empty for kNoSky.
    std::string_view sky_name(std::uint32_t sky) const;
    std::size_t size() const { return stages_.size(); }

private:
    struct Named {
        std::string name;
        Celestial record;
    };
    std::vector<Named> stages_;
    std::vector<std::string> skies_;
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

private:
    CelestialPhase now() const;

    Celestial record_;
    CelestialPhase from_, to_;
    float time_ = 0.0f, length_ = 0.0f;
};

// The one call a scripted event makes (a sunrise, a boss's phase).
inline bool celestial_set_phase(CelestialState& state, std::uint32_t id, float seconds) { return state.set_phase(id, seconds); }

// A sky's light for every direction, its stars apart (`NSKY`, cook/sky_hdr.rs): what celestial_sky.hlsl reads. The
// spans stand in the bytes given.
struct SkyCube {
    static constexpr std::uint32_t kStarCells = 64;  // a face's cells a side
    struct Cell {
        std::uint32_t first, count;
    };
    struct Star {
        float3 toward;                // in the sky's own space
        std::uint32_t light;          // three of nine bits and an exponent of five
    };
    static_assert(sizeof(Cell) == 8 && sizeof(Star) == 16);

    std::uint32_t side = 0;
    float3 fill;                      // its mean light with its bodies left out, for what asks one number
    std::span<const std::uint32_t> light;      // six faces (D3D's order) of side x side, shared exponent
    std::span<const std::uint8_t> bodies;      // a bit a texel: a body's, which lights by its own record
    std::span<const Cell> cells;               // by face, row and column
    std::span<const Star> stars;

    // `bytes` starts at an address a word can stand at.
    static std::optional<SkyCube> read(std::span<const std::byte> bytes, std::string& why);
};

}  // namespace galaxy::pbr
