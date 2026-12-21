// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Each stage's ray tracing numbers: the pak's NebulaData/RtStages.tsv, cooked from crates/nebula-import/data/
// rt_stages.tsv (a mod's pack may lay rows of its own over it; nebula-import cook/rt_data.rs checks every cell).
// Tab-separated, '#' lines are notes, a header row names the columns (any case, '_' as ' '); an empty cell keeps the
// default:
//   stage          the stage's name as the game names it (any case)
//   sun            for a stage with no light record in the pak (a mod's; every stage of the game has one, which names its
//                  sun): auto, object and key (the game's visible sun, else its sky's brightest part, else overhead),
//                  none (no sun traced), or three numbers: the direction toward the sun in the stage's world
//   sun gain       multiplies the sun's light (0 to 4; rt_records.h, rt_stage_light)
//   sun size       the tangent of the sun disc's half angle (0 to 0.2)
//   ambient gain   multiplies the sky's light, in the display's encoding (0 to 4)
//   sky gain       multiplies the sky dome as light (0 to 4)
//   exposure low, exposure high   the stage's exposure's limits, lux (the lamps' strength against the scene)
//   air            the extinction of the air that scatters light toward the eye, per unit (0 to 0.01; none: space)
//   air colour     three numbers 0 to 1: the share of red, green and blue its particles scatter, the rest they take
//                  in (a desert's dust takes blue: its haze golden); empty white, 1 1 1
//   water          the kind of water the stage has (water_plan.h WaterKind): sea, lagoon, fresh, cave or still
//   water clear    green's 1/e way under water, units
//   shadow sets    keep: the light sets' own shadows stay drawn
#pragma once

#include <cstdint>

#include "galaxy/render/water/water_plan.h"
#include <string_view>
#include <unordered_map>

namespace galaxy::render::core {

struct RtStage {
    enum class Sun : std::uint8_t { Auto = 0, Object = 1, Key = 2, None = 3, Fixed = 4 };
    Sun sun = Sun::Auto;
    float direction[3] = {0.0f, 1.0f, 0.0f};  // Fixed: toward the sun in the stage's world, unit length
    float sun_gain = 1.0f;
    // About 1 degree (RT-ZERO-CIRCLE-SPEC 3.1): softer than Earth's sun, so the worlds' contact shadows read soft
    // and lush rather than as hard binary edges.
    float sun_size = 0.0175f;
    float ambient_gain = 1.0f;
    float sky_gain = 1.0f;
    // How much of the dome's hue the lighting sky takes (rt_glue.cpp, the lighting sky), the game's own ambient's hue the
    // rest: 1 a sky that lights its world (a day's blue), 0 a painted backdrop whose colour the game never lights by
    // (Bonefin's navy nebula: by its blue the brown asteroids read blue-black and the bones in the water ball sky blue,
    // RTAAA-014, RTAAA-017).
    float sky_hue = 1.0f;
    float exposure_low = 40.0f;
    float exposure_high = 150.0f;
    float air = 0.0f;
    float air_colour[3] = {1.0f, 1.0f, 1.0f};
    float water_clear = 1770.0f;
    // How much of its own colour the water's loss takes (rt_common.hlsli rt_water_hue): 1 red first, as a sea's (a white
    // bed under a few metres of it cyan); 0 a grey loss, as the game draws its water balls with no absorption at all
    // (Bonefin's arena: its bones read sky blue under the sea's hue where the game shows them grey-green).
    float water_hue = 1.0f;
    // The stage's water (water_plan.h kWaterOptics): its colour as it grows with the way through it. Its hue share is the
    // kind's unless the row's water hue says otherwise.
    water::WaterKind water_kind = water::WaterKind::Sea;
    // The code-drawn water's waves (OceanBowl, OceanRing, OceanSphere: no material row in rt_water.tsv), 0.01 to 1 of the
    // open sea's (rt_waves.hlsli sea_calm).
    float wave_scale = 1.0f;
    bool shadow_sets_kept = false;
};
inline constexpr RtStage kRtStageDefaults{};

// The owner's looks over the cooked rows, laid over them as each is read (the rows are cooked into the pak by the importer;
// these change no pak). Star Festival's night (PeachCastleGardenGalaxy) was lit as a day: its ambient gain 1.6, on the display's
// encoding (rt_records.cpp), is 1.6^2.4 = 3.1 times the light, its sky gain 3 and its moon (the stage's sun) at 1.15; the street
// washed out and the lamps and Star Bits cast no pool of their own on the stones. Now ambient 1.0, the sky's light 0.55 (the shade
// still read, not black) and a soft moon at 0.42; the sky dome, the lamps and the Star Bits as they are. The stage's name lower case.
struct RtStageLook {
    const char* stage;
    float ambient_gain, sky_gain, sun_gain;
};
inline constexpr RtStageLook kRtStageLooks[] = {{"peachcastlegardengalaxy", 1.0f, 0.55f, 0.42f}};

class RtStageTable {
public:
    // Replaces the rows with the text's; returns how many were read. A cell out of its range is held to it. A row of
    // kRtStageLooks takes its look's ambient, sky and sun gains.
    std::size_t read(std::string_view text);
    // The stage's row, or null for a stage without one.
    [[nodiscard]] const RtStage* find(std::uint32_t hash) const noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return rows_.size(); }

private:
    std::unordered_map<std::uint32_t, RtStage> rows_;
};

