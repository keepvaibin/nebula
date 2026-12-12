// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The fade of what the detail levels leave out (G10.15, detail_governor.h): an ordered dither the stencil holds. The
// stencil's low four bits are the game's counts (nebula_game_api.h NEBULA_STENCIL_*: tested and written through
// kGameStencilMask); the high four hold each pixel's dither step, 0 to 15 (kBayer4, by the pixel's place in its 4x4
// square). A draw fading at step f (1 to 15 of kFadeSteps) keeps the pixels whose step is below f; the draw of the other
// side of a cross-fade keeps those at or above it, so the two share no pixel and leave none. The steps are written by
// the program NEBULA_SHADER_FADE_PATTERN (materials/fade_pattern.hlsl), one bit a draw, before a pass's first fading
// draw, and erased again after its last (or before a draw of the game's stencil): the game's saturating counts are the
// whole value's, so its draws find the high bits 0. No pixel program changes and no program is stored twice: a fading
// draw's pipeline differs only in its stencil test, and its step is the stencil reference the draw sets.
//
// The state bits from 27 are the renderer's, never the game's (nebula_model.h): they name the forms derived from a
// game pipeline (a fading side) or the pattern's own.

#include "galaxy/render/detail_governor.h"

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

// The game's fill while tracing (RenderCore::rt_fill_pipeline): both fade bits together, which no fading form sets, bits
// 30-31 naming the form. The fill (SceneFunction's SilhouetteAndFillShadow: half black where the volumes and marks
// left the stencil set, and the stencil cleared there) is drawn at its own place with no colour: it clears the
// game's bits there as the game does, so every later draw reads the stencil the game leaves, and parks
// kParkStencilBit where it would have drawn. Its colour is drawn over the traced picture where that bit stands (held),
// clearing it; the player's visible draws clear it first where they pass the depth (the game draws him after its
// fill). Held whole, the volumes' and marks' counts stood in the game's bits past the fill: the stencil tests after
// it (a lamp beam's colour) lit Toad's drop shadow orange on the Ocean Ring dock (RTQA-010). The bit is a step bit:
// while it is parked the walker draws no fading form (RenderCore::rt_stencil_parked_).
inline constexpr std::uint32_t kStateParkBoth = kStateFadeBelow | kStateFadeAbove;
inline constexpr std::uint32_t kStateFillPark = kStateParkBoth;                             // the bit set, no colour
inline constexpr std::uint32_t kStateFillHeld = kStateParkBoth | 1u << kStatePatternShift;   // the colour where it stands
inline constexpr std::uint32_t kStateParkClear = kStateParkBoth | 2u << kStatePatternShift;  // the bit cleared
inline constexpr std::uint32_t kParkStencilBit = 0x80u;  // the forms' reference

inline constexpr std::uint32_t kGameStencilMask = 0x0Fu;
inline constexpr std::uint32_t kFadeStencilMask = 0xF0u;
inline constexpr unsigned kFadeStencilShift = 4u;
static_assert(kFadeSteps == 16u, "four bits of steps");

// The dither: each pixel's step by its place in its 4x4 square (row by row), the order spreading each step's pixels.
inline constexpr std::uint8_t kBayer4[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

// The stencil a pipeline's state asks for, in the terms every renderer has: the test is the reference against the
// stencil value, both through compare_mask ("reference greater than the stencil").
enum class StencilCompare : std::uint8_t { Always, Equal, NotEqual, Greater, LessEqual };
enum class StencilOp : std::uint8_t { Keep, AddClamp, TakeClamp, Zero, Replace, AddWrap, TakeWrap };
struct StencilFace {
    StencilCompare compare = StencilCompare::Always;
    StencilOp pass = StencilOp::Keep;  // where the stencil and depth tests pass; Keep where either fails
};
struct StencilState {
    bool enabled = false;
    StencilFace front, back;
    std::uint8_t compare_mask = 0xFFu;
    std::uint8_t write_mask = 0xFFu;
    // The reference is the draw's (set_stencil_reference): the fading forms and the pattern's. The game's own tests read 0.
    bool draw_reference = false;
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
            s.write_mask = static_cast<std::uint8_t>(kGameStencilMask | kParkStencilBit);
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
        s.write_mask = (state & kStateFadeBelow) != 0u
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
        s.compare_mask = static_cast<std::uint8_t>(kFadeStencilMask);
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
        // NEBULA_STENCIL_VOLUME: back faces add, front faces take, wrapping.
        s.front.pass = StencilOp::TakeWrap;
        s.back.pass = StencilOp::AddWrap;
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

}  // namespace galaxy::render::core
