// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// AMD's frame generation across a cut (fsr_frame_generation_core.inl), with AMD's own headers and stand-ins for its functions
// that keep what they are told: the picture after a cut starts the optical flow and the interpolation over, once, so no frame
// is made between two shots. The renderers hand it the upscaler's own answer (TemporalUpscaleInputs::reset), read here from
// their sources. And a test's copy of the frame made is asked of each frame that was made, and of none that failed.
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>

#include "fsr_frame_generation_core.inl"

namespace {

struct Told {
    bool flow_reset = false;
    bool frame_reset = false;
    unsigned flows = 0u;
    unsigned frames = 0u;
    FfxFrameGenerationConfig config{};
};
Told told;
FfxErrorCode frame_answer = FFX_OK;

int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL %s\n", what);
        ++failures;
    }
}

FfxErrorCode make_context(FfxInterface*, FfxEffect, FfxEffectBindlessConfig*, FfxUInt32* id) {
    *id = 1u;
    return FFX_OK;
}
FfxErrorCode drop_context(FfxInterface*, FfxUInt32) { return FFX_OK; }
FfxErrorCode make_resource(FfxInterface*, const FfxCreateResourceDescription*, FfxUInt32, FfxResourceInternal*) { return FFX_OK; }
FfxErrorCode drop_resource(FfxInterface*, FfxResourceInternal, FfxUInt32) { return FFX_OK; }
FfxResource give_resource(FfxInterface*, FfxResourceInternal) { return {}; }
FfxErrorCode take_config(const FfxFrameGenerationConfig* config) {
    told.config = *config;
    return FFX_OK;
}

unsigned copies = 0u;
void copied(void* context, FfxCommandList, const FfxResource& frame) {
    copies += context == &copies && frame.resource == &copies ? 1u : 100u;
}

std::string read(const char* path) {
    std::ifstream file(path, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    return text;
}

}  // namespace

FfxErrorCode ffxOpticalflowContextCreate(FfxOpticalflowContext*, FfxOpticalflowContextDescription*) { return FFX_OK; }
FfxErrorCode ffxOpticalflowGetSharedResourceDescriptions(FfxOpticalflowContext*, FfxOpticalflowSharedResourceDescriptions*) { return FFX_OK; }
FfxErrorCode ffxOpticalflowContextDispatch(FfxOpticalflowContext*, const FfxOpticalflowDispatchDescription* flow) {
    told.flow_reset = flow->reset;
    ++told.flows;
    return FFX_OK;
}
FfxErrorCode ffxOpticalflowContextDestroy(FfxOpticalflowContext*) { return FFX_OK; }
FfxErrorCode ffxFrameInterpolationContextCreate(FfxFrameInterpolationContext*, FfxFrameInterpolationContextDescription*) { return FFX_OK; }
FfxErrorCode ffxFrameInterpolationGetSharedResourceDescriptions(FfxFrameInterpolationContext*, FfxFrameInterpolationSharedResourceDescriptions*) { return FFX_OK; }
FfxErrorCode ffxFrameInterpolationPrepare(FfxFrameInterpolationContext*, const FfxFrameInterpolationPrepareDescription*) { return FFX_OK; }
FfxErrorCode ffxFrameInterpolationDispatch(FfxFrameInterpolationContext*, const FfxFrameInterpolationDispatchDescription* frame) {
    told.frame_reset = frame->reset;
    ++told.frames;
    return frame_answer;
}
FfxErrorCode ffxFrameInterpolationContextDestroy(FfxFrameInterpolationContext*) { return FFX_OK; }

int main() {
    // On the heap: AMD's contexts are too large for a test's stack.
    const auto made = std::make_unique<galaxy::render::FsrGenerationCore>();
    galaxy::render::FsrGenerationCore& core = *made;
    for (FfxInterface* side : {&core.shared, &core.generation}) {
        side->fpCreateBackendContext = make_context;
        side->fpDestroyBackendContext = drop_context;
        side->fpCreateResource = make_resource;
        side->fpDestroyResource = drop_resource;
        side->fpGetResource = give_resource;
        side->fpSwapChainConfigureFrameGeneration = take_config;
    }
    core.made = copied;
    core.made_context = &copies;
    check(core.create(1280u, 720u, 1920u, 1080u, FFX_SURFACE_FORMAT_R8G8B8A8_UNORM, FFX_SURFACE_FORMAT_R8G8B8A8_UNORM, false), "made");

    // One picture: its scene, its present, and AMD's swap chain asking for the frame before it.
    const auto prepare = [&](bool cut) {
        check(core.prepare(nullptr, {}, {}, 0.0f, 0.0f, 1280u, 720u, 16.7f, 1.0f, 1000.0f, 1.0f, cut), "prepared");
        core.configure(nullptr, true, {}, 0u, 0u, 1920u, 1080u);
        check(told.config.frameGenerationEnabled, "a prepared picture generates");
    };
    const auto generate = [&](std::uint64_t frame, bool swap_chain_reset) {
        FfxFrameGenerationDispatchDescription in{};
        in.frameID = frame;
        in.reset = swap_chain_reset;
        in.outputs[0].resource = &copies;
        return told.config.frameGenerationCallback(&in, told.config.frameGenerationCallbackContext);
    };
    const auto picture = [&](bool cut, bool swap_chain_reset = false) {
        prepare(cut);
        return generate(told.config.frameID, swap_chain_reset);
    };

    check(picture(false, true) == FFX_OK && told.flow_reset && told.frame_reset, "generation just turned on: the swap chain's reset is kept");
    check(picture(false) == FFX_OK && !told.flow_reset && !told.frame_reset, "a picture that goes on keeps the histories");
    check(picture(true) == FFX_OK && told.flow_reset, "a cut starts the optical flow over");
    check(told.frame_reset, "a cut makes no frame of the two shots");
    check(picture(false) == FFX_OK && !told.flow_reset && !told.frame_reset, "the picture after goes on: a cut resets once");

    // The next picture's scene is recorded before the swap chain asks for the cut's: each frame keeps its own answer.
    prepare(true);
    const std::uint64_t cut = told.config.frameID;
    prepare(false);
    check(generate(cut, false) == FFX_OK && told.frame_reset, "a cut is the picture's own, with the next one recorded");
    check(generate(cut + 1u, false) == FFX_OK && !told.frame_reset, "and not the next one's");

    check(told.flows == 6u && told.frames == 6u && copies == 6u, "every frame made was offered to the test's copy, as made");
    frame_answer = FFX_ERROR_BACKEND_API_ERROR;
    check(picture(false) != FFX_OK && copies == 6u, "a frame that failed is not");
    core.destroy();
    check(!core.prepare(nullptr, {}, {}, 0.0f, 0.0f, 1280u, 720u, 16.7f, 1.0f, 1000.0f, 1.0f, false), "nothing is prepared once gone");

    const std::string d3d12 = read(GALAXY_RENDERER_D3D12_CPP);
    const std::string vulkan = read(GALAXY_FSR_GENERATION_VK_CPP);
    check(d3d12.find("            prepare.reset = in.reset;\n") != std::string::npos, "Direct3D 12 hands over the upscaler's reset");
    check(vulkan.find("in.camera_near, in.camera_far, in.fov_y, in.reset);") != std::string::npos, "Vulkan hands over the upscaler's reset");
    if (failures == 0) std::puts("fsr generation: ok");
    return failures == 0 ? 0 : 1;
}
