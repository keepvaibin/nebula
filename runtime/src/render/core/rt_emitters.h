// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The frame's emitters as the lights pass reads them (rt_lights.hlsl, rt_common.hlsli emitter_light): the game's lamps
// (an actor's point light, the star core, a mod's light; rt_game_bridge.h NebulaRtLight), each a sphere in the scene
// camera's eye space whose colour is what it adds at a surface as a share of that surface's own colour at its own
// radius, r^2 / (d^2 + r^2) from there, until its reach. Then the screen's tiles each with the emitters that reach it
// (16 pixels a tile; past eight, the tile's four strongest first; an emitter that gives no light in none), and for the
// reservoirs the frame before's emitters
// by what they are. No GPU, no Windows: tested offline (rt_walk_tests.cpp).

#include "render/core/rt_cone.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <span>
#include <unordered_map>
#include <vector>

namespace galaxy::render::core {

inline constexpr float kRtUnitsPerMetre = 100.0f;
inline constexpr std::uint32_t kRtEmitterTile = 16u;  // pixels a tile's side (g_grid.z)
inline constexpr std::size_t kRtMostEmitters = 512u;  // NEBULA_RT_MAX_LIGHTS
// A lamp's beam (RtEmitter::kind): a disc that sends its light one way, soft at its edge and fading to its reach
// (rt_common.hlsli emitter_light). Its shape bits 0-2 kRtShapeBeam, bits 4-31 its way (octahedral, 14 bits each); its
// kind word's bits 16-31 its spread (RtLamp::spread) in 1/kRtBeamSpreadUnit. With no spread (the game's light volumes)
// it is as wide as its disc all along (a searchlight's) and its colour is the share of a surface's colour it adds in
// the beam; with one it is a cone (a headlamp's, a boss's eye beam) whose radius grows by the spread a unit along it,
// its light spread over the cone's width, and its colour from a true candela (finish).
inline constexpr std::uint32_t kRtEmitterBeam = 3u;
inline constexpr std::uint32_t kRtShapeBeam = 6u;
// A sphere's (shape bits 0-2 zero) bit 3: its light is inside its own body (a being's glow by its model's root: Fire
// Mario's, Boo Mario's, a Luma's), so it lights no part of its slot, glowing or not (rt_common.hlsli emitter_light).
// Its other parts took the lamp at their own middle as a light outside them, Fire Mario's cap and overalls lit orange
// from within (C5). A disc's bit 3 is its two sides.
inline constexpr std::uint32_t kRtShapeOwnBody = 8u;
inline constexpr float kRtBeamSpreadUnit = 4096.0f;
// A spotlight (RtEmitter::kind): a point lamp that sends its light about one way (a headlamp's, a flashlight's pool),
// whole within its inner cone, none past its outer, a soft rim between (rt_common.hlsli emitter_light), its candela a
// true intensity on its axis and its falloff a lamp's. Its shape bits 0-2 kRtShapeBeam, bits 4-31 its way as a beam's;
// its kind word's bits 16-23 the inner cone's half angle, bits 24-31 the outer's, in kRtSpotAngleStep degrees.
inline constexpr std::uint32_t kRtEmitterSpot = 4u;
inline constexpr float kRtSpotAngleStep = 90.0f / 255.0f;
// A cone of light's spot (rt_cone_of): its inner cone this share of its outer, the measured cone (a headlamp's 20 of
// 38 degrees).
inline constexpr float kRtSpotInnerShare = 20.0f / 38.0f;

// One emitter, 48 bytes (rt_common.hlsli emitter_light reads it so).
struct RtEmitter {
    float centre[3]{}, radius = 0.0f;  // the eye's space; the source's own radius
    float colour[3]{}, reach = 0.0f;   // collected: linear colour x candela; finished: the share of a surface's colour
                                       // at the source's radius; where its light ends
    std::uint32_t slot = 0xFFFFFFFFu;  // the draw slot of the body it belongs to (none: a lamp of no body)
    std::uint32_t kind = 0u;           // 0 a lamp the game asked, 1 a glowing mesh, 2 a particle effect's draw, 3 a beam
    std::uint32_t shape = 0u;          // a glowing mesh's shape (bits 0-2: 5 a disc) or a beam's; 0 a sphere
    std::uint32_t id = 0u;             // what it is from one frame to the next
};
static_assert(sizeof(RtEmitter) == 48u);

// A lamp as the game gives it: in the world, `reach` the distance where its light halves, `candela` 0 for the game's
// own (its intensity then follows from its reach), colour 0 to 1 sRGB.
struct RtLamp {
    std::uint64_t id = 0u;
    float position[3]{};
    float reach = 0.0f;
    float colour[3]{};
    float radius = 0.0f;
    float candela = 0.0f;
    std::uint32_t kind = 0u;            // RtEmitter::kind
    std::uint32_t slot = 0xFFFFFFFFu;   // the body it is (a glowing mesh's object): it never lights that body
    float direction[3]{};               // a beam's way from its disc (unit length, the world's)
    float spread = 0.0f;                // a cone's widening: its radius grows by this a unit along it (tan of its half
                                        // angle; 0 a beam as wide as its disc), its candela then a true intensity
    bool macro = false;                 // a landmark's light (the Comet Observatory's star core): the macro caps below
    bool own_body = false;              // a sphere inside its own body: lights none of its slot (kRtShapeOwnBody)
    float inner_degrees = 0.0f;         // a spot's (kRtEmitterSpot) inner and outer cones' half angles, along `direction`
    float outer_degrees = 0.0f;
};
// A lamp's caps: its candela, its body's radius, its reach (where it adds under a fiftieth of a lit surface). A
// landmark's (RtLamp::macro) lights a whole plaza: the star core's light reached 4000 units, a quarter of the
// Observatory's terraces, at a small lamp's caps.
inline constexpr float kRtLampMostCandela = 5000.0f, kRtLampMostRadius = 400.0f, kRtLampMostReach = 4000.0f;
inline constexpr float kRtMacroMostCandela = 200000.0f, kRtMacroMostRadius = 1200.0f, kRtMacroMostReach = 25000.0f;

// How much a lamp lights the view: its brightest channel by its candela (or its reach squared, the game's falloff,
// where it gives none) over its distance squared from the eye (`world_from_eye`'s last column), its own size added so
// a lamp at the eye stays finite. 0 for a lamp that is not a number.
inline float rt_lamp_score(const RtLamp& lamp, const float world_from_eye[3][4]) noexcept {
    double d2 = 0.0;
    for (unsigned c = 0; c < 3u; ++c) {
        const double d = double{lamp.position[c]} - world_from_eye[c][3];
        d2 += d * d;
    }
    const double bright = std::max({lamp.colour[0], lamp.colour[1], lamp.colour[2], 0.0f}) *
                          (lamp.candela > 0.0f ? double{lamp.candela} : double{lamp.reach} * lamp.reach);
    const double score = bright / (d2 + double{lamp.radius} * lamp.radius + 1.0);
    return std::isfinite(score) ? static_cast<float>(std::min(score, 3.0e38)) : 0.0f;
}

// A cone of light's shape, placement and RtCone: rt_cone.h.

// A glowing part's chain of `count` links (centres `at`, three floats each; `radius` each) as lamps along it: each
// link's share of the part's length, in its units. The length is the walk through the links from one end (the link
// farthest from their mean), each step to the nearest link not yet walked, and the end links' radii past it. That
// length is shared by the links' radii. Each link took twice its radius, the farthest of its vertices from its middle:
// a link about a bend or a thick part measured its cell's diagonal, and a rail bent about a cube's corners lit at up
// to 1.7 times its length (C6). A lone link keeps its diameter.
[[nodiscard]] std::vector<float> rt_chain_lengths(const float* at, const float* radius, std::size_t count);

// The lamps of `lamps` the list takes when it has room for `room`: all of them, else the `room` that light the view
// most (rt_lamp_score), in their own order. The rest are left out (the emitter list's cap), never the strongest.
template <class Lamp, class Score>
void rt_keep_strongest(std::vector<Lamp>& lamps, std::size_t room, Score score) {
    if (lamps.size() <= room) {
        return;
    }
    std::vector<float> scores(lamps.size());
    for (std::size_t n = 0; n < lamps.size(); ++n) {
        scores[n] = score(lamps[n]);
    }
    std::vector<float> sorted = scores;
    std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(room), sorted.end(), std::greater<float>());
    const float bar = room != 0u ? *std::min_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(room)) : 3.4e38f;
    std::size_t above = 0u;  // those over the bar all stay, then those at it until the room is full
    for (const float s : scores) {
        above += s > bar ? 1u : 0u;
    }
    std::size_t at_bar = room - std::min(room, above), kept = 0u;
    for (std::size_t n = 0; n < lamps.size(); ++n) {
        const bool keep = scores[n] > bar || (scores[n] == bar && at_bar != 0u);
        at_bar -= keep && !(scores[n] > bar) ? 1u : 0u;
        if (keep) {
            lamps[kept++] = std::move(lamps[n]);
        }
    }
    lamps.resize(kept);
}

