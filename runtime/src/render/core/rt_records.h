// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The pak's surfaces and suns as the tracer takes them (NebulaData/Surfaces.npbr, pbr/pbr_pak.h): which cooked 64-byte
// record a model's material is, which of the draw's maps it reads, its colour as the game has it at this draw, and the
// one sun of a stage. The records a frame's draws use follow its items, each written once (RtRecordList).
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "galaxy/render/pbr/pbr_pak.h"
#include "render/core/rt_record.h"
#include "render/core/rt_stages.h"

namespace galaxy::render::core {

// What a stage's record says of its light, the same for as long as the stage is played.
struct RtStageRecord {
    // Its key light in the stage's world (StageLight::key): its sun, else its brightest wide body (Battlerock's planet,
    // Melty Molten's sun of lava); one with no body (pbr::kNoSun) is a room, lit through its portals alone.
    pbr::StageLight::Sun key;
    pbr::float3 sky;                                // its sky's mean light with its bodies left out, 1 = 100 cd/m2
    float white_low = 0.0f, white_high = 0.0f;      // the least and the most luminance the eye settles to as white, cd/m2
    float lighting = 0.0f;                          // the lighting sky's least mean, cd/m2 (celestial.tsv lighting)
    // A room (no sun): its light falls from above. Where a portal of it comes from above (toward.y at least
    // kRtPortalFromAbove) the brightest such is `key`, traced as a sun is, soft by the portal's width: what stands in the
    // room casts a shadow. Every other portal lights it evenly (rt_room_key); a room of level windows alone so.
    bool room = false;
    // The brightest of its wide bodies besides the key (a planet below, a sea of lava): it lights too, from where it
    // lies in the lighting sky (rt_sky.hlsli). Black: none.
    pbr::float3 fill_toward{0.0f, -1.0f, 0.0f};
    float fill_radius = 0.0f;                       // radians
    pbr::float3 fill_light{0.0f, 0.0f, 0.0f};       // lux on a face square to it
    // Where the table's turn (celestial.tsv `turn`) puts the sky model's up, in the stage's world. The record's sun and
    // the sky's light are turned so; the sky the game draws is brought to it (rt_sky_tilt).
    float sky_up[3]{0.0f, 1.0f, 0.0f};
};
// The turn, in the stage's world, that brings a drawn sky's own up (`drawn_up`: the model's up as the game places it) to
// the table's (`table_up`): the rows of a rotation about the line square to both. Identity where they agree within a
// degree (the game turns it so itself) or stand more than 45 apart (another way to hold the model, not a tilt).
void rt_sky_tilt(const float drawn_up[3], const float table_up[3], float (&rows)[9]) noexcept;
inline constexpr float kRtPortalFromAbove = 0.25f;
// The key of a room by its portals (none: unchanged).
void rt_room_key(RtStageRecord& record, std::span<const pbr::CelestialPortal> portals) noexcept;
// Takes the stage's second body from `bodies`: the brightest wide one that is not the key. None where the key already
// lights from both ways, or the stage is a room.
void rt_second_body(RtStageRecord& record, std::span<const pbr::CelestialBody> bodies) noexcept;

// The luminance that is white on a stage with no record (a mod's): the sky picture's own unit.
inline constexpr float kRtWhiteDefault = 100.0f;

// A stage's light as every pass takes it: the sun's on a white face square to it, the lighting sky's mean, both in the
// scene's units (1 is white), and `white`, the luminance that is white (cd/m2). One number a stage, for every source of
// light: a luminance L shows as L / white, and a lamp's E lux on a white face as E / (pi white).
struct RtStageLight {
    float sun[3], sky[3];      // sky: the lighting sky's mean
    float glow[3];             // the part of that mean the soft glow gives (rt_sky.hlsli), past the drawn sky
    float drawn = 1.0f;        // the share of the drawn picture in the lighting sky (the row's gains)
    float white = kRtWhiteDefault;
    float air[3]{};            // what a closed place's own air carries (rt_room.hlsli): what the game lays there, a room's by its row's gains
    float body[3]{};           // the second body's light where it lies (fill_light), the scene's units
    float body_rim = 1.0f;     // the cosine of its radius
    float held = 0.0f;         // the share of its saturation the sky's light has given up (rt_white_held)
    float taken = 0.0f;        // the share of the lighting sky a day's sun keeps from bodies (kRtSunToSky); mirrors see it all
    bool day = false;          // a day's sun under a sky drawn brighter than the stage's least: its shade is never green or warm
};
// The share of its saturation the sun's and the sky's light each give up so that a white face stays near white. `sun`:
// the sun's light on a face square to it (black: none), `sky`: the lighting sky's mean. The sky alone (open shade) has
// its most channel at kRtShadeTint times its least at the most, and so has the sun by itself. A level face under the sun
// half way up and the sky: under a white day's sun (warm or neutral, within kRtShadeTint) at kRtWhiteTint at the most;
// under a night's, or a sunset's or lava's own colour, at kRtShadeTint; under any warm sun red is the most (never green
// or cyan). The sky gives up first, the sun only where no sky's share does it. Each keeps its luminance. Mirrors and the
// eye see the sky as it is: only what lights a body takes this.
inline constexpr float kRtShadeTint = 1.35f, kRtWhiteTint = 1.12f, kRtFullSun = 0.7071f;
struct RtWhiteHeld {
    float sun = 0.0f, sky = 0.0f;  // 0: all of its colour is kept; 1: grey
};
[[nodiscard]] RtWhiteHeld rt_white_held(const float sun[3], const float sky[3]) noexcept;
// By day, the least the sun lays on level ground (half way up the sky) over what the sky gives beside it: bodies take
// the light of the sky they are seen under, never more than the sun's, so its shadows are half as bright as the ground
// about them at the most. At 4.5 a sky drawn at 0.55 of white gave 0.22: what faced away from the sun was near black
// before bright clouds (Honeyhive's hill, Dusty Dune's sand balls).
inline constexpr float kRtSunToSky = 1.0f;
// RtStageLight::taken and day as the shaders have them (rt_frame.hlsli g_sun_light.w): 0 no such day, else 1 and the share.
[[nodiscard]] constexpr float rt_day_word(const RtStageLight& light) noexcept { return light.day ? 1.0f + light.taken : 0.0f; }
// A particle's colour in one channel where its map reads `map` (particle.hlsl's colour modes). A lamp's light takes the
// hue at its bright core (the map whole), not the map's mean, where a coloured rim rules: the ghost candles' white
// flames lit their halls saturated blue.
[[nodiscard]] constexpr double rt_particle_seen(unsigned mode, double prm, double env, double map) noexcept {
    switch (mode) {
    case 1u: return map;                                               // the texture's own
    case 2u: return map * prm;                                         // prm by it
    case 3u: return prm + (1.0 - prm) * map;                           // prm to white by it
    case 4u: return env + (prm - env) * map;                           // env to prm by it
    case 5u: return env + map * prm < 1.0 ? env + map * prm : 1.0;     // env and prm by it
    default: return prm;                                               // prm (not given)
    }
}
// A lamp's hue at one particle: its colour where its map is whole (`map` over `top`, the map's brightest channel), so
// the bright core gives the light its colour and not the mean of core and rim.
[[nodiscard]] constexpr double rt_lamp_hue(unsigned mode, double prm, double env, double map, double top) noexcept {
    return rt_particle_seen(mode, prm, env, top > 0.0 ? map / top : 1.0);
}
// A cool flame's light is pale: a ghost candle's core is drawn nearly white by its overlapping sprites, its blue only a
// rim, and by one sprite's hue it threw saturated blue over a ship's deck. `hue` has its brightest channel 1; where a
// flame's light is bluer than red, no channel is left under kRtCoolFlameLeast. A warm fire keeps its orange.
inline constexpr double kRtCoolFlameLeast = 0.75;
constexpr void rt_pale_cool_flame(double (&hue)[3]) noexcept {
    if (hue[2] > hue[0]) {
        for (double& c : hue) {
            c = c < kRtCoolFlameLeast ? kRtCoolFlameLeast : c;
        }
    }
}
// The stage's light, the eye settled to it. The sun: what gives a white face square to it white with kRtSkyShare of
// sky beside it (as the game's own ambient stands to its key, and a clear day's sky to its sun), darker only where the stage
// is darker than the eye settles to; by the row's sun gain. The lighting sky: the drawn sky as measured (`dome`; null: none
// yet, the record's mean of it), and where that alone is dimmer than the stage's least (celestial.tsv lighting, at its word;
// with none kRtOpenShare in the open and what the game lays about the player, in a room kRtRoomShare) a soft glow of its hue up to it, less of the hue the less light the drawn sky gives (a starfield
// colours no shade); by the row's sky and ambient gains. No `record` (a mod's stage): an even white sun, the least
// kRtSkyShare.
// `place`: the light the game itself lays on things where the player is, over white (RenderCore::rt_room), or null. In a room it stands for the
// lamps, the fire and the windows, and the row's sky and ambient gains say how much of it is left beside those that are traced.
[[nodiscard]] RtStageLight rt_stage_light(const RtStageRecord* record, const RtStage& row, const float* dome, const float* place = nullptr) noexcept;
inline constexpr float kRtSkyShare = 0.127f;
// A room with no sun in it: its even light on a white face, the middle of the display's scale (0.5 encoded).
inline constexpr float kRtRoomShare = 0.214f;
// The least mean the lighting sky of an open stage has, in the white's units, where its row gives none (celestial.tsv lighting): under a
// black sky the shaded side of things stays readable (space play: a mine's walls, a planet's far side).
inline constexpr float kRtOpenShare = 0.22f;
// Where the drawn sky itself gives little (space), the least is what the game lays on things at that place in the mean, up to
// this much: the far side of a planet the game lights is no night. Good Egg's reference has its shade at 0.32 of the sunlit grass,
// and the game's own light there is 0.30 of white; at the bare least it was 0.2, and a marble floor's warm squares went grey.
inline constexpr float kRtPlaceMost = 0.45f;
// Under a low sun the eye settles to the sky: level ground has at least this much of white from sun and sky together, the sky's part
// kRtPlaceMost at the most. Buoy Base's sun stands 12 degrees up: without this, what faces away from it has a tenth of white.
inline constexpr float kRtLevelShare = 0.62f;

class RtSurfaces {
public:
    // Takes a copy of the section's bytes. False, with why, and nothing held: the pak has none, or it is damaged.
    bool open(std::string_view bytes, std::string& why);

