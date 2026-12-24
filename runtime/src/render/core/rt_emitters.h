// SPDX-FileCopyrightText: 2026 keepvaibin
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
#include "render/core/rt_panes.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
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
// A flat glowing part (RtLamp::disc: a lit window): one side of a disc, its bits 4-31 the way it faces, bit 3 both sides;
// its candela is on its axis and falls with its cosine (rt_common.hlsli emitter_light).
inline constexpr std::uint32_t kRtShapeDisc = 5u, kRtShapeDiscBoth = 8u;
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

// A strand: a glowing line (a ring, a rail, a fence's wires) as ONE light, a run of straight segments in the list's segments()
// (rt_strand.hlsli). Its kind word's low 16 bits kRtEmitterStrand, bits 16-28 how many segments, bits 29-31 kRtStrandChanged, Flame, Bare; its shape word's low 16 bits the first
// of them, bits 16-31 its bound (the farthest end from its centre) in steps of kRtStrandBoundStep. Its radius is its thickness, its
// reach is from its centre: its bound past what its light reaches from its line. A list has its strands first (strands()): the lights
// pass adds every one of them whole (rt_lights.hlsl), so no tile lists them.
inline constexpr std::uint32_t kRtEmitterStrand = 5u;
inline constexpr std::uint32_t kRtStrandBare = 1u << 31u;  // of its kind's word (RtLamp::bare)
inline constexpr std::uint32_t kRtStrandFlame = 1u << 30u;  // of its kind's word (RtLamp::flame)
inline constexpr std::uint32_t kRtStrandChanged = 1u << 29u;  // of its kind's word (RtEmitterList::link)
inline constexpr float kRtStrandBoundStep = 0.5f, kRtSegmentMostHalf = 4096.0f;  // (a segment's longest half, units)
// One segment, 32 bytes: in the world (RtLamp::strand), in the list in the eye's space, as rt_common.hlsli rt_segment reads it.
struct RtSegment {
    float middle[3]{}, half = 0.0f;
    float way[3]{}, share = 0.0f;  // its line's way (unit length); its share of the strand's light (a strand's add up to 1)
};
static_assert(sizeof(RtSegment) == 32u);
// The strand that is all of `segments` from `first` on gets its joints behind its pieces (rt_strand.hlsli's walk): a binary tree in heap order, for
// `count` pieces the next power of two less one. A joint is the segment with its pieces' middle, their spread along the line through them and
// their share; its way is longer than 1 by the farthest, units, any end of them lies from the place on it that has as much light before it.
void rt_join_segments(std::vector<RtSegment>& segments, std::size_t first);
[[nodiscard]] constexpr std::size_t rt_joined_count(std::size_t count) noexcept { return count == 0u ? 0u : count + std::bit_ceil(count) - 1u; }
// One emitter, 48 bytes (rt_common.hlsli emitter_light reads it so).
struct RtEmitter {
    float centre[3]{}, radius = 0.0f;  // the eye's space; the source's own radius
    float colour[3]{}, reach = 0.0f;   // collected: linear colour x candela; finished: the share of a surface's colour
                                       // at the source's radius; where its light ends
    std::uint32_t slot = 0xFFFFFFFFu;  // the draw slot of the body it belongs to (none: a lamp of no body)
    std::uint32_t kind = 0u;           // 0 a lamp the game asked, 1 a glowing mesh, 2 a particle effect's draw, 3 a beam, 4 a spot, 5 a strand
    std::uint32_t shape = 0u;          // a glowing mesh's shape (bits 0-2: 5 a disc) or a beam's; 0 a sphere
    std::uint32_t id = 0u;             // what it is from one frame to the next
};
static_assert(sizeof(RtEmitter) == 48u);

