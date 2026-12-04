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
