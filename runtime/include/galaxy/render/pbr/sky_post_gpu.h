// SPDX-License-Identifier: GPL-3.0-only
// A frame of the enhanced picture, and the sky and the last steps of the traced one, as a list of GPU work for every
// graphics API: which images there are, what is drawn or dispatched in what order, what each program binds at which
// register with which constants, and which image changes its use before it. A back end walks the list and decides nothing.
//
//   enhanced   the renderer's visibility buffer; the sun's and the lamps' maps that changed; the depths' levels; the sun's
//              shadow; the occlusion; the surfaces; their decals (W4d: the game's footprints, before any light); the mirrors; their light and the lamps'; the sky and its stars; what
//              the next frame's mirrors see
//   traced     the renderer's visibility buffer; the sky about the eye, when it changed; the tracer; the sky and its stars
//   both       the renderer's air, water and particles; then post_plan(), the one list of the picture's last steps
//
// Four rules are kept here and held by gpu_plan_fault: both pictures end in the same post_plan(); the traced one's sky is
// drawn before the first ray that reads it and again when the view, the stage or its phase changes; a cut
// (WorldSnapshot::shot_id) reaches every pass that keeps something from the frame before; and what is counted or kept
// starts from zeros.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <vector>

#include "galaxy/render/pbr/enhanced_pbr.h"
#include "galaxy/render/pbr/hdr_post.h"
#include "galaxy/render/pbr/sky_cube.h"
#include "galaxy/render/pbr/surface_decal.h"

