// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The dynamic state of each part of a graphics pipeline library (core/pipeline_part_state.h): the stencil reference a fading
// draw sets is the fragment shader part's, so a pipeline linked from parts reads it as a whole one does.
#include "pipeline_part_state.h"

#include <cstdio>

namespace {

bool expect(bool condition, const char* message) {
    if (!condition) std::fprintf(stderr, "FAILED: %s\n", message);
    return condition;
}

}  // namespace

int main() {
    using namespace galaxy::render::core;
    bool ok = true;
    const auto linked = [](bool reference) {
        return part_dynamic_states(PipelinePart::VertexInput, reference) | part_dynamic_states(PipelinePart::PreRasterization, reference) |
               part_dynamic_states(PipelinePart::FragmentShader, reference) | part_dynamic_states(PipelinePart::FragmentOutput, reference);
    };
    ok &= expect((part_dynamic_states(PipelinePart::FragmentShader, true) & kDynamicStencilReference) != 0u,
                 "a fading draw's stencil reference is the fragment shader part's dynamic state");
    ok &= expect((part_dynamic_states(PipelinePart::PreRasterization, true) & kDynamicStencilReference) == 0u,
                 "the pre-rasterisation part holds no stencil state");
    ok &= expect(part_dynamic_states(PipelinePart::PreRasterization, false) == (kDynamicViewport | kDynamicScissor),
                 "the viewport and scissor are the pre-rasterisation part's");
    ok &= expect(part_dynamic_states(PipelinePart::FragmentShader, false) == 0u, "a draw with the pipeline's own reference: none");
    ok &= expect(linked(true) == part_dynamic_states(PipelinePart::Whole, true), "linked from parts, a fading draw's pipeline is a whole one's");
    ok &= expect(linked(false) == part_dynamic_states(PipelinePart::Whole, false), "linked from parts, another pipeline is a whole one's");
    ok &= expect(part_dynamic_states(PipelinePart::VertexInput, true) == 0u && part_dynamic_states(PipelinePart::FragmentOutput, true) == 0u,
                 "the vertex input and output parts hold none of these");
    if (!ok) return 1;
    std::puts("pipeline part state tests passed");
    return 0;
}