// The stage's exposure, lux: the light a fully lit surface of it stands in, from its ambient and key brightness
// (0 to 1 each): 40 in the dark of space, where a glow carries far, to 150 on a bright day; or between a stage's own
// limits (rt_stages.h exposure low, exposure high).
[[nodiscard]] float rt_stage_exposure(float ambient, float key, float low = 40.0f, float high = 150.0f) noexcept;

// The colour a sun takes through a day's air at a height over the ground (rise: the sine of that height, 0 to 1): the
// air's Rayleigh scattering takes more blue than red out of its beam on the longer path of a low sun. Linear red,
// green and blue at a luminance of 1; an overhead sun is white.
void rt_sun_through_air(float rise, float out[3]) noexcept;

// The traced sun's height over the player's ground: `sun` (a unit direction toward it) turned up on its own bearing
// about `up` (a unit direction). A sun no one sees (`visible` false) under sin 18 degrees is lifted to sin 22 (a
// grazing sun stretches every shadow past the planet and lights the ground edge on), and any sun no one sees to
// `unseen_floor` where that is higher (the rise of the key light the game lights its ground by, at most sin 60):
// Beach Bowl's ground took 0.72 of the game's light at 22 degrees where its key stands at 35, Dusty Dune's 0.71 at
// 18.8 where its key stands at 60 (RTAAA-016). A sun the player sees keeps its own
// height, no lower than sin 4 (its shadows long, never endless). The bearing keeps the shadows pointing away from
// the sun in the sky. A sun straight up or down, or not finite, is left as it is.
void rt_sun_lift(float sun[3], const float up[3], bool visible, float unseen_floor = 0.0f) noexcept;
// Whether the traced sun is the one the player sees (rt_sun_lift's `visible`). A sun taken from the sky's picture
// (`painted`) is. The game's sun object (`object_sun`) is where the sky shows its sun (`sky_shows`) along the same
// way, within 20 degrees: `sun` a unit direction toward it, `sky` toward the sky's brightest part (any length).
// Beach Bowl's object sits 4 degrees over the ground while its sky's sun stands 31 degrees up elsewhere: kept at its
// own height it laid a grazing orange light on every flat face, 0.57 of the game's (RTAAA-016).
[[nodiscard]] bool rt_sun_seen(bool object_sun, bool painted, bool sky_shows, const float sun[3], const float sky[3]) noexcept;
// The strength a sun the player sees takes over the key's share (a factor, 1 to 3): its light on ground facing the
// game's up equal to the game's key there. `rise` is the seen sun's sine of height, `key_rise` the game's key's
// (0 where the key follows the camera: no level to keep). Sweet Sweet's seen sun at 15 degrees, against a key
// at 70, left the candy floor at 0.35 of the game's; the sun keeps its height, its shadows long.
[[nodiscard]] float rt_seen_sun_level(float rise, float key_rise) noexcept;