namespace galaxy::pbr {
#include "../../../../shaders/pbr/sky_words.hlsli"

static_assert(sizeof(SkyBody) == 32 && sizeof(SkyFrame) == 240 && offsetof(SkyFrame, size) == 96 && offsetof(SkyFrame, body) == 112, "a constant buffer's rows of sixteen bytes");

enum class PictureMode : std::uint8_t { Enhanced, Traced };

enum class GpuImage : std::uint8_t {
    None,
    // The renderer's own, in the use a compute program reads (Upscaled, Output: writes) whenever the list comes to them.
    Depth,          // the scene's, reversed
    Visibility,     // rt_vis_buffer's two words a pixel: the item and the triangle
    Motion,         // pixels since the frame before
    Interface,
    Upscaled,
    Output,
    // The stage's (GpuStage), filled once.
    SkyCube,
    StarCells,
    Stars,
    Probes,
    // Made here.
    FrameData,      // EnhancedFrame::bytes
    SunMaps,
    LampAtlas,
    Depths,         // half the size: the nearest distance and the mean, by level
    SunRaw,
    SunSeen,
    OcclusionRaw,
    OcclusionA,     // one is this frame's and the other the one before's, turn about
    OcclusionB,
    Colour,
    Face,
    Numbers,
    OwnLight,
    Mirrors,
    Gathered,       // the baked light about every other pixel of every other row
    Lit,            // the surfaces' light, with the sky where there is none
    Light,          // and the stars; without any this is Lit itself
    LightBefore,    // by level, for the next frame's mirrors
    SkyBase,
    SkyPicture,     // the six faces about the eye, for the tracer's rays that leave the scene
    Bins,
    Eye,
    Bloom,
    BloomWide,
    Bloomed,        // and the sharpened picture after it: nothing reads the bloom by then
    Signal,
    Noise,
    Lens,           // the lens's light between two of its passes (hdr_lens.hlsl), made when the frame's PostLens asks
    Lensed,         // and what the last of them wrote
    LensHalf,       // the focus's light at half the size
    Decals,         // the frame's decals (surface_decal_core.hlsli PbrDecal), at least one; Enhanced alone
    Count
};
const char* gpu_image_name(GpuImage image);

enum class GpuFormat : std::uint8_t { Buffer, R8, Rg8, R16, R32f, R32ui, D16, D32, Rgba8, Rg11b10f, Rgb9e5, Rg32f, Rgba16f };
std::uint32_t gpu_format_bytes(GpuFormat format);

enum class GpuShape : std::uint8_t { Plane, Array, Cube, Buffer };

// An image or a buffer the list works on.
struct GpuTarget {
    GpuImage image;
    GpuFormat format;
    GpuShape shape;
    std::uint32_t width, height;     // a buffer: its bytes, 1
    std::uint32_t layers, levels;
    std::uint32_t stride;            // a structured buffer's; 0: raw
    bool kept;                       // its texels live past the frame; the others may share memory
    bool operator==(const GpuTarget&) const = default;
    std::uint64_t bytes() const;
};

// What an image is in use for. The renderer's images have no uses here.
enum class GpuState : std::uint8_t { New, Read, Write, Target, Copy };
inline constexpr std::uint32_t kEveryLevel = 0xFFFFFFFFu;
struct GpuChange {
    GpuImage image;
    std::uint32_t level;             // kEveryLevel: the whole image
    GpuState from, to;               // Write to Write: what was written is whole for what follows
};

enum class GpuUse : std::uint8_t { Constants, Read, Write, Sampler };
enum class GpuSampler : std::uint8_t { LinearClamp, LinearWrap, NoNearer };  // NoNearer: compares, lit when no farther than the map
struct GpuBind {
    GpuUse use;
    std::uint32_t number;            // of its kind: b, t, u or s, in space 0
    GpuImage image = GpuImage::None;
    std::uint32_t level = 0, levels = 0;  // levels 0: from `level` on
    std::uint32_t at = 0, bytes = 0;      // Constants: in GpuPlan::constants, at a multiple of 256
    GpuSampler sampler = GpuSampler::LinearClamp;
};

enum class GpuWork : std::uint8_t {
    Compute,     // `file` and `entry` with `binds`
    Clear,       // zeros into `image`, a buffer, by a copy
    Fill,        // GpuPlan::fills[index]
    SunMap,      // the casters into GpuPlan::enhanced.sun[index], a slice of SunMaps, cleared to 1 first
    LampFace,    // and into GpuPlan::enhanced.faces[index], a square of LampAtlas, that square cleared to 1 first
    Renderer     // a step of the renderer's own
};
enum class RendererStep : std::uint8_t {
    Visibility,  // writes Depth, Visibility and Motion
    Trace,       // the tracer: writes Lit
    Air,         // fog, water, glass, particles: over Light
    Upscale,     // Light to Upscaled (TAA where they are one size), with the eye's exposure; the lens's focus and motion
    Mods,        // mods' passes over Signal
    Show         // the interface is ready; Output is the display's
};
// The rows of audit 05 section 13.12, for times by the pass.
enum class GpuPart : std::uint8_t { Renderer, Surface, SunMaps, LampMaps, SunShadow, Lamps, Light, Occlusion, Mirrors, Sky, Eye, Bloom, Last, Count };

struct GpuPass {
    GpuWork work = GpuWork::Compute;
    GpuPart part = GpuPart::Renderer;
    const char* file = "";           // of runtime/shaders/pbr
    const char* entry = "";
    std::vector<GpuBind> binds;
    // The program reads the scene through the tracer's registers as well (rt_bindings.hlsli): b0 its frame, t1 its items,
    // t21 to t29 its meshes, every texture in space 1, s0 wrapping.
    bool scene = false;
    std::uint32_t groups[3] = {1, 1, 1};
    std::uint32_t index = 0;
    GpuImage image = GpuImage::None;
    RendererStep step = RendererStep::Visibility;
    std::vector<GpuChange> changes;  // before it
};

// Every program a list can hold, for a back end that makes its pipelines before the first frame.
struct GpuProgram {
    const char* file;
    const char* entry;
    const char* registers;           // in space 0 beside the scene's own, "b0 t0* u0 s1", a star after a buffer's
    bool scene;                      // GpuPass::scene
};
std::span<const GpuProgram> gpu_programs();
struct GpuRegister {
    GpuUse use;
    std::uint32_t number;
    bool buffer;
};
std::vector<GpuRegister> gpu_registers(const GpuProgram& program);

// Something that throws a shadow, drawn into the maps by casters.hlsl out of the tracer's own tables (GpuPass::scene).
struct GpuCaster {
    std::uint32_t item = 0, triangles = 0;   // an item of t1 that names a mesh
    bool holes = false;                      // a cut-out or a clipped part: its texels are asked
    float3 middle;                           // a ball about it, in the eye's space
    float radius = 0.0f;
};
// Its constants: the map's rows and the item, b2 for Direct3D 12 and the push constants for Vulkan.
struct GpuCasterDraw {
    float4 clip[4];
    std::uint32_t item;
};
// Whether any of it can lie between a map's light and what the map covers.
bool gpu_caster_in(const float4 (&clip)[4], const GpuCaster& caster);
// The vertex program, and the one a caster with holes has beside it.
std::span<const GpuProgram, 2> gpu_caster_programs();

// Bytes from the CPU into an image.
struct GpuFill {
    GpuImage image;
    std::uint32_t level, layer;
    std::uint32_t row;               // bytes a row; a buffer: all
    std::span<const std::byte> bytes;
};

struct GpuPlan {
    PictureMode mode = PictureMode::Enhanced;
    std::uint64_t shot = 0;
    std::vector<GpuTarget> targets;
    std::vector<GpuPass> passes;
    std::vector<GpuFill> fills;
    std::vector<std::byte> constants;
    EnhancedFrame enhanced;          // Enhanced: its frame; FrameData holds frame_bytes
    std::vector<std::byte> frame_bytes;
    PostFrame post{};
    BloomSettings bloom;
    PostLens lens{};                 // the lens's passes' b1
    GpuImage light = GpuImage::Lit;  // the scene's light before the air
    bool sky_due = false;            // Traced: the sky about the eye had changed
    std::vector<std::byte> decal_bytes;  // Enhanced: the decals Decals holds (a zero one where there are none)
    std::uint32_t decals = 0;            // how many of them are the frame's
    std::vector<GpuImage> fresh;     // made since the last frame: they hold nothing yet
};
// What is wrong with a list: a rule of this file's head broken, an image read that nothing wrote, read and written by one
// pass or in another use than the pass has for it. Empty: nothing.
std::string gpu_plan_fault(const GpuPlan& plan);

// What is loaded with a stage.
struct GpuStage {
    std::uint64_t id = 0;            // another for another stage
    EnhancedStage light;             // sky_levels is the cube's here
    const SkyCube* sky = nullptr;    // null: no sky is open
};

struct GpuView {
    EnhancedView eye;
    std::uint32_t width = 0, height = 0;           // the picture's; the scene's are eye's
    float half_width = 1.0f, half_height = 1.0f;   // the view's half size at a distance of one
    float2 jitter;                                 // of the camera, pixels
};

class SkyPostGpu {
public:
    explicit SkyPostGpu(const EnhancedChoices& choices = {}) : enhanced_(choices) {}

