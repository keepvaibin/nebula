// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The fade of what the detail levels leave out (G10.15, detail_governor.h): a blue-noise stipple the stencil holds. The
// stencil's low four bits are the game's counts (nebula_game_api.h NEBULA_STENCIL_*: tested and written through
// kGameStencilMask); the high four hold each pixel's stipple step, 0 to 15 (fade_step: kFadeNoise at the pixel's place
// in its 16x16 tile, the tile moved each frame). A draw fading at step f (1 to 15 of kFadeSteps) keeps the pixels whose step is below f; the draw of the other
// side of a cross-fade keeps those at or above it, so the two share no pixel and leave none. The steps are written by
// the program NEBULA_SHADER_FADE_PATTERN (materials/fade_pattern.hlsl), one bit a draw, before a pass's first fading
// draw, and erased again after its last (or before a draw of the game's stencil): the game's saturating counts are the
// whole value's, so its draws find the high bits 0. No pixel program changes and no program is stored twice: a fading
// draw's pipeline differs only in its stencil test, and its step is the stencil reference the draw sets.
//
// The state bits from 27 are the renderer's, never the game's (nebula_model.h): they name the forms derived from a
// game pipeline (a fading side) or the pattern's own.

#include "galaxy/render/detail_governor.h"

#include <nebula_frame_list.h>
#include <nebula_model.h>

#include <cstdint>