// The lighting sky's colour from the dome's mean colour (linear), at a luminance of 1: a sky's light is a smooth power
// of the wavelength, so only its blue against its red is read from the dome (a painted cyan or green sky's green set
// back between them), at most `most` of its saturation, and its brightest channel never over `ratio` times its
// dimmest (a clear sky's light is some 10,000 to 15,000 K: about twice as blue as red). A dome with no colour: grey.
void rt_sky_hue(const float dome[3], float most, float ratio, float out[3]) noexcept;
// A wide body's own colour (its record's light, lux) at a luminance of 1, as a stage with no sun is lit by it where the
// game names no key: its saturation taken back toward white until its brightest channel is at most four times its
// dimmest (a lit planet's amber, never a pure primary). A light of nothing or no number: white.
void rt_body_tint(float red, float green, float blue, float out[3]) noexcept;

// An emitter's strength at a screen tile's middle ray (RtEmitterList::bin ranks a busy tile's emitters by it): its
// luminance by its falloff there, r^2 / (d^2 + r^2), as far from the eye as it is (depth, at least 1), 0 past its reach;
// d^2 = (cx - slope_x depth)^2 + (cy - slope_y depth)^2, the tile's slopes rt_eye_ray's.
struct RtStrengthTerms {
    float cx, cy, depth, r2, reach2, luminance_r2;
};