// How far from its centre an emitter lights anything (rt_common.hlsli emitter_light's own first test). A beam lights from the
// point of its disc nearest the surface, until its reach from there: its rim lights to its reach past its radius.
[[nodiscard]] constexpr float rt_emitter_covers(const RtEmitter& e) noexcept {
    return (e.kind & 0xFFFFu) == kRtEmitterBeam ? e.reach + e.radius : e.reach;
}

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
    bool disc = false;                  // a glowing mesh's (kind 1) that is flat (a lit window): lights the side `direction` faces
    bool both_sides = false;            // a disc's: its other side too
    bool own_body = false;              // a sphere inside its own body: lights none of its slot (kRtShapeOwnBody)
    float whole = 0.0f;                 // the candela of all the lamps that are one light with it (a town's windows): it
                                        // reaches as far as they do together (0: a light of its own)
    bool owned = false;                 // an effect's whose light its owner's surface gives (rt_drop_owned)
    float inner_degrees = 0.0f;         // a spot's (kRtEmitterSpot) inner and outer cones' half angles, along `direction`
    float outer_degrees = 0.0f;
    std::shared_ptr<const std::vector<RtSegment>> strand;  // a glowing line's (kRtEmitterStrand) segments, `position` their middle (rt_lay_strand)
    float bound = 0.0f;                 // a strand's: the farthest of its ends from `position`
    bool bare = false;                  // a strand's: no ray meets its body (the game draws it itself), so its highlight is all a mirror shows of it
    bool flame = false;                 // a strand's: a rod of fire the game draws by an added picture, which has a body (rt_apply.hlsl rod_bodies)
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
    const double away = std::max(std::sqrt(d2) - double{lamp.bound}, 0.0);  // a strand's from its bound: it may pass right by the eye
    const double score = bright / (away * away + double{lamp.radius} * lamp.radius + 1.0);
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

// A glowing part wider than one emitter (an electric rail's spark, a ring) is a chain of links along its vertices, one light of them all (rt_lay_strand) (`count`
// places of three floats `stride` bytes apart, taken to the world by `rows`, 3 rows of 4). The vertices are gathered by
// cubic cell along the PART's own axes, and each cell is a line: its way the cell's main axis, its ends the vertices'
// farthest along it, each drawn out half way to the next cell's nearest vertex, so neighbours meet. A cell is a quarter of
// the part's longest side (by the part's own measure, so a part that grows keeps its links and their numbers), no more than
// twice kRtGlowChainCell units unless there would be more than kRtGlowChainMost links, and halved while a line-like
// cell's middle stands off its ends by more than a 512th of the longest side (a ring, a rail about a corner: a link is
// straight, and a chord's few units off the ring showed on the floor under it); a line that bends gently all along is then laid anew along its
// smooth curve, in kRtGlowChainMost pieces of one length. By the world's axes a turning part's vertices changed cells: its links moved, came and went, and as
// each is named by its number, took one another's history. Empty where a place is not a number.
inline constexpr float kRtGlowMostRadius = 400.0f, kRtGlowChainCell = 300.0f, kRtGlowChainNarrowest = 25.0f;
inline constexpr std::size_t kRtGlowChainMost = 64u;
// A round glow as a lamp: its true size (world units), the mean of its mesh's three half sides along the joint's axes (a
// ball's own radius), and the candela a Lambert ball of that radius gives at a luminance (cd/m2): L pi r^2.
[[nodiscard]] float rt_round_radius(const float lo[3], const float hi[3], const float (*rows)[4]) noexcept;
[[nodiscard]] float rt_round_candela(float luminance, float radius_units) noexcept;

// A thing of several parts that share a table's candela: `row` the row's candela for the whole thing, one a lamp. The
// lamps of one body (RtLamp::slot) and one row divide it by their radius squared, so the thing gives it once.
void rt_share_candela(std::span<RtLamp* const> lamps, std::span<const float> row) noexcept;

// Effect lamps whose light their owner gives (RtLamp::owned) and that stand within a glowing body of the frame (its
// bound: centre, radius) add no lamp: the body is the light. Returns how many were dropped.
std::size_t rt_drop_owned(std::vector<RtLamp>& lamps, std::span<const std::array<float, 4>> glowing) noexcept;

struct RtGlowLink {
    float at[3];    // its middle
    float radius;   // its thickness: its farthest vertex from its line
    float way[3];   // its line's way (unit length, the world's)
    float half;     // half its line's length; under 1 unit: a sphere of `radius`
};
[[nodiscard]] std::vector<RtGlowLink> rt_glow_chain(const std::byte* vertices, std::uint32_t count, std::uint32_t stride, const float (*rows)[4]);

// Each link's share of its part's length, in units: by its line's (a sphere's: its thickness), the whole no less than
// rt_chain_lengths' walk through the links (compact parts far apart, a room's fixtures, light by the walk between them).
// The chain of a ribbon: strips whose pairs of vertices stand across a line at its posts (an electric rail's crossed planes, one wire over the
// other), told by the triangles that join them. One link from post to post, the wires that run beside one another one line at their middle,
// and spans in a row joined past kRtGlowChainMost links. Empty where the mesh is none (its pairs further across than apart): rt_glow_chain's.
[[nodiscard]] std::vector<RtGlowLink> rt_ribbon_chain(const std::byte* vertices, std::uint32_t count, std::uint32_t stride,
                                                      const std::uint32_t* indices, std::uint32_t index_count, const float (*rows)[4]);
