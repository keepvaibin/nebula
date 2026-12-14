// SPDX-License-Identifier: GPL-3.0-only
// The enhanced picture: the stage lit with no ray traced, from the surfaces, the sun and the sky the traced picture has.
// This is its side on the CPU, for every graphics API: what each frame's passes are given (PbrFrame), where the maps of
// the sun's shadow lie, which lamps have a shadow of their own and where, and which of those maps have to be drawn again.
// The passes and their order are sky_post_gpu.h's; the shaders' own arithmetic is included here, so the tests run it.
//
// The sun is the stage's one (StageLight): its maps are laid out about that fixed way in the stage and about nothing of the
// camera's, and each moves by whole texels, so that a shadow's edge stands still while the camera goes by.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "galaxy/render/pbr/celestial.h"
#include "galaxy/render/pbr/irradiance_probes.h"
#include "galaxy/render/pbr/surface_closure.h"

namespace galaxy::pbr {
#include "../../../../shaders/pbr/enhanced_core.hlsli"
#include "../../../../shaders/pbr/exact_hit.hlsli"
#include "../../../../shaders/pbr/height_core.hlsli"

static_assert(sizeof(PbrFrame) % 16 == 0 && sizeof(PbrLamp) == 64, "rows of sixteen bytes");

// What a device spends.
struct EnhancedChoices {
    std::uint32_t sun_side = 2048;       // texels a side of each of the sun's four maps
    std::uint32_t sun_bits = 32;         // of their depth: 32 or 16
    bool sun_in_turn = false;            // the nearest map each frame, the others one every other frame
    float sun_reach = 16000.0f;          // units from the eye to the last map's end
    float sun_casters = 20000.0f;        // units toward the sun that what casts a shadow is looked for in
    std::uint32_t lamp_side = 512;       // texels a side of a lamp's tiles
    uint4 taps{12, 16, 4, 8};            // PbrFrame::taps
    float occlusion_reach = 250.0f;      // units
    float occlusion_widest = 96.0f;      // pixels of the half-size picture
    std::uint32_t occlusion_slices = 2;
    std::uint32_t occlusion_steps = 6;
    bool reflections = true;             // ssr_trace.hlsl
    float reflection_reach = 12000.0f;   // units
    bool whole = false;                  // enhanced_shade.hlsl `whole`: no surface images