class RtEmitterList {
public:
    // Whether a lamp gives light: a reach or a candela, every value finite.
    [[nodiscard]] static bool is_light(const RtLamp& lamp) noexcept;
    // A new frame: the list is emptied, the frame before's kept for the reservoirs.
    void begin() noexcept;
    // A lamp, its place taken to the eye's space by `eye` (rows of a 3x4 matrix). False: not a light (no reach and no
    // candela, a value that is not finite, the list full).
    bool add_lamp(const RtLamp& lamp, const float eye[12]) noexcept;
    // Each emitter's colour becomes the share of a surface's colour it adds at its radius at the stage's exposure,
    // and its reach where it would add under a fiftieth.
    void finish(float exposure_lux) noexcept;
    // The screen's tiles for a picture `width` x `height` (`ray`: rt_eye_ray's terms, pixel to eye-space slope). Each
    // emitter enters every tile of the box its reach projects to (about the eye: every tile; behind it, off the screen,
    // not a number, or giving no light: none), in the list's order; past eight a tile's list starts with its four
    // strongest at the tile's middle ray, strongest first (equals by the list's order), the rest in the list's order.
    // Built a row of tiles at a time: the row's emitters reaching a tile are one run (the spanning ones always, the
    // others swept in and out at their edges) copied into it. The four strongest: the emitters most first, each
    // entered over its tiles by a branch-free network as wide as the CPU's vectors, until the most an emitter can be is
    // under every tile's fourth (a bound rounding keeps); the rest of the row's emitters then enter no tile's four. The
    // scratch is the list's own, kept from frame to frame (no allocation once the screen and the lamps stop growing). A
    // ray or an emitter that is not a number lists nothing. A tile past eight whose list is the tile before's or the tile
    // above's (the same emitters, the same four first in the same order) is given that list's first entry, not a copy: entries() is then
    // shorter than the tiles' counts summed (the lights pass reads a tile's run by its first entry and count). The
    // Observatory's 92 lamps at 2560 x 1440 took 3.7 ms of the render thread sorting with both strengths worked out at
    // every comparison (audit 05 section 4.3); rt_emitters_tests.cpp measures both on that load.
    void bin(unsigned width, unsigned height, const float ray[4]);
    // Where the frame before's emitters are in this list (past the list: gone), and where this list's were, in the frame
    // before's eye space with their reach (0: not there). A frame with no history (a cut) links none. Then this list
    // is kept as the next frame's before. Linked by each lamp's whole id (RtLamp::id), never the 32 bits it folds to.
    void link(bool history);
    // The world light grid the bounce rays read where the screen does not show their hit (rt_shade.hlsli
    // rt_grid_light): kRtGridAcross x kRtGridUp x kRtGridAcross cells of kRtGridCell units about the eye, the middle
    // axis `up` (the player's, the eye's space). Two words a cell (its first entry, how many), then the entries: an
    // emitter's number in the low 16 bits, how many it stands for in the high 16. At most kRtGridMostEntries entries:
    // past it the lamps and glows are kept strongest first (their light at their source's radius, times its area) to
    // seven eighths of it, and the particles one in two, then four... in what is left; a lamp left out lights only what
    // the screen's tiles show.
    void grid(const float up[3]);