    [[nodiscard]] std::size_t record_count() const noexcept { return pak_ ? pak_->records().size() : 0u; }
    [[nodiscard]] const pbr::SurfaceRecord& record(std::uint32_t n) const noexcept { return pak_->records()[n]; }
    // A material's record and its maps by the material's own map numbers; `images`: what each of those shows
    // (NebulaTexture.image_id, 0 none). No record: the pak has none for it, or its colour's map is not one of them.
    [[nodiscard]] RtRecordUse use_of(std::uint64_t model, std::uint32_t material, std::span<const std::uint64_t> images) const noexcept;
    // The stage's record by rt_stage_hash. Nothing: the pak does not know the stage.
    [[nodiscard]] std::optional<RtStageRecord> stage(std::uint32_t stage) const noexcept;

private:
    std::vector<pbr::SurfaceRecord> bytes_;  // the section, on sixteen bytes
    std::optional<pbr::PbrPak> pak_;
    std::unordered_map<std::uint32_t, RtStageRecord> stages_;
};

// The pak's (rt/rt_stage.h set_rt_surfaces): written once before the renderer starts, read only after.
[[nodiscard]] const RtSurfaces& rt_surfaces() noexcept;

// The values a draw's record follows: the game's, `live`, but for a part it holds switched off (`held_off`: the Observatory's before a
// Grand Star lights them), whose record keeps the file's paint; the material makes slate of that (rt_material.hlsli kItemOffShade).
[[nodiscard]] constexpr const std::uint32_t* rt_record_values(bool held_off, const std::uint32_t* live) noexcept {
    return held_off ? nullptr : live;
}

// The record in the colours the game has at this draw: `cooked` and `live` are what its program gives for the file's own
// values and for the draw's, in the art's encoding. A channel is times what it became, and where the file's is too dark
// to say how many times, it is what was added. The same colours: the same record, bit for bit.
[[nodiscard]] pbr::SurfaceRecord rt_record_live(const pbr::SurfaceRecord& cooked_record, const float cooked[3], const float live[3]) noexcept;

// Item word 11 (RtLook::look) of a draw that has a record: its class and flags the look's own, its roughness and metal the
// record's. The primary surface and every whole hit shade from the record; the reference's mirror lobe, the walks that read
// a hit by its words alone and the raster's passes read this word. Left to the look's own numbers the picture and the path
// traced truth it is judged by were two materials (the Observatory's silver ring: a mirror and matt paint). A clear class
// keeps its own: there the metal is a pane's silvering and the roughness names a kind of water (rt_common.hlsli).
std::uint32_t rt_look_of_record(std::uint32_t look, const pbr::SurfaceRecord& record) noexcept;

// The one rule for every crystal and jewel of the game (glass of the gem substance's index, kRtGemLeast hundredths over 1, up): cut
// stone of index 1 + kRtGemIndex / 100, `tint` of the hue in what passes through it once (rt_transmit.hlsl) and `body` of the light
// scattered inside it in that hue. A gem the game draws over what is behind it is clear: a tint that is seen and no more, what it holds
// in its own colours. One the game draws solid (a Star Bit, a door's jewel), or whose row keeps half its hue or more (a Star Bit that
// fades), is dyed through, and a little is seen through it. A solid one's tint is 255 of 255, the mark the shaders know it by.
struct RtGemLaw {
    float tint, body;
};
inline constexpr RtGemLaw kRtGemClear{0.65f, 0.05f}, kRtGemDyed{0.95f, 0.55f};
// How much of the clear law's tint a stone shows by the tint keep of its row: kRtGemShown at kRtGemKeep and under, whole from
// kRtGemKeep / kRtGemShown up (Space Junk's; a crystal box's between).
inline constexpr float kRtGemShown = 0.7f, kRtGemKeep = 0.10f;
// The body's byte of a stone that is a hollow shell (rt_inner_wall): no body. Its thin wall holds no light of its own and mirrors no studio, or
// both stood as a haze before what is in it (Gateway's bell).
inline constexpr std::uint32_t kRtGemHollow = 1u << 8u;
// A deep stone (the rolling rock's ruby): dyed through as a dyed one, but its colour is in what passes and is thrown back, not in light
// scattered in it, which stood over its facets as one even red. Its row says so by a body under kRtGemDeepRow of 254, with its hue kept whole.
inline constexpr RtGemLaw kRtGemDeep{0.95f, 0.28f};
inline constexpr std::uint32_t kRtGemDeepRow = 20u;
inline constexpr std::uint32_t kRtGemLeast = 55u, kRtGemIndex = 78u;

// Whether a draw of item words 11 (`look`) and 15 (`index`) is a gem.
[[nodiscard]] bool rt_is_gem(std::uint32_t look, std::uint32_t index) noexcept;
// A mesh as a hull: its box, its corners, and the volume its triangles enclose, under 0 where they are wound the other way round.
struct RtHull {
    float min[3], max[3];
    std::uint32_t corners;
    double volume;
};
// `sheen` holds the near walls of the crystal whose `walls` are the far ones. The game draws a coin's cage and an item's box in two hulls
// of one shape: the glass turned inside out, so its far walls alone show, over a copy of the frame, and a sheen on its near walls, which
// the tracer leaves out. The eye met the far walls first: no near facet mirrored or bent anything, and what the crystal holds stood
// before it.
[[nodiscard]] bool rt_near_hull(const RtHull& walls, const RtHull& sheen) noexcept;
// `inner` is the inner wall of the crystal whose far walls are `walls`: a hull the tracer leaves out, wound as they are, a little inside
// them. The crystal is then hollow, a bell of glass with air in it (Gateway's, about the Grand Star), and is no solid stone to be entered
// by its near walls: what stands in its air would be met by no look.
[[nodiscard]] bool rt_inner_wall(const RtHull& walls, const RtHull& inner) noexcept;

// A gem's item words 12 (its colour: the row's, or the hue the game gives this draw, in what its record lets through or in
// its gain: a Star Bit's is set at run time), 15 (its index and tint) and 23 (its body). One drawn solid is met by every ray as a polished stone of its
// colour with a little of its own light, and `record` is made so; the eye sees it through the clear layer.
void rt_gem(bool drawn_solid, std::uint32_t& colour, std::uint32_t& index, std::uint32_t& optics, pbr::SurfaceRecord& record) noexcept;

// Glass that is no gem, no ice and no water (item word 11 `look`), whose record lets a hue through: it lets that through, whole (a star
// ball's gold). Item words 12 and 15; a window's record has no hue, and keeps its row's.
void rt_glass_hue(std::uint32_t look, std::uint32_t& colour, std::uint32_t& index, const pbr::SurfaceRecord& record) noexcept;

// The records of a frame, each once.
class RtRecordList {
public:
    void clear() noexcept {
        records_.clear();
        first_.clear();
        next_.clear();
    }
    [[nodiscard]] std::size_t size() const noexcept { return records_.size(); }
    // Its number, from 0.
    std::uint32_t add(const pbr::SurfaceRecord& record);
    // Writes them after `items` on 64 bytes: the number of the first as a shader loads it (its first byte over 64).
    std::uint32_t append_to(std::vector<std::uint32_t>& items) const;

private:
    std::vector<pbr::SurfaceRecord> records_;
    std::unordered_map<std::uint64_t, std::uint32_t> first_;  // by their words' sum: the last added, from 1
    std::vector<std::uint32_t> next_;                         // another of the same sum, from 1
};

}  // namespace galaxy::render::core