[[nodiscard]] std::vector<float> rt_glow_chain_lengths(const std::vector<RtGlowLink>& chain);
// A chain as ONE light: `lamp` its strand (its middle, bound, thickness: its links' by their lengths, segments), or a plain glowing body where it
// is one round link. Returns its length in units, which a row's candela a metre counts (rt_glow_chain_lengths, summed); 0: no chain.
float rt_lay_strand(RtLamp& lamp, const std::vector<RtGlowLink>& chain);
// Whether a glowing line (`body`, a strand) is the body of a beam of the game's (`beam`, as wide as its disc, its reach twice its
// length): it lies in it, half its length long or more. Such a beam is one light, its body's.
[[nodiscard]] bool rt_beam_has_body(const RtLamp& beam, const RtLamp& body) noexcept;
// Pane `pane` of a wide glowing mesh (rt_panes.h) as `lamp`, under its joint's rows (3 rows of 4): a disc where it stands, as
// wide as its faces lie, giving `luminance` (cd/m2) times its true surface on its axis. False where the rows or the light are no light.
inline constexpr std::size_t kRtPaneLampsMost = 16u;
[[nodiscard]] bool rt_place_pane(RtLamp& lamp, const RtGlowPane& pane, const float (*rows)[4], float luminance) noexcept;
// A frame's lamps of one such mesh: the `most` of `panes` that light the view most, in their order, and the light of all the others with
// them. Each takes as much of that light at the eye by its own candela, so the sum there is every window's, and one near the eye, which
// shows its own pool on the wall beside it, hardly changes. Together they reach as far as one lamp of all their light.
void rt_keep_panes(std::vector<RtLamp>& panes, std::size_t most, const float world_from_eye[3][4]);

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

// A glowing draw's lamp, from one frame to the next: its object's lasting name (NebulaFrameBlock slot and generation), the mesh and
// which lamp of it (`part`: a chain's link, a cone). Named by the block's place in the frame's list, every lamp behind a model
// that came into view or left it took another lamp's light history.
[[nodiscard]] std::uint64_t rt_lamp_id(std::uint32_t slot, std::uint32_t generation, std::uint32_t mesh, std::uint32_t part) noexcept;

// The colour a sun takes through a day's air at a height over the ground (rise: the sine of that height, 0 to 1): the
// air's Rayleigh scattering takes more blue than red out of its beam on the longer path of a low sun. Linear red,
// green and blue at a luminance of 1; an overhead sun is white.
void rt_sun_through_air(float rise, float out[3]) noexcept;