    [[nodiscard]] std::span<const RtEmitter> emitters() const noexcept { return emitters_; }
    // The grid's axes: cell k along axis i is floor(dot(at, axis[i].xyz) + axis[i].w).
    [[nodiscard]] const float (&grid_axis() const noexcept)[3][4] { return grid_axis_; }
    [[nodiscard]] std::span<const std::uint32_t> grid_words() const noexcept { return grid_words_; }
    [[nodiscard]] std::uint32_t grid_entries() const noexcept { return grid_entries_; }
    // The most entries one cell lists, and how many cells list more than `most` (the clear layer shadows the first
    // kRtGridWholeRays of a cell, rt_shade.hlsli rt_grid_light_whole): the frame's census (--diagnostics rt-items).
    [[nodiscard]] std::uint32_t grid_cell_most() const noexcept;
    [[nodiscard]] std::uint32_t grid_cells_over(std::uint32_t most) const noexcept;
    [[nodiscard]] std::uint32_t across() const noexcept { return across_; }
    [[nodiscard]] std::uint32_t down() const noexcept { return down_; }
    [[nodiscard]] std::span<const std::uint32_t> tiles() const noexcept { return tiles_; }      // two words a tile: first, count
    [[nodiscard]] std::span<const std::uint32_t> entries() const noexcept {  // emitter numbers
        return {entries_.data(), entry_count_};
    }
    [[nodiscard]] std::span<const std::uint32_t> remap() const noexcept { return remap_; }      // a word per emitter before
    [[nodiscard]] std::span<const float> places_before() const noexcept { return places_before_; }  // four floats each
    [[nodiscard]] std::uint32_t count_before() const noexcept { return static_cast<std::uint32_t>(remap_.size()); }

private:
    std::vector<RtEmitter> emitters_;
    std::vector<bool> macro_;  // per emitter: a landmark's (its caps kRtMacroMost*)
    std::vector<RtEmitter> before_;  // the frame before's, finished, in its eye space
    // Per emitter: its lamp's whole id (RtLamp::id), this frame's and the frame before's. The frames are linked by it:
    // RtEmitter::id folds it to 32 bits (two halves XORed), and two lamps whose halves cross (a glowing part's
    // block and mesh against another's mesh and block) took each other's history (C6).
    std::vector<std::uint64_t> ids_, ids_before_;
    std::uint32_t across_ = 0u, down_ = 0u;
    std::vector<std::uint32_t> tiles_, entries_, remap_;
    std::size_t entry_count_ = 0u;  // entries_ keeps its size; bin's lists are its first entry_count_
    std::uint64_t seed_[kRtMostEmitters / 64u] = {};  // bin: the row before's four strongest, entered first
    // bin's scratch: each emitter's tile box, strength terms, most strength in its box and least dx^2 over it, the
    // emitters by that most, each tile column's middle ray, the rows where emitters start or end, a row's emitters not
    // spanning it (by first and by last tile) and each tile of the row's four strongest.
    struct TileBox {
        std::uint32_t x0, y0, x1, y1;  // x0 > x1: no tile
    };
    std::vector<TileBox> boxes_;
    std::vector<RtStrengthTerms> terms_;
    std::vector<float> slope_x_, best_strength_, peak_, least_dx2_;
    std::vector<std::uint32_t> partial_, partial_open_, partial_close_, partial_start_, partial_end_, order_, best_emitter_, row_changes_;
    std::vector<float> places_before_;
    float grid_axis_[3][4]{};
    std::vector<std::uint32_t> grid_words_;
    std::uint32_t grid_entries_ = 0u;
};

inline constexpr unsigned kRtGridAcross = 32u, kRtGridUp = 16u, kRtGridCells = kRtGridAcross * kRtGridUp * kRtGridAcross;
// The lights of a cell the clear layer traces a shadow ray to (rt_shade.hlsli kGridWhole); the rest of the cell's take
// the share of light those rays found.
inline constexpr std::uint32_t kRtGridWholeRays = 8u;
inline constexpr float kRtGridCell = 400.0f;
inline constexpr std::size_t kRtGridMostEntries = std::size_t{1} << 19u;

}  // namespace galaxy::render::core