    void choose(const EnhancedChoices& choices);
    const EnhancedPbr& enhanced() const { return enhanced_; }
    // A lost device: every image is made and filled again.
    void forget();

    // The frame's list. The spans in it live as long as the stage does, and the rest for as long as the plan.
    // `decals`: the surfaces' (the game's NebulaFrameList.surface_decals), put on before any light in the enhanced picture
    // (the traced one puts them on in its own surface pass); past kPbrDecalsMost the nearest are kept, in the list's order.
    GpuPlan plan(PictureMode mode, const GpuView& view, const GpuStage& stage, std::span<const Lamp> lamps, const Display& display, const PostChoices& post,
                 std::span<const PbrDecal> decals = {});

private:
    EnhancedPbr enhanced_;
    std::vector<GpuTarget> made_;                           // the last frame's
    std::map<std::pair<GpuImage, std::uint32_t>, GpuState> state_;
    std::uint64_t stage_ = 0;
    bool staged_ = false;
    std::vector<std::byte> sky_drawn_;                      // the SkyFrame the picture about the eye was drawn by
    std::vector<float> noise_;
};

// The program's registers as one line, "file entry b0 t0 u0 s0", a scene's with "scene" at its end; every program of both
// modes, in the order of their names. What the shaders themselves bind is held to this (gpu_binds_golden.txt).
std::vector<std::string> gpu_bind_lines(std::span<const GpuPlan> plans);

}  // namespace galaxy::pbr