// The traced sun's height over the player's ground: `sun` (a unit direction toward it) turned up on its own bearing
// about `up` (a unit direction). A sun no one sees (`visible` false) under sin 18 degrees is lifted to sin 22 (a
// grazing sun stretches every shadow past the planet and lights the ground edge on). A sun the player sees keeps its own
// height, no lower than sin 4 (its shadows long, never endless). The bearing keeps the shadows pointing away from
// the sun in the sky. A sun straight up or down, or not finite, is left as it is.
void rt_sun_lift(float sun[3], const float up[3], bool visible) noexcept;
// The player's own shadow where the traced sun does not reach the ground under him (rt_apply.hlsl landing_cue): the
// share of the light it takes at its middle. `rise`: the sine of the sun's height over HIS ground (its way against his
// gravity; -1: no sun is traced). Whole (kRtPlayerShadow) under 2 degrees, none from 12, smooth between, so a walk
// round a small planet passes from this shadow to the sun's without a step. 0 for a rise that is not finite.
inline constexpr float kRtPlayerShadow = 0.45f;
[[nodiscard]] float rt_player_shadow(float rise) noexcept;
// Whether the traced sun is the one the player sees (rt_sun_lift's `visible`). A sun taken from the sky's picture
// (`painted`) is. The game's sun object (`object_sun`) is where the sky shows its sun (`sky_shows`) along the same
// way, within 20 degrees: `sun` a unit direction toward it, `sky` toward the sky's brightest part (any length).
// Beach Bowl's object sits 4 degrees over the ground while its sky's sun stands 31 degrees up elsewhere: kept at its
// own height it laid a grazing orange light on every flat face, 0.57 of the game's (RTAAA-016).
[[nodiscard]] bool rt_sun_seen(bool object_sun, bool painted, bool sky_shows, const float sun[3], const float sky[3]) noexcept;
// The lighting sky's colour from the dome's mean colour (linear), at a luminance of 1: a sky's light is a smooth power
// of the wavelength, so only its blue against its red is read from the dome (a painted cyan or green sky's green set
// back between them), at most `most` of its saturation, and its brightest channel never over `ratio` times its
// dimmest (a clear sky's light is some 10,000 to 15,000 K: about twice as blue as red). A dome with no colour: grey.
void rt_sky_hue(const float dome[3], float most, float ratio, float out[3]) noexcept;
// A wide body's own colour (its record's light, lux) at a luminance of 1, as a stage with no sun is lit by it: an eye that
// lives under one coloured light settles most of the way to its hue, so its saturation is taken back toward white until its
// brightest channel is at most twice its dimmest. At four times, Melty Molten's stone was pink and Battlerock's white plates
// gold. A light of nothing or no number: white.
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
    // Each emitter's colour becomes the share of a surface's colour it adds at its radius, at the stage's white
    // (cd/m2, rt_records.h RtStageLight::white): a lamp of I candela at d metres adds I / (pi white d^2). Its reach is
    // where it would add under a fiftieth. The strands go to the front of the list.
    void finish(float white_nits) noexcept;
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
    // A strand that is not where, what or as bright as it was is marked (kRtStrandChanged), all of them where one is gone: the light kept from
    // the frame before (rt_line_light.hlsl) is no longer theirs.
    void link(bool history);
    // The world light grid the bounce rays read where the screen does not show their hit (rt_shade.hlsli
    // rt_grid_light): kRtGridAcross x kRtGridUp x kRtGridAcross cells of kRtGridCell units about the eye, the middle
    // axis `up` (the player's, the eye's space). Two words a cell (its first entry, how many), then the entries: an
    // emitter's number in the low 16 bits, how many it stands for in the high 16. At most kRtGridMostEntries entries:
    // past it the lamps and glows are kept strongest first (their light at their source's radius, times its area) to
    // seven eighths of it, and the particles one in two, then four... in what is left; a lamp left out lights only what
    // the screen's tiles show. A cell's entries are a heap by the light each lays there: its strongest is the first.
    void grid(const float up[3]);

    [[nodiscard]] std::span<const RtEmitter> emitters() const noexcept { return emitters_; }
    // The strands' segments, in the eye's space; and how many of the emitters are strands: the first so many of the list.
    [[nodiscard]] std::span<const RtSegment> segments() const noexcept { return segments_; }
    [[nodiscard]] std::uint32_t strands() const noexcept { return strands_; }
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
    // Each lamp's real place and reach in the frame before (four floats each), in THAT frame's eye space, as its lamps were
    // listed: not where a still lamp would have been seen from this frame's eye.
    [[nodiscard]] std::span<const float> places_before() const noexcept { return places_before_; }
    [[nodiscard]] std::uint32_t count_before() const noexcept { return static_cast<std::uint32_t>(remap_.size()); }

private:
    std::vector<RtEmitter> emitters_;
    std::vector<RtSegment> segments_;
    std::uint32_t strands_ = 0u;
    std::vector<bool> macro_;  // per emitter: a landmark's (its caps kRtMacroMost*)
    std::vector<float> whole_; // per emitter: how many times its own light the one it is part of is (RtLamp::whole; 0: none)
    std::vector<RtEmitter> before_;  // the frame before's, finished, in its eye space
    // Per emitter: its lamp's whole id (RtLamp::id), this frame's and the frame before's. The frames are linked by it:
    // RtEmitter::id folds it to 32 bits (two halves XORed), and two lamps whose halves cross (a glowing part's
    // block and mesh against another's mesh and block) took each other's history (C6).
    std::vector<std::uint64_t> ids_, ids_before_;
    std::vector<std::shared_ptr<const std::vector<RtSegment>>> laid_, laid_before_;  // each strand's segments as the world has them, and the frame before's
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
    std::vector<float> grid_light_;  // each entry's light at its cell's middle
    std::uint32_t grid_entries_ = 0u;
};

inline constexpr unsigned kRtGridAcross = 32u, kRtGridUp = 16u, kRtGridCells = kRtGridAcross * kRtGridUp * kRtGridAcross;
// The lights of a cell the clear layer traces a shadow ray to (rt_shade.hlsli kGridWhole); the rest of the cell's take
// the share of light those rays found.
inline constexpr std::uint32_t kRtGridWholeRays = 8u;
inline constexpr float kRtGridCell = 400.0f;
inline constexpr std::size_t kRtGridMostEntries = std::size_t{1} << 19u;

