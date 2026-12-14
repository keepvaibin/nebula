// SPDX-License-Identifier: GPL-3.0-only
// The picture's last steps as one list of passes for every graphics API, and the same steps on the CPU for the tests and
// for what leaves the game as a file. The arithmetic is the shaders' own text (runtime/shaders/pbr/hdr_core.hlsli).
//
// The order (the light is linear, 1 = 100 cd/m2, until the display's curve):
//    1-4   surfaces, sky and stars, air, translucents            the renderer's own
//    5     exposure     hdr_exposure.hlsl histogram, settle
//    6     upscale or TAA                                        the renderer's own, with PostEye::exposure
//    7     the lens: field, haze, focus, sweep and grade         hdr_lens.hlsl, those the frame's PostLens asks for
//    8     bloom        karis_bloom.hlsl, seven levels; the flare with step 9
//    9-10  grade and display curve    hdr_post_composite.hlsl tone
//    11    mods' passes on the display's picture                 the renderer's own
//    12    sharpening   rcas_sharpen.hlsl
//    13-14 interface, display's signal and steps    hdr_post_composite.hlsl finish
// post_plan() takes no word of which renderer made the light, so the traced picture and the enhanced one cannot differ.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "galaxy/render/pbr/bloom.h"
#include "galaxy/render/pbr/celestial.h"
#include "galaxy/render/pbr/display_transform.h"
#include "galaxy/render/pbr/screen_lens_record.h"

namespace galaxy::pbr {
#include "../../../../shaders/pbr/hdr_core.hlsli"
#include "../../../../shaders/pbr/hdr_lens.hlsli"

static_assert(sizeof(PostFrame) == 144 && offsetof(PostFrame, sun_toward) == 32 && offsetof(PostFrame, half_view) == 64 && offsetof(PostFrame, grade_slope) == 96,
              "a constant buffer's rows of sixteen bytes");
static_assert(sizeof(PostEye) == 16 && sizeof(BloomStep) == 32);
static_assert(sizeof(LensShape) == 64 && sizeof(LensBeam) == 80 && sizeof(PostLens) == 944 && offsetof(PostLens, sweep_centre) == 32 && offsetof(PostLens, grade_tint) == 64 &&
                  offsetof(PostLens, field_inside) == 96 && offsetof(PostLens, shapes) == 112,
              "a constant buffer's rows of sixteen bytes");

// What a pass reads or writes. Level n of Bloom is 2^(n + 1) times smaller than the picture.
enum class PostImage : std::uint8_t {
    None,
    Light,       // the scene's, before the upscale
    Depth,
    Bins,        // kEyeBins words, zeroed once when made
    Eye,         // one PostEye, zeroed once when made; kept from frame to frame
    Upscaled,    // the scene's light at the picture's size
    Bloom,       // what the halving wrote
    BloomWide,   // what the building up wrote
    Bloomed,
    Signal,
    Sharpened,
    Interface,
    Noise,       // blue_noise_tile
    Output,
    Lens,        // the lens's passes' light between two of them, at the picture's size
    Lensed,      // what the last of them wrote: the bloom's light
    LensHalf     // the focus's: the light before it at half the size
};
struct PostUse {
    PostImage image = PostImage::None;
    std::uint32_t level = 0;
};

struct PostPass {
    const char* file;    // of runtime/shaders/pbr
    const char* entry;
    PostUse read[4];     // t0 up
    PostUse write[2];    // u0 up
    std::uint32_t groups_x, groups_y;
    bool bloom;          // `step` is its constants; else the PostFrame is
    BloomStep step;
    bool lens = false;   // the PostLens is its b1 as well
    bool samples = false;  // a lens pass that reads through the linear, clamped sampler (s0); a bloom step always does
};

// A stage's and a player's choices; the defaults leave the light as it is.
struct PostChoices {
    BloomSettings bloom;             // `share` times the game's own bloom volume
    float flare = 0.01f;             // of the sun's light
    float3 grade_slope{1.0f, 1.0f, 1.0f};
    float3 grade_offset;
    float3 grade_power{1.0f, 1.0f, 1.0f};
    float saturation = 1.0f;
    float own_exposure = 1.0f;
    float sharpen = -1.0f;           // 0 to 1; below 0: by the upscale
    std::uint32_t output_bits = 8;   // a channel's; 0: floats
    PostLens lens{};                 // the game's screen effects (screen_lens.h post_lens_of); all off by default
};

// What a frame's passes are given.
struct PostView {
    std::uint32_t width = 0, height = 0;              // the picture's
    std::uint32_t scene_width = 0, scene_height = 0;  // the light's
    float seconds = 0.0f;
    std::uint32_t shot = 0;
    std::uint32_t number = 0;
    float half_width = 1.0f, half_height = 1.0f;      // the view's half size at a distance of one
    float far_depth = 0.0f;
    float3 view[3];                                   // rows: the stage to the eye (x right, y up, the look down -z)
};

// The game's screen effects of a step (screen_lens_record.h) into a frame's choices: its PostLens, all but the depth's
// terms (SkyPostGpu's), and the flare's share, times the game's. `clock`: seconds, for the haze's flow.
void post_lens_of(const NebulaScreenLens& record, float clock, PostChoices& choices);

// The constants of a frame. The sun is the stage's one (StageLight), turned into the eye's space by `view` alone.
PostFrame post_frame(const PostView& view, const StageLight& light, float exposure_low, float exposure_high, const Display& display, const PostChoices& choices);

// The lens's passes a PostLens asks for, in their order: of field, haze, focus and sweep (the sweep's pass grades too).
// post_plan puts `halve` before the focus.
std::vector<const char*> lens_entries(const PostLens& lens);

// The passes of a frame in their order. Between `settle` and the first pass of the lens or the bloom the renderer
// upscales Light into Upscaled.
std::vector<PostPass> post_plan(const PostFrame& frame, const BloomSettings& bloom, const PostLens& lens = PostLens{});

// Blue noise: kNoiseSide x kNoiseSide values of 0 to 1, each once, whose neighbours are unlike (Ulichney's void and
// cluster), the same on every run.
inline constexpr std::uint32_t kNoiseSide = 64;
std::vector<float> blue_noise_tile();

// ---- The same steps on the CPU.
// What the meter reads of a picture: the mean of the middle pixels' luminances, log2 cd/m2.
float post_meter(std::span<const float3> light, const PostFrame& frame);
// The interface over a picture: premultiplied sRGB, as large as it; none: empty.
struct PostInterface {
    std::span<const float3> art;
    std::span<const float> cover;
};
// The light through every step from the exposure on, `eye` going one step on; what the display is sent, pixel by pixel.
std::vector<float3> post_picture(const BloomPicture& light, const PostFrame& frame, const BloomSettings& bloom, PostEye& eye, float sun_seen, const PostInterface& over,
                                 std::span<const float> noise);
// The same with the lens's passes after the exposure's meter, `depth` the scene's (frame.scene_size, the depth target's
// values) and `light` at the picture's size.
std::vector<float3> post_picture(const BloomPicture& light, std::span<const float> depth, const PostFrame& frame, const BloomSettings& bloom, const PostLens& lens,
                                 PostEye& eye, float sun_seen, const PostInterface& over, std::span<const float> noise);
// The lens's passes alone, as hdr_lens.hlsl runs them.
BloomPicture post_lens(const BloomPicture& light, std::span<const float> depth, const PostFrame& frame, const PostLens& lens);

}  // namespace galaxy::pbr