    static EnhancedChoices desktop() { return {}; }
    static EnhancedChoices handheld();
    static EnhancedChoices phone();
};

// The camera of a frame. The eye's space is x right, y up, the look down -z.
struct EnhancedView {
    std::uint32_t width = 0, height = 0;   // the scene's pixels
    float4 ray;                            // PbrFrame::ray (eye_ray)
    float4 depth;                          // and depth
    float3 view[3];                        // rows: the stage's directions to the eye's
    double eye[3] = {};                    // the eye's place in the stage
    std::uint32_t number = 0;              // one more each frame
    std::uint64_t shot = 0;                // another at each cut (WorldSnapshot::shot_id)
    float seconds = 0.0f;                  // since the frame before
};
// A view's pixels as looks: half its width and height at a distance of one, and the camera's offset in pixels.
float4 eye_ray(std::uint32_t width, std::uint32_t height, float half_width, float half_height, float2 offset = {});

// A light of the game's: a torch, a star bit, a fireball, a boss's flames.
struct Lamp {
    std::uint64_t id = 0;                  // the same for as long as it burns; no two the same
    float3 centre;                         // in the stage
    float radius = 10.0f;
    float3 light;                          // PbrLamp::light
    float reach = 1000.0f;
    float3 axis{0.0f, -1.0f, 0.0f};        // a cone's way, in the stage
    float cone_outer = -1.0f;              // cosines; -1: every way
    float cone_inner = -1.0f;
    bool shadowed = true;
    std::uint64_t casters = 0;             // changes when anything that can stand in its light moves
};

// One map to draw: the casters' depth by `clip` (rows; the eye's space to the API's clip space, x right, y up, depth 0
// nearest the light) into a square of the target. What stands nearer than depth 0 is held there and not cut off.
struct SunDraw {
    std::uint32_t map;                     // slice
    float4 clip[4];
};
struct LampDraw {
    std::uint32_t slot, face;
    std::uint32_t x, y, side;              // in the atlas
    float4 clip[4];
};

// Faults the tests plant. Never set in the game.
struct EnhancedFaults {
    bool sun_unsnapped = false;            // the sun's maps follow the eye by fractions of a texel
    bool sun_with_camera = false;          // and turn with the camera
    bool keeps_history = false;            // a cut keeps the frame before
    bool lamps_unbounded = false;          // a shadow for every lamp
    bool lamp_tiles_overlap = false;
};

// Where the sun's maps lie. A map covers a ball about the view's slice, as large whichever way the camera looks.
class SunMaps {
public:
    struct Map {
        double across = 0.0, down = 0.0, away = 0.0;  // its corner along right and up, and its depth 0, in whole steps
        double size = 1.0;                            // units a side
        double deep = 1.0;                            // units its depth spans
        std::uint32_t side = 0;                       // texels
        bool made = false;
    };
    // The maps for a frame, and which of them have to be drawn (a bit each). `again`: each must be.
    std::uint32_t plan(const EnhancedView& view, const StageLight::Sun& sun, const EnhancedChoices& choices, bool again, const EnhancedFaults& faults);
    // A map's rows for a place in the eye's space (PbrFrame::map).
    void rows(const EnhancedView& view, std::uint32_t map, float4 (&out)[3]) const;
    const Map& map(std::uint32_t n) const { return map_[n]; }
    // The way to the sun the maps were laid out by, in the stage.
    float3 toward() const { return toward_; }

private:
    std::array<Map, kPbrSunMaps> map_{};
    double right_[3] = {}, up_[3] = {}, away_[3] = {};
    float3 toward_;
    std::uint32_t turn_ = 0;
};

// Which lamps have a shadow of their own: the sixteen that show the most, by their light at the eye's distance and by
// whether the view sees what they light; the same lamps in the same order give the same maps. One that has a shadow keeps it
// until another shows a quarter more, and a shadow comes and goes over a quarter of a second.
class LampMaps {
public:
    struct Slot {
        std::uint64_t id = 0;
        bool used = false, wanted = false;
        float shade = 0.0f;
        float tile = 1.0f;                 // of its tiles' side
        Lamp drawn;                        // as its maps were last drawn
        bool made = false;
    };
    struct Seen {
        std::uint32_t lamp;                // of the lamps asked
        float score;
    };
    // The lamps that light the picture, those that show the most first, and their slots; `draws` the faces to draw again.
    std::vector<Seen> plan(const EnhancedView& view, std::span<const Lamp> lamps, const EnhancedChoices& choices, bool cut, std::vector<LampDraw>& draws,
                           const EnhancedFaults& faults);
    // A lamp's slot, or as many as there are.
    std::uint32_t slot_of(std::uint64_t id) const;
    std::span<const Slot> slots() const { return slots_; }

private:
    std::vector<Slot> slots_ = std::vector<Slot>(kPbrLampMaps);
};

// The atlas of the lamps' maps, texels.
struct AtlasSize {
    std::uint32_t width, height;
};
constexpr AtlasSize lamp_atlas_size(std::uint32_t side) { return {side * 12, side * 8}; }
// What is wrong with the lamps' slots, the faces to draw and the atlas: more than sixteen lamps, a side past the atlas's
// edge or two on one place. Empty: nothing.
std::string lamp_atlas_fault(std::span<const PbrLamp> lamps, std::span<const LampDraw> draws, std::uint32_t side);

// A frame of the enhanced picture.
struct EnhancedFrame {
    PbrFrame frame{};
    std::vector<SunDraw> sun;
    std::vector<LampDraw> faces;
    std::vector<PbrLamp> lamps;
    std::vector<uint4> tiles;              // a bit a lamp, tiles across first
    uint2 lamp_first, lamp_pixels;         // the part of the picture a lamp reaches, whole tiles; none: 0
    bool history = false;

    // The one buffer of the frame, its lamps and its tiles (PbrFrame::lamp_tiles has the places).
    std::vector<std::byte> bytes() const;
};

// What the stage has for it.
struct EnhancedStage {
    const StageLight* light = nullptr;
    const CelestialState* now = nullptr;
    const IrradianceProbes* probes = nullptr;  // null: none is baked
    std::uint32_t sky_levels = 0;              // of its cube; 0: the stage is open to no sky
};

class EnhancedPbr {
public:
    explicit EnhancedPbr(const EnhancedChoices& choices = {}) : choices_(choices) {}

    const EnhancedChoices& choices() const { return choices_; }
    // Another choice makes every map again.
    void choose(const EnhancedChoices& choices);
    // A new stage or a lost device: nothing of the frames before is left.
    void forget();

    EnhancedFrame plan(const EnhancedView& view, const EnhancedStage& stage, std::span<const Lamp> lamps, const EnhancedFaults& faults = {});

    const SunMaps& sun_maps() const { return sun_; }
    const LampMaps& lamp_maps() const { return lamps_; }

private:
    EnhancedChoices choices_;
    SunMaps sun_;
    LampMaps lamps_;
    bool before_ = false;                  // there is a frame before
    std::uint64_t shot_ = 0;
    std::uint32_t number_ = 0, width_ = 0, height_ = 0;
    float3 toward_;
};

}  // namespace galaxy::pbr
