// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The dynamic state each part of a graphics pipeline library carries (pipelines_vk.cpp, VK_EXT_graphics_pipeline_library).
// A linked pipeline's dynamic state is what its parts were made with, each part for its own state only: the viewport and
// scissor are pre-rasterisation state, the stencil reference fragment shader state (the Vulkan specification, "Graphics
// Pipeline Library", the dynamic states of each subset). The stencil reference given to the pre-rasterisation part alone
// left every pipeline linked from parts with a fixed reference of 0: a fading draw's step and the fade pattern's bits never
// reached the stencil test, and the validation layer refused each such draw (VUID-vkCmdDraw-None-08608: the reference set
// with vkCmdSetStencilReference for a pipeline that holds its own). Seen on an RTX 4070 Laptop GPU (driver 620.85.02) and
// Linux, in Beach Bowl.

#include <cstdint>

namespace galaxy::render::core {

enum class PipelinePart : std::uint8_t { VertexInput, PreRasterization, FragmentShader, FragmentOutput, Whole };

inline constexpr std::uint32_t kDynamicViewport = 1u << 0u;
inline constexpr std::uint32_t kDynamicScissor = 1u << 1u;
inline constexpr std::uint32_t kDynamicStencilReference = 1u << 2u;

// The dynamic states (kDynamic*) a part is made with; `draw_reference`: the draw sets the stencil reference
// (core/fade_stencil.h StencilState::draw_reference). Whole: a pipeline made in one piece.
[[nodiscard]] constexpr std::uint32_t part_dynamic_states(PipelinePart part, bool draw_reference) noexcept {
    const std::uint32_t reference = draw_reference ? kDynamicStencilReference : 0u;
    switch (part) {
        case PipelinePart::PreRasterization: return kDynamicViewport | kDynamicScissor;
        case PipelinePart::FragmentShader: return reference;
        case PipelinePart::Whole: return kDynamicViewport | kDynamicScissor | reference;
        case PipelinePart::VertexInput:
        case PipelinePart::FragmentOutput: break;
    }
    return 0u;
}

}  // namespace galaxy::render::core
