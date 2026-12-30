// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The wide 3D scene's camera (scene_camera.h, scene_camera.hlsl turned to MSL at build) on Metal, as
// vk/scene_camera_vk.h for Vulkan. meter runs with no encoder open, widen and draw inside the scene pass they name.
//
// Plain C++ (mtl_context.h): Metal's objects are mtl::Object.
#pragma once

#include "galaxy/render/mtl/mtl_context.h"

#include <array>
#include <memory>
#include <span>
#include <vector>

namespace galaxy::render::mtl {

class SceneCamera {
public:
    SceneCamera() = default;
    SceneCamera(const SceneCamera&) = delete;
    SceneCamera& operator=(const SceneCamera&) = delete;
    ~SceneCamera() { shutdown(); }

    // False (the device cannot read and write one texture in a pass, or a program fails) leaves the camera off.
    // `depth_format`: the scene pass's depth and stencil target.
    bool initialize(Format depth_format);
    // The passes' pipelines, made at the renderer's start: the widen for each wide scene pass, the camera's three forms for
    // each scene pass.
    void prepare_pipelines(std::span<const ScenePassFormat> scene_passes, std::span<const ScenePassFormat> wide_passes);
    void shutdown() noexcept;
    [[nodiscard]] bool ready() const noexcept { return ready_; }
    // Asked before the scene goes into the wide colour: every pipeline that brings it back out is there at this sample count.
    // Without one the scene would stay in the wide target and the picture be black behind the game's own 2D; so the camera stays
    // off, as where it has no meter. One the device refused is not asked for again.
    [[nodiscard]] bool can_show(Format scene_color, Format wide_color, unsigned samples);
    // Each works in the top-left `width` x `height` of its targets (the scene's drawn part: dynamic resolution's
    // rectangle, or all of them).
    // `picture` is the scene target's colour; every sample of the wide target (the pass `encoder`'s colour, of
    // `color_format` over `samples` samples a pixel) takes it.
    void widen(Object encoder, Format color_format, unsigned samples, const Texture& picture, unsigned width, unsigned height);
    // `wide` is the resolved wide colour. Below zero `seconds` starts the eye open. `commands`: an
    // id<MTLCommandBuffer> with no encoder open.
    void meter(Object commands, const Texture& wide, const Texture& depth, unsigned width, unsigned height, float seconds);
    // `wide` is the wide colour: the multisampled target when `per_sample` or `resolve`, else the resolved one.
    void draw(Object encoder, Format color_format, unsigned samples, const Texture& wide, unsigned width, unsigned height,
              bool per_sample, bool resolve = false);

private:
    enum Kind : unsigned { kWiden, kCamera, kCameraSamples, kCameraResolve, kKinds };
    [[nodiscard]] Object function(unsigned index);  // id<MTLFunction>, by kShaders' order
    [[nodiscard]] Object pipeline(Kind kind, Format color_format, unsigned samples);
    void full_screen(Object encoder, Object pipeline, const Texture& sampled, unsigned width, unsigned height) const;

    std::shared_ptr<Texture> exposure_;
    Format depth_format_ = Format::Depth32fStencil8;
    std::array<Object, 6> functions_{};  // id<MTLFunction>
    Object meter_ = nullptr;             // id<MTLComputePipelineState>
    Object no_depth_ = nullptr;          // id<MTLDepthStencilState>
    struct Made {
        Kind kind = kWiden;
        Format color = Format::None;
        unsigned samples = 0;
        Object pipeline = nullptr;  // id<MTLRenderPipelineState>; null for a key that could not be made (not tried again)
        bool failed = false;
    };
    // One entry per key asked for, never evicted: a few dozen keys at most, and a pipeline a frame in flight uses is
    // never let go of.
    std::vector<Made> pipelines_;
    bool exposure_ready_ = false;
    bool ready_ = false;

public:
    // svc.display: one output's own metered exposure (renderer_mtl_display.mm). make_targets makes its texture once;
    // false: none could be made.
    struct Targets {
        std::shared_ptr<Texture> exposure;
        bool exposure_ready = false;
    };
    [[nodiscard]] static bool make_targets(Targets& targets);
    void swap_targets(Targets& other) noexcept {
        std::swap(exposure_, other.exposure);
        std::swap(exposure_ready_, other.exposure_ready);
    }
};

}  // namespace galaxy::render::mtl
