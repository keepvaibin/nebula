// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// HDR10 with frame generation (W4 Pillar 2), read from the renderers' sources: no renderer holds the output to 8-bit SDR
// while DLSS's or AMD's frame generation runs; frame generation's HUD-less picture is in the swap chain's format and
// written with the swap chain's levels; AMD's context is made for the swap chain's format and encoding (HDR colour input
// for HDR10) and made again when either changes. What the GPU then shows needs the game run (not in Wave 4); what decides
// it is here, and each check fails when its line is changed back (the W4 report's planted faults).
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

namespace {
int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL %s\n", what);
        ++failures;
    }
}

std::string read(const char* path) {
    std::ifstream file(path, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    // A checkout under core.autocrlf writes CRLF: the anchors below are LF, so the text is read as LF.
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

bool has(const std::string& text, const char* what) { return text.find(what) != std::string::npos; }

void d3d12() {
    const std::string text = read(GALAXY_RENDERER_D3D12_CPP);
    check(!text.empty(), "d3d12: the renderer is read");
    const std::string reconcile = body(text, "void RendererD3D12::reconcile_hdr_output() {");
    check(!reconcile.empty(), "d3d12: reconcile_hdr_output is found");
    check(has(reconcile, "const bool wanted = hdr_output_wanted(cfg, display) && post_process_.ready();"),
          "d3d12: HDR10 is wanted by the setting and the display alone");
    check(!has(reconcile, "frame_generation_running()") && !has(reconcile, "fsr_swap_chain_") && !has(reconcile, "held"),
          "d3d12: frame generation holds neither HDR10 nor 10-bit SDR back");
    const std::string hudless = body(text, "void RendererD3D12::present_fg_hudless(");
    check(has(hudless, "const DXGI_FORMAT format = swap_chain_format();") && has(hudless, "rd.Format = format;") &&
              has(hudless, "fg_hudless_target_->GetDesc().Format != format") && !has(hudless, "kBackbufferFormat"),
          "d3d12: the HUD-less picture is in the swap chain's format, made again when it changes");
    check(has(hudless, "PostOutput shown = hdr_active_ ? hdr_output_ : PostOutput{};") && has(hudless, "kFramesInFlight, shown);"),
          "d3d12: the HUD-less picture is written with the swap chain's levels");
    // Row 859: with HDR output the scene is float, and CopyResource takes no other format.
    const std::string take = body(text, "void RendererD3D12::take_fg_hudless_scene() {");
    check(has(take, "const bool wide = live_->color->GetDesc().Format == kSceneHdrColorFormat;") &&
              has(take, "fg_hudless_scene_target_.hdr != wide") && has(take, "live_->map, true, false, 1u,"),
          "d3d12: the scene is taken into a target of its own format, made again when that changes");
    const std::string copy = body(text, "void RendererD3D12::copy_fg_hudless_display(");
    check(has(copy, "fg_hudless_display_.texture->GetDesc().Format != desc.Format"),
          "d3d12: the HUD-less display picture follows the shown picture's format");
    // The SDKs record legacy barriers: on the enhanced path they meet only in the common layout.
    check(has(hudless, "handed.texture(fg_hudless_target_.Get(), gpu::Use::ColorWrite, gpu::Use::Common);") &&
              has(hudless, "taken.texture(fg_hudless_target_.Get(), gpu::Use::Common, gpu::Use::ColorWrite);") &&
              has(text, "fg_hudless_common_, fsr_rect_[0]"),
          "d3d12: the HUD-less picture is handed to the SDKs in the common state and taken back");
    const std::string prepare = body(text, "void RendererD3D12::prepare_frame_generation() {");
    check(has(prepare, "fsr_generation_.matches(sizes[0], sizes[1], sizes[2], sizes[3], format, hdr_active_)") &&
              has(prepare, "fsr_generation_.create(device_.Get(), sizes[0], sizes[1], sizes[2], sizes[3], format, hdr_active_)") &&
              !has(prepare, "kBackbufferFormat"),
          "d3d12: AMD's context follows the swap chain's format and encoding");
}

void vulkan() {
    const std::string text = read(GALAXY_RENDERER_VK_CPP);
    const std::string frame = read(GALAXY_RENDERER_VK_FRAME_CPP);
    check(!text.empty() && !frame.empty(), "vulkan: the renderer is read");
    const std::string hdr = body(text, "bool RendererVk::wants_hdr() const {");
    const std::string ten = body(text, "bool RendererVk::wants_ten_bit() const {");
    check(!hdr.empty() && !ten.empty(), "vulkan: wants_hdr and wants_ten_bit are found");
    check(!has(hdr, "frame_generation_running") && !has(hdr, "fsr_generation_wanted") && !has(ten, "frame_generation_running") &&
              !has(ten, "fsr_generation_wanted"),
          "vulkan: frame generation holds neither HDR10 nor 10-bit SDR back");
    check(has(text, "vk::check(vkCreateRenderPass(device, &pass_info, nullptr, &hudless_pass_), \"HUD-less render pass\");"),
          "vulkan: a HUD-less pass in the present pass's format");
    const std::string hudless = body(frame, "void RendererVk::present_fg_hudless(");
    check(has(hudless, "context.create_texture(width, height, 1u, swapchain_.format, kUsage, true, \"frame generation HUD-less\")") &&
              has(hudless, "begin.renderPass = hudless_pass_;") && !has(hudless, "VK_FORMAT_R8G8B8A8_UNORM") &&
              !has(hudless, "rgba8_pass_"),
          "vulkan: the HUD-less picture is in the swap chain's format, in its pass");
    check(has(hudless, "static_cast<std::uint32_t>(content.height), true, allocate);") &&
              has(hudless, "post_.finish_present(commands, step, area, allocate, shown);"),
          "vulkan: written by the present pipelines with the swap chain's levels");
    check(has(text, "fsr_generation_.matches(sizes[0], sizes[1], sizes[2], sizes[3], swapchain_.format, swapchain_.hdr)") &&
              has(text, "fsr_generation_.create(sizes[0], sizes[1], sizes[2], sizes[3], swapchain_.format, swapchain_.hdr)"),
          "vulkan: AMD's context follows the swap chain's format and encoding");
    check(!has(text, "held_sdr") && !has(frame, "held_sdr"), "vulkan: no picture held SDR");
    const std::string copy = body(frame, "void RendererVk::copy_fg_hudless_display(");
    check(has(copy, "const bool wide = dest.texture->format == VK_FORMAT_R16G16B16A16_SFLOAT;") &&
              has(copy, "fg_hudless_display_->format != format") && has(copy, "begin.renderPass = wide ? color_pass_wide_ : color_pass_;"),
          "vulkan: the HUD-less display picture keeps the shown picture's light past white");
    // The present pipelines draw in the HUD-less pass, so its dependencies are the present pass's, and its target's
    // framebuffer is made for it whatever its format (10-bit: also the scene copies' format).
    check(!has(text, "hudless_dependencies") && has(hudless, "framebuffer_for(*fg_hudless_target_, hudless_pass_);"),
          "vulkan: the HUD-less pass and its framebuffer are ones the present pipelines may draw in");
    // Row 936: AMD's swap chain is AMD's object; its own call takes the metadata.
    const std::string metadata = body(text, "void RendererVk::apply_hdr_metadata(");
    check(has(metadata, "swapchain_calls_.set_hdr_metadata(context.device(), 1u, &swapchain_.handle, &meta);") &&
              !has(metadata, "vkSetHdrMetadataEXT(") &&
              has(read(GALAXY_FSR_GENERATION_VK_CPP), "calls.set_hdr_metadata = functions.setHdrMetadataEXT;"),
          "vulkan: HDR metadata goes to AMD's swap chain by AMD's own call");
}

void metal() {
    const std::string text = read(GALAXY_RENDERER_MTL_MM);
    const std::string hdr = body(text, "bool RendererMtl::wants_hdr() const {");
    check(!hdr.empty() && !has(hdr, "frame_generation_running"), "metal: frame generation does not hold HDR10 back");
}

void amd_context() {
    const std::string text = read(GALAXY_FSR_GENERATION_CORE_INL);
    check(has(text, "description.flags = FFX_FRAMEINTERPOLATION_ENABLE_DEPTH_INVERTED | (hdr ? FFX_FRAMEINTERPOLATION_ENABLE_HDR_COLOR_INPUT : 0u);"),
          "amd: an HDR10 swap chain's context takes HDR colour input");
    check(has(text, "display_height_ == display_height && format_ == format && hdr_ == hdr;"),
          "amd: the context matches the swap chain's format and encoding, or is made again");
}
}  // namespace

int main() {
    d3d12();
    vulkan();
    metal();
    amd_context();
    if (failures != 0) {
        std::printf("hdr frame generation: %d failures\n", failures);
        return 1;
    }
    std::printf("hdr frame generation: passed\n");
    return 0;
}
