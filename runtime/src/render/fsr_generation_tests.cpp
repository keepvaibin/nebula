// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// AMD's frame generation across a cut (fsr_frame_generation_core.inl), with AMD's own headers and stand-ins for its functions
// that keep what they are told: the picture after a cut starts the optical flow and the interpolation over, once, so no frame
// is made between two shots. The renderers hand it the upscaler's own answer (TemporalUpscaleInputs::reset), read here from
// their sources. And a test's copy of the frame made is asked of each frame that was made, and of none that failed.
//
// Vulkan's swap chain of AMD's presents from threads of its own: before the device is drained, a swap chain is changed or the
// program ends they are quiet, and a refused one is not asked for again at every frame (read from the sources too).
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <initializer_list>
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

// The text of the function whose definition starts with `head`, to its closing brace at the line's start.
std::string body(const std::string& text, const char* head) {
    const std::size_t at = text.find(head);
    if (at == std::string::npos) return {};
    const std::size_t end = text.find("\n}\n", at);
    return end == std::string::npos ? std::string() : text.substr(at, end - at);
}

// Whether `text` holds all of `parts`, one after the other.
bool in_order(const std::string& text, std::initializer_list<const char*> parts) {
    std::size_t at = 0u;
    for (const char* part : parts) {
        at = text.find(part, at);
        if (at == std::string::npos) return false;
        at += std::strlen(part);
    }
    return true;
}

unsigned count(const std::string& text, const char* what) {
    unsigned found = 0u;
    for (std::size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1u)) ++found;
    return found;
}

void vulkan_swap_chain() {
    const std::string amd = read(GALAXY_FSR_GENERATION_VK_CPP);
    const std::string renderer = read(GALAXY_RENDERER_VK_CPP);
    const std::string frame = read(GALAXY_RENDERER_VK_FRAME_CPP);
    check(!amd.empty() && !renderer.empty() && !frame.empty(), "vulkan: the sources are read");
    check(in_order(body(amd, "void FsrFrameGenerationVk::quiet("), {"impl_->core.configure(ffxGetSwapchainVK(swap_chain), false,", "ffxWaitForPresents("}),
          "vulkan: AMD's threads end before the last presents are waited for");
    check(in_order(body(amd, "void FsrFrameGenerationVk::destroy("), {"quiet(swap_chain);", "core.destroy();"}),
          "vulkan: AMD's context goes once its swap chain is quiet");
    check(in_order(body(renderer, "void RendererVk::drain_device() noexcept {"),
                   {"if (swapchain_fsr_) {", "fsr_generation_.quiet(swapchain_.handle);", "vkDeviceWaitIdle("}),
          "vulkan: AMD's swap chain is quiet before the device is drained");
    check(count(renderer, "vkDeviceWaitIdle(") == 1u && count(frame, "vkDeviceWaitIdle(") == 0u && count(renderer, "vkQueueWaitIdle(") == 0u &&
              count(frame, "vkQueueWaitIdle(") == 0u,
          "vulkan: the renderer drains the device in that one place");
    const std::string create = body(renderer, "bool RendererVk::create_swapchain() {");
    check(in_order(create, {"drain_device();", "fsr_generation_.destroy(swapchain_.handle);", "destroy_swapchain();", "create_swap_chain(info, handle, calls);"}),
          "vulkan: a swap chain made anew: quiet, then AMD's context, then the old swap chain, then the new one");
    check(in_order(body(renderer, "void RendererVk::shutdown("), {"drain_device();", "fsr_generation_.destroy(swapchain_.handle);", "destroy_swapchain();"}),
          "vulkan: the same at the end");
    check(in_order(body(renderer, "void RendererVk::shutdown("),
                   {"drain_device();", "        }\n        vk::FsrFrameGenerationVk::release_composition();", "context.shutdown("}) &&
              body(amd, "void FsrFrameGenerationVk::release_composition(").find("releaseUiBlitGpuResources(nullptr);") != std::string::npos,
          "vulkan: what AMD keeps for the whole program goes before its device, whichever swap chain was the last");
    check(in_order(body(renderer, "void RendererVk::release_surface() noexcept {"), {"drain_device();", "destroy_swapchain();", "vkDestroySurfaceKHR("}),
          "vulkan: a surface goes after its swap chain");
    check(in_order(create, {"if (!amd) {", "fsr_swapchain_refused_ = true;", "const bool made = create_swapchain();", "fsr_swapchain_refused_ = made;", "return made;"}) &&
              body(renderer, "bool RendererVk::fsr_generation_wanted() const {").find("!fsr_swapchain_refused_") != std::string::npos,
          "vulkan: a refused swap chain of AMD's is not asked for again at the next frame");
    check(in_order(body(renderer, "void RendererVk::follow_window_and_resize() {"),
                   {"if (get_render_config().frame_generation != 2u) {", "fsr_swapchain_refused_ = false;", "fsr_generation_wanted() != swapchain_fsr_"}),
          "vulkan: and asked for again once the setting is chosen again");
    check(in_order(body(amd, "bool FsrFrameGenerationVk::create_swap_chain("),
                   {"generation_present_queue() == VK_NULL_HANDLE", "generation_acquire_queue() == VK_NULL_HANDLE", "return false;", "loaded_unstable_layer()",
                    "return false;", "ffxReplaceSwapchainForFrameinterpolationVK("}),
          "vulkan: no swap chain of AMD's without its two queues, or beside a layer that crashes with it");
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
    core.configure(nullptr, false, {}, 0u, 0u, 0u, 0u);
    check(!told.config.frameGenerationEnabled, "a quiet swap chain is told to generate nothing");
    core.destroy();
    check(!core.prepare(nullptr, {}, {}, 0.0f, 0.0f, 1280u, 720u, 16.7f, 1.0f, 1000.0f, 1.0f, false), "nothing is prepared once gone");

    const std::string d3d12 = read(GALAXY_RENDERER_D3D12_CPP);
    const std::string vulkan = read(GALAXY_FSR_GENERATION_VK_CPP);
    check(d3d12.find("            prepare.reset = in.reset;\n") != std::string::npos, "Direct3D 12 hands over the upscaler's reset");
    check(vulkan.find("in.camera_near, in.camera_far, in.fov_y, in.reset);") != std::string::npos, "Vulkan hands over the upscaler's reset");
    vulkan_swap_chain();
    if (failures == 0) std::puts("fsr generation: ok");
    return failures == 0 ? 0 : 1;
}