// The particle effects that are lights: the pak's NebulaData/RtEffects.tsv, cooked from crates/nebula-import/data/
// rt_effects.tsv (a mod's pack may lay rows over it; cook/rt_data.rs checks every cell). Columns: effect (its
// ParticleNames.bcsv name), class, luminance (cd/m^2 of a particle's face at full colour; 0: no light), behaviour (how
// its light moves: the game's own particles move it, so the renderer reads none), and shape where it has the column
// ("bubble": each particle a gas bubble, which the tracer draws as a sphere of the clear layer, rt_glue.cpp
// rt_scene_items; any other value or none: the game's sprite).
struct RtEffect {
    float luminance = 0.0f;
    bool bubble = false;
};

class RtEffectTable {
public:
    // Replaces the rows with the text's; returns how many it keeps: those that give light and the bubbles. A luminance
    // out of 0 to 100000 is held to it.
    std::size_t read(std::string_view text);
    // The effect's row by rt_effect_hash, or null.
    [[nodiscard]] const RtEffect* find(std::uint32_t hash) const noexcept;

private:
    std::unordered_map<std::uint32_t, RtEffect> rows_;
};

// An effect's name as the frame list names its draws (NebulaFrameItem.source_hash, MotionSignal::effectName): FNV-1a
// over "effect/" and its name, lower case.
[[nodiscard]] std::uint32_t rt_effect_hash(std::string_view name) noexcept;
// The effect's row from the pak's table (set_rt_effect_table), or null: an effect that gives no light.
[[nodiscard]] const RtEffect* rt_effect_row(std::uint32_t hash) noexcept;

// A material's name as the game names its draws (ModelData.cpp setResourceName): FNV-1a over its letters in lower case,
// carried on from `hash` (its model's resource hash: the file's stem and "/").
[[nodiscard]] std::uint32_t rt_name_hash_on(std::uint32_t hash, std::string_view name) noexcept;
// The hash rt_name_hash_on carried on from, given its answer and the name: FNV-1a undone (its prime is odd, so it has an
// inverse modulo 2^32).
[[nodiscard]] std::uint32_t rt_name_hash_before(std::uint32_t hash, std::string_view name) noexcept;

// A stage's name as the rows are found by: FNV-1a over its letters in lower case, 32 bits; 0 for no name.
[[nodiscard]] std::uint32_t rt_stage_hash(std::string_view name) noexcept;

// The stage being played (rt/rt_stage.h note_rt_stage) and its row from the pak's table (set_rt_stage_table); the
// defaults where it has none.
[[nodiscard]] std::uint32_t rt_stage_now() noexcept;
[[nodiscard]] const RtStage& rt_stage_row(std::uint32_t hash) noexcept;

}  // namespace galaxy::render::core