namespace galaxy::render::core {

inline constexpr std::uint32_t kStateFadeBelow = 1u << 27u;     // keeps the pixels whose step is below the draw's fade
inline constexpr std::uint32_t kStateFadeAbove = 1u << 28u;     // keeps those at or above it (a cross-fade's other side)
inline constexpr std::uint32_t kStatePatternWrite = 1u << 29u;  // writes one bit of the steps: bits 30-31 say which
inline constexpr unsigned kStatePatternShift = 30u;
// With kStatePatternWrite: the steps' erase, all four bits set to 0 (the draw's reference) at every pixel.
inline constexpr std::uint32_t kStatePatternErase = kStatePatternWrite | kStateFadeBelow;
inline constexpr std::uint32_t kStateRendererBits = 0x1Fu << 27u;
// The same two while the traced fill's mark is parked in the top step bit (kParkStencilBit, below): the three step bits
// under it hold half the pixel's step (0 to 7), tested and erased alone, so a draw fades in eighths and the mark stands.
inline constexpr std::uint32_t kStateFadeParked = kStateFadeBelow | 1u << kStatePatternShift;
inline constexpr std::uint32_t kStatePatternEraseParked = kStatePatternErase | 1u << kStatePatternShift;

// The game's fill while tracing (RenderCore::rt_fill_pipeline): both fade bits together, which no fading form sets, bits
// 30-31 naming the form. The fill (SceneFunction's SilhouetteAndFillShadow: half black where the volumes and marks
// left the stencil set, and the stencil cleared there) is drawn at its own place with no colour: it clears the
// game's bits there as the game does, so every later draw reads the stencil the game leaves, and parks
// kParkStencilBit where it would have drawn. Its colour is drawn over the traced picture where that bit stands (held),
// clearing it; the player's visible draws clear it first where they pass the depth (the game draws him after its
// fill). Held whole, the volumes' and marks' counts stood in the game's bits past the fill: the stencil tests after
// it (a lamp beam's colour) lit Toad's drop shadow orange on the Ocean Ring dock (RTQA-010). The bit is a step bit:
// while it is parked the walker's fading forms leave it (kStateFadeParked; RenderCore::rt_stencil_parked_).
inline constexpr std::uint32_t kStateParkBoth = kStateFadeBelow | kStateFadeAbove;
inline constexpr std::uint32_t kStateFillPark = kStateParkBoth;                             // the bit set, no colour
inline constexpr std::uint32_t kStateFillHeld = kStateParkBoth | 1u << kStatePatternShift;   // the colour where it stands
inline constexpr std::uint32_t kStateParkClear = kStateParkBoth | 2u << kStatePatternShift;  // the bit cleared
inline constexpr std::uint32_t kParkStencilBit = 0x80u;  // the forms' reference

// A blended code-drawn surface the tracer shades (RenderCore::rt_solid_pipeline): the game's draw with no blend, so it
// writes the visibility word as any solid does. Its stencil is the game's own.
inline constexpr std::uint32_t kStateTracedSolid = 1u << kStatePatternShift;
// A blended draw's state as a solid's (bits 0-9 the blend: 0 replaces): its depth test and write, culling, stencil and
// colour writes as they were.
[[nodiscard]] constexpr std::uint32_t rt_solid_state(std::uint32_t state) noexcept {
    return (state & ~(kStateRendererBits | 0x3FFu)) | kStateTracedSolid;
}
// A goo's body is a hull the game draws by its far wall alone: its near side is flat layers of lines, which are left out while tracing.
// Its solid is that near side (culling the back in place of the front); any blended draw, and any other culling, as it was.
[[nodiscard]] constexpr std::uint32_t rt_near_side(std::uint32_t state) noexcept {
    return (state & 0x3FFu) == 0u && (state >> 15u & 3u) == 2u ? state ^ 3u << 15u : state;
}

inline constexpr std::uint32_t kGameStencilMask = 0x0Fu;
inline constexpr std::uint32_t kFadeStencilMask = 0xF0u;
inline constexpr std::uint32_t kParkedFadeMask = kFadeStencilMask & ~kParkStencilBit;
inline constexpr unsigned kFadeStencilShift = 4u;
static_assert(kFadeSteps == 16u, "four bits of steps");

// The step of a solid the game itself fades (NEBULA_ITEM_FADE: the traced player as the camera nears his head), in the
// stipple's own steps: 0 drawn nowhere, kFadeSteps (a draw without the flag) whole.
static_assert(kFadeSteps == NEBULA_ITEM_FADE_STEPS, "the game's fade is in the stipple's steps");
[[nodiscard]] constexpr unsigned game_fade(std::uint32_t item_flags) noexcept {
    return (item_flags & NEBULA_ITEM_FADE) != 0u ? (item_flags >> NEBULA_ITEM_FAR_NEAR_SHIFT) & 0xFu : kFadeSteps;
}

// The stipple: spatiotemporal blue noise. kFadeNoise is the ranks (0 to 255, row by row) of a 16x16 void-and-cluster tile
// (Ulichney 1993: toroidal Gaussian of sigma 1.9, from a seeded tenth): every threshold of it spreads its pixels evenly,
// with no low-frequency clumps and no grid (a 4x4 ordered pattern's cross-hatch, which a fading tower showed as a
// screen-door of crosses). A pixel's step is its rank's top four bits at its place in the tile, the tile moved each frame
// by fade_shift (the R2 sequence, Roberts 2018): each pixel takes another rank each frame, every frame's pattern as even,
// so a temporal resolve averages a fade into a smooth dissolve.
inline constexpr unsigned kFadeTile = 16u;
inline constexpr std::uint8_t kFadeNoise[kFadeTile * kFadeTile] = {
    184, 50, 7, 23, 188, 39, 155, 194, 125, 146, 109, 16, 44, 245, 212, 29,
    253, 171, 229, 209, 81, 99, 15, 227, 59, 251, 37, 222, 150, 63, 111, 134,
    34, 121, 62, 157, 136, 247, 175, 90, 28, 181, 74, 100, 173, 91, 195, 73,
    220, 93, 107, 198, 43, 219, 70, 117, 160, 215, 133, 240, 24, 208, 12, 162,
    189, 4, 242, 27, 126, 8, 204, 144, 46, 197, 2, 56, 124, 232, 142, 52,
    130, 149, 77, 182, 165, 57, 102, 237, 18, 113, 87, 154, 186, 41, 84, 249,
    19, 211, 45, 234, 88, 190, 35, 224, 80, 168, 254, 218, 105, 69, 178, 115,
    97, 170, 67, 143, 110, 250, 153, 131, 179, 64, 14, 202, 31, 164, 10, 201,
    246, 36, 228, 122, 0, 17, 72, 210, 26, 118, 145, 49, 135, 236, 221, 55,
    132, 159, 25, 193, 207, 174, 51, 98, 230, 191, 243, 96, 75, 116, 148, 89,
    79, 183, 104, 60, 82, 226, 161, 140, 40, 83, 3, 176, 214, 22, 192, 6,
    48, 216, 255, 152, 38, 127, 114, 248, 61, 203, 163, 128, 42, 65, 158, 238,
    120, 20, 137, 95, 231, 199, 9, 185, 21, 151, 103, 225, 252, 180, 108, 205,
    169, 71, 11, 177, 53, 30, 76, 92, 217, 119, 32, 54, 13, 94, 141, 33,
    223, 196, 241, 112, 213, 166, 139, 235, 172, 68, 239, 138, 200, 78, 233, 58,
    101, 86, 147, 129, 66, 244, 106, 47, 5, 206, 85, 187, 167, 123, 1, 156,
};
// The frame's shift of the tile: x in bits 0-3, y in bits 4-7 (the R2 sequence's two fractions in 32-bit fixed point,
// from a half). The pattern's draw carries it in its flags (bits 12-19: materials/fade_pattern.hlsl).
[[nodiscard]] constexpr unsigned fade_shift(std::uint64_t frame) noexcept {
    const auto x = static_cast<std::uint32_t>(0x80000000u + frame * 3242174889u) >> 28u;
    const auto y = static_cast<std::uint32_t>(0x80000000u + frame * 2447445414u) >> 28u;
    return x | y << 4u;
}
// A pixel's step (0 to 15) at (x, y) under a frame's shift.
[[nodiscard]] constexpr unsigned fade_step(unsigned x, unsigned y, unsigned shift) noexcept {
    return kFadeNoise[((y + (shift >> 4u)) % kFadeTile) * kFadeTile + (x + (shift & 15u)) % kFadeTile] >> 4u;
}

// The stencil a pipeline's state asks for, in the terms every renderer has: the test is the reference against the
// stencil value, both through compare_mask ("reference greater than the stencil").
enum class StencilCompare : std::uint8_t { Always, Equal, NotEqual, Greater, LessEqual };
enum class StencilOp : std::uint8_t { Keep, AddClamp, TakeClamp, Zero, Replace, AddWrap, TakeWrap };
struct StencilFace {
    StencilCompare compare = StencilCompare::Always;
    StencilOp pass = StencilOp::Keep;  // where the stencil and depth tests pass
};
struct StencilState {
    bool enabled = false;
    StencilFace front, back;
    std::uint8_t compare_mask = 0xFFu;
    std::uint8_t write_mask = 0xFFu;
    // The reference is the draw's (set_stencil_reference): the fading forms and the pattern's. The game's own tests read 0.
    bool draw_reference = false;
    // The draw's depth is clamped to the depth range, not clipped by it (NEBULA_STENCIL_VOLUME_CLAMPED: a back face past
    // the far plane still counts).
    bool depth_clamp = false;
};

[[nodiscard]] constexpr StencilState stencil_state(std::uint32_t state) noexcept {
    StencilState s{};
    if ((state & kStatePatternWrite) == 0u && (state & kStateParkBoth) == kStateParkBoth) {
        s.enabled = true;
        s.draw_reference = true;  // kParkStencilBit
        const std::uint32_t form = (state >> kStatePatternShift) & 3u;
        if (form == 0u) {
            // The game's own test on its bits; where it passes, its bits 0 and the bit set (the reference, REPLACE).
            const std::uint32_t test = (state >> 20u) & 3u;
            const StencilCompare compare = test == 2u ? StencilCompare::Equal : test == 3u ? StencilCompare::NotEqual
                                                                                            : StencilCompare::Always;
            s.front = s.back = {compare, StencilOp::Replace};
            s.compare_mask = static_cast<std::uint8_t>(kGameStencilMask);
            // A game draw with no stencil of its own (the player's rim, RenderCore::rt_review_hidden) leaves the game's
            // bits as they are: the bit alone is set.
            s.write_mask = static_cast<std::uint8_t>(test == 0u ? kParkStencilBit : kGameStencilMask | kParkStencilBit);
        } else {
            s.front = s.back = {form == 1u ? StencilCompare::Equal : StencilCompare::Always, StencilOp::Zero};
            s.compare_mask = form == 1u ? static_cast<std::uint8_t>(kParkStencilBit) : std::uint8_t{0u};
            s.write_mask = static_cast<std::uint8_t>(kParkStencilBit);
        }
        return s;
    }
    if ((state & kStatePatternWrite) != 0u) {
        s.enabled = true;
        s.front = s.back = {StencilCompare::Always, StencilOp::Replace};
        s.compare_mask = 0u;
        s.write_mask = (state & kStatePatternEraseParked) == kStatePatternEraseParked ? static_cast<std::uint8_t>(kParkedFadeMask)
                       : (state & kStateFadeBelow) != 0u
                           ? static_cast<std::uint8_t>(kFadeStencilMask)
                           : static_cast<std::uint8_t>(1u << (kFadeStencilShift + ((state >> kStatePatternShift) & 3u)));
        s.draw_reference = true;
        return s;
    }
    if ((state & (kStateFadeBelow | kStateFadeAbove)) != 0u) {
        // A fading form of a draw with no stencil of its own (the walker fades no other).
        s.enabled = true;
        const StencilCompare compare = (state & kStateFadeBelow) != 0u ? StencilCompare::Greater : StencilCompare::LessEqual;
        s.front = s.back = {compare, StencilOp::Keep};
        s.compare_mask = static_cast<std::uint8_t>((state & kStateFadeParked) == kStateFadeParked ? kParkedFadeMask : kFadeStencilMask);
        s.write_mask = 0u;
        s.draw_reference = true;
        return s;
    }
    const std::uint32_t test = (state >> 20u) & 3u;
    if (test == 0u) {
        return s;
    }
    // nebula_game_api.h: always, where zero, where not. The game's counts are its four bits (nebula_game_api.h: at most 15
    // shapes over a pixel; FRAME-MODEL 2.12): tested and written through the low bits, so the steps of a fading draw
    // never read as a count. The walker erases the steps before any of the game's stencil draws (fade_pattern).
    constexpr StencilCompare kTest[4] = {StencilCompare::Always, StencilCompare::Always, StencilCompare::Equal,
                                         StencilCompare::NotEqual};
    constexpr StencilOp kOp[4] = {StencilOp::Keep, StencilOp::AddClamp, StencilOp::TakeClamp, StencilOp::Zero};
    s.enabled = true;
    s.front = s.back = {kTest[test], kOp[(state >> 22u) & 3u]};
    if ((state & NEBULA_STATE_STENCIL_VOLUME) != 0u) {
        // NEBULA_STENCIL_VOLUME: back faces add, front faces take, wrapping, where the depth passes (behind the surface,
        // under the volume material's GEQUAL: Carmack's reverse). NEBULA_STENCIL_VOLUME_CLAMPED (operation bits 1): the
        // same with the shape's depth clamped instead of clipped, so a back face past the far plane still counts.
        s.front = s.back = {kTest[test], StencilOp::Keep};
        s.front.pass = StencilOp::TakeWrap;
        s.back.pass = StencilOp::AddWrap;
        s.depth_clamp = ((state >> 22u) & 3u) == 1u;
    }
    s.compare_mask = static_cast<std::uint8_t>(kGameStencilMask);
    s.write_mask = static_cast<std::uint8_t>(kGameStencilMask);
    return s;
}

// A fading draw's stencil reference: its step in the high bits (1 to 15; 0 and kFadeSteps are never a fading draw's).
[[nodiscard]] constexpr std::uint32_t fade_reference(unsigned fade) noexcept {
    return (fade & 15u) << kFadeStencilShift;
}
inline constexpr std::uint32_t kPatternReference = 0xFFu;
// The parked form's (kStateFadeParked): the fade in eighths, never none and never whole, against half the pixel's step.
[[nodiscard]] constexpr std::uint32_t parked_fade_reference(unsigned fade) noexcept {
    const unsigned eighths = (fade + 1u) / 2u;
    return (eighths > 7u ? 7u : eighths) << kFadeStencilShift;
}
// The writes of the pattern: four, a step bit each; parked three, the step's bits 1 to 3 in the stencil's 4 to 6.
[[nodiscard]] constexpr unsigned pattern_writes(bool parked) noexcept {
    return parked ? 3u : 4u;
}
[[nodiscard]] constexpr unsigned pattern_step_bit(unsigned write, bool parked) noexcept {
    return write + (parked ? 1u : 0u);
}

}  // namespace galaxy::render::core