// A glowing part the game stopped drawing as it left the view (ClippingActorInfo::isDrawnWhileClipped: an actor outside
// the camera's draw volume is stopped and not drawn) is still where it was, as the game froze it: its lamp stays there,
// in the colour it last had, while its place is out of the view, for kRtUnseenLampSteps world steps at most, dimming over
// the last kRtUnseenLampFade. Made from the frame's draws alone, its light went out on all the view showed the moment the
// camera turned from it and came back as the camera turned again: a 60 degree turn at the Observatory's lit corner
// dropped and took back 75 lamps, each 55 to 86 degrees off the view's axis, one 11 m away (the owner's lights popping
// in as Mario walked, gold6 12-21; with ray tracing off a glow lights nothing about it, so nothing popped). One whose
// place is in the view and is not drawn is gone (taken, turned off, hidden), dropped that frame.
inline constexpr std::uint32_t kRtUnseenLampSteps = 60u * 60u, kRtUnseenLampFade = 60u * 4u;
inline constexpr std::size_t kRtUnseenLampsMost = 1024u;
struct RtHeldLamp {
    RtLamp lamp;             // as last drawn
    std::uint32_t seen = 0u;  // the world step it was
};

// Whether a sphere about `at` (the world's) of `radius` is in the view: its place in the eye's space (the eye looks along
// -z) against the four sides, `ray` rt_eye_ray's terms (the half width and height at a unit's depth |ray[1]|, |ray[3]|).
[[nodiscard]] bool rt_sphere_in_view(const float at[3], float radius, const float eye_from_world[3][4], const float ray[4]) noexcept;

// A landmark's light (RtLamp::macro: the Observatory's star core) as its own glow's draw gives it. The game leaves that draw out while the core is
// outside the camera's draw volume; the lamp's stand-in is white and of another strength, so it stands as last `drawn` (`last`) until it is drawn
// again, the stage has no landmark, or another stage or the same one begun again (`step`, its world's, gone back: another save's Grand Stars) is
// played. One landmark a stage. False: no landmark, or none drawn yet (the stand-in lights).
struct RtLandmarkLight {
    float colour[3]{}, body[4]{};  // the body's place and radius
    float candela = 0.0f;
    std::uint32_t stage = 0u, step = 0u;
    bool known = false;
};
bool rt_landmark_light(std::vector<RtLamp>& lamps, const RtLandmarkLight& drawn, RtLandmarkLight& last);

// The light a landmark's body gives, from the colours the game draws it in now (`seen`). It shines far past white, so its middle is white and only
// its rim shows its hue: its light is white with kRtLandmarkHue of that hue. Pure in its hue it took every thing about it into one colour (the core's
// cyan the drapes and the dome, its cooked red the wood, the floors and the painted ring).
inline constexpr float kRtLandmarkHue = 0.15f;
void rt_landmark_hue(const float seen[3], float light[3]) noexcept;

// The held lamps to light this frame besides `drawn` (this frame's), into `unseen`; `held` made this frame's: every drawn
// lamp at step `now`, and the held ones still out of the view. Returns how many it adds.
std::uint32_t rt_hold_unseen_lamps(const std::vector<RtLamp>& drawn, std::vector<RtHeldLamp>& held, std::uint32_t now,
                                   const float eye_from_world[3][4], const float ray[4], std::vector<RtLamp>& unseen);

// A particle effect's light is its particles' (its row's luminance by the faces drawn this frame), and an effect's
// particles come and go: a sparkle's burst, a trail's last. Its lamp's light follows them over kRtEffectLightSteps world
// steps: it rises from none where an effect starts, and where its particles are gone it fades at the place and colour it
// last had, dropped under kRtEffectLightGone of what it gave. Taken frame by frame, an effect 5 m from the Observatory's
// walking camera stepped by 98 % of its light from one frame to the next, sawtoothed 10 % at 6 a second while on, and
// another lit its lamp corner 1.4 % up and down (the owner's lights pulsing as Mario walked, each its own way, and the
// lit corner's flicker, gold6 12-21; with ray tracing off a sprite lights nothing). Its sprites sparkle as before; their
// light is their mean.
inline constexpr float kRtEffectLightSteps = 15.0f;  // world steps (60 a second) to come 63 % of the way
inline constexpr float kRtEffectLightGone = 0.02f;
struct RtSteadyLamp {
    RtLamp lamp;             // as last drawn
    float candela = 0.0f;    // the light it gives now
};
// `lamps` (this frame's, drawn) made the lights they give now, after `steps` world steps since the last call (0: the world
// held still, nothing changes); `steady` the lamps' state. Returns how many fade, their particles gone.
std::uint32_t rt_steady_lamps(std::vector<RtLamp>& lamps, std::vector<RtSteadyLamp>& steady, std::uint32_t steps);

}  // namespace galaxy::render::core
