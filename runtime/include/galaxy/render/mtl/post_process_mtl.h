// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Presentation post-processing on Metal, the other renderers' chain (post_process.h, vk/post_process_vk.h) with the
// same shaders: SMAA 1x or FXAA of the 3D scene before the 2D layer draws, so menus and text stay sharp, and the
// scaling chain to the window (FSR 1 EASU when enlarging, else the footprint box filter, then RCAS). The programs are
// post_process.hlsl's, turned to MSL and compiled into the app's utility.metallib at build (mtl/utility_msl.h post_msl);
// the passes are made at the renderer's start. Without them the renderer presents with its plain blit.
//
// Plain C++ (mtl_context.h): Metal's objects are mtl::Object.
#pragma once

#include "galaxy/render/gpu_types.h"
#include "galaxy/render/mtl/metalfx_mtl.h"
#include "galaxy/render/mtl/mtl_context.h"
#include "galaxy/render/post_process_settings.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

namespace galaxy::render::mtl {

class PostProcessor {
public:
    PostProcessor() = default;
    PostProcessor(const PostProcessor&) = delete;
    PostProcessor& operator=(const PostProcessor&) = delete;
    ~PostProcessor() { shutdown(); }

    // The settings and formats. `scene_format`: the scene target's colour (pictures between passes have it too);
    // `depth_format`: the scene pass's depth and stencil target.
    void initialize(const PostProcessSettings& settings, Format scene_format, Format depth_format);
    void shutdown() noexcept;
    // Makes every pass, at the renderer's start on a worker of its own: the functions, the pipelines between passes, the
    // scene's anti-aliasing at each of `sample_counts`, and the passes into a `present_format` picture. False: the chain
    // is off.
    bool build(std::span<const unsigned> sample_counts, Format present_format);
    // After build, on the render thread before the first frame: submits the SMAA and FXAA self-tests and returns
    // without waiting for them (poll_self_test reads them). True when the chain is ready.
    bool finish_build();
    // Once a frame: the self-tests' results once the GPU has run them (a pass that failed is turned off), or a failure
    // after kSelfTestWaitMs. True when status() changed.
    bool poll_self_test();
    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] const PostProcessStatus& status() const noexcept { return status_; }
    [[nodiscard]] const PostProcessSettings& settings() const noexcept { return settings_; }
    // New settings between frames; an SMAA quality change rebuilds its two pipelines.
    void apply_settings(const PostProcessSettings& settings);

    // Scene AA of the scene target colour `color` (no encoder open on `commands`, an id<MTLCommandBuffer>), in two
    // parts around the renderer beginning its scene pass again: prepare_scene_aa records the passes before (a copy of
    // the scene, SMAA's edges and weights) and returns the pass to finish with; finish_scene_aa draws the result into
    // the open scene pass `encoder` (an id<MTLRenderCommandEncoder> over `samples` samples a pixel), RGB only (the
    // alpha the game left there stays). With `trade` (a single-sample scene) a pass that runs reads the scene's own
    // image instead of a copy (scene_traded), and finish_scene_aa writes every pixel and channel of the image that took
    // its place (the alpha the scene's): the scene pass may open without loading it. `width` x `height` is the scene
    // target's size, `picture_width` x `picture_height` the part of it the picture is drawn in from its top left
    // (dynamic resolution's rectangle; the whole target without it): the passes work in that part and read no
    // further, their targets staying the target's size so a step change makes none again.
    using SceneTrade = std::function<std::shared_ptr<Texture>(std::shared_ptr<Texture> spare)>;
    AaRun prepare_scene_aa(Object commands, const Texture& color, unsigned width, unsigned height, unsigned picture_width,
                           unsigned picture_height, unsigned display_width, unsigned display_height,
                           const SceneTrade& trade = {});
    void finish_scene_aa(Object encoder, AaRun pass, unsigned width, unsigned height, unsigned samples);
    [[nodiscard]] bool scene_traded() const noexcept { return scene_traded_; }

    // The 3D scene at the output's size, before the 2D layer is drawn (RendererMtl::enter_output_scene): `source`, a whole
    // `scene` sized picture. prepare_finish, with no pass open, has the spatial upscaler make `target` (the internal
    // resolution) where one is chosen and the target is not the output; finish_scene fits that, or the scene, to the output
    // with the box filter in the open single-sample scene pass. No pipeline: nothing can be drawn.
    struct FinishStep {
        Object pipeline = nullptr;  // id<MTLRenderPipelineState>
        Object input = nullptr;     // id<MTLTexture>
        PostConstants constants{};
        Extent output{};
    };
    FinishStep prepare_finish(Object commands, const Texture& source, Extent scene, Extent target, Extent output);
    void finish_scene(Object encoder, const FinishStep& step);

    // The scaling chain from `source` to a `target_width` x `target_height` picture: prepare records the passes
    // before the target's own pass (into the window-sized intermediate); finish draws the last one in the target's
    // pass `encoder` at `viewport`, whose origin is the picture's in the target, dithered for an 8-bit window or
    // encoded as `output` says. `target_format`: the target's pixel format.
    struct PresentStep {
        Object pipeline = nullptr;  // id<MTLRenderPipelineState>; null: the renderer draws with its blit
        Object input = nullptr;     // id<MTLTexture>
        PostConstants constants{};
        bool ten_bit = false;       // the target keeps the scene's ten bits a channel: the last write is plain
    };
    // `hdr`: the target is written as HDR10 (finish_present's `output`), never as a plain copy.
    PresentStep prepare_present(Object commands, const Texture& source, unsigned source_width, unsigned source_height,
                                unsigned target_width, unsigned target_height, Format target_format, bool hdr = false);
    void finish_present(Object encoder, const PresentStep& step, const gpu::Rect& viewport,
                        const PostOutput& output = PostOutput{});

    // The passes' programs (post_programs_vk.inc's order).
    enum Program : unsigned {
#define POST(name, pass, library, quality, stage) name,
#include "galaxy/render/vk/post_programs_vk.inc"
#undef POST
        kProgramCount
    };

private:
    struct Target {
        std::shared_ptr<Texture> texture;
        unsigned width = 0;
        unsigned height = 0;
        std::uint64_t used = 0;  // idle_clock() when a pass last asked for it
    };
    // A pipeline: the programs, what it draws into and how.
    struct PipelineKey {
        std::uint8_t vertex = 0, fragment = 0;
        Format color = Format::None;
        Format depth = Format::None;    // the pass's depth and stencil target (None: the pass has none)
        std::uint8_t write_mask = 0;    // MTLColorWriteMask
        std::uint8_t samples = 1;
        std::uint8_t quality = 0;       // the SMAA quality, for the programs that follow it
        friend bool operator==(const PipelineKey&, const PipelineKey&) = default;
    };
    struct PipelineKeyHasher {
        std::size_t operator()(const PipelineKey& key) const noexcept;
    };
    [[nodiscard]] Object pipeline(Program vertex, Program fragment, Format color, Format depth, std::uint8_t write_mask,
                                  unsigned samples = 1u);
    [[nodiscard]] Object function(Program program) const;
    bool build_pipelines();
    void release_pipelines() noexcept;
    bool create_lookup_textures(Object commands, std::vector<std::shared_ptr<Buffer>>& staging);
    bool ensure_target(Target& target, unsigned width, unsigned height, Format format);
    bool ensure_smaa_targets(unsigned width, unsigned height);
    void trim_idle_targets();
    // SMAA's edges and weights over the picture's part (`part_width` x `part_height`) of a `width` x `height` input.
    bool record_aa(Object commands, AaRun pass, Object source, unsigned width, unsigned height, unsigned part_width,
                   unsigned part_height);
    // The picture's part the last prepare_scene_aa worked in, which its finish draws.
    unsigned part_width_ = 0u;
    unsigned part_height_ = 0u;
    // How a draw uses the pass's stencil: not at all, marks it (reference 1), or draws where it is marked.
    enum class Stencil : std::uint8_t { None, Mark, Test, Count };
    void draw(Object encoder, Object pipeline, Stencil stencil, const Object* inputs, unsigned input_count,
              const gpu::Rect& viewport, const PostConstants& constants) const;
    void self_test();
    void fail_self_test(AaRun pass, const char* why);

    // The self-tests in flight: their submission's fence, the readback of both results, what was recorded.
    static constexpr std::uint64_t kSelfTestWaitMs = 5000u;
    struct SelfTest {
        std::uint64_t fence = 0u;
        std::uint64_t since_ms = 0u;
        std::shared_ptr<Buffer> readback;
        std::vector<std::shared_ptr<Buffer>> staging;
        bool recorded[2] = {false, false};
        bool pending = false;
    } self_test_;

    PostProcessSettings settings_{};
    PostProcessStatus status_{};
    bool ready_ = false;
    bool built_ = false;  // build made every pass: finish_build tests them
    Format scene_format_ = Format::Rgb10a2;
    Format depth_format_ = Format::Depth32fStencil8;
    // The functions of every program (those that follow the SMAA quality: one per quality).
    std::array<std::array<Object, 4>, kProgramCount> functions_{};  // id<MTLFunction> by program and quality
    std::unordered_map<PipelineKey, Object, PipelineKeyHasher> pipelines_;
    std::array<Object, static_cast<std::size_t>(Stencil::Count)> stencil_states_{};  // id<MTLDepthStencilState>
    Object samplers_[2]{};  // id<MTLSamplerState>: linear, point
    std::shared_ptr<Texture> area_texture_;
    std::shared_ptr<Texture> search_texture_;
    Target edges_;
    Target weights_;
    Target stencil_;  // shared by edges and weights
    Target antialiased_;
    Target scaled_;
    Target internal_;  // FSR 1's picture where the internal resolution is not the output's (prepare_finish)
    // The scene's image traded out (prepare_scene_aa with a trade): the passes' source, the next trade's spare.
    std::shared_ptr<Texture> traded_;
    std::uint64_t traded_used_ = 0;  // idle_clock() at the last trade
    bool scene_traded_ = false;  // this frame's passes read traded_
    // MetalFX's spatial scaler (settings upscaler kMetalFx) and the picture it writes; the sizes it could not be made
    // for are not tried again each frame.
    std::unique_ptr<SpatialScaler> spatial_;
    Target spatial_output_;
    unsigned spatial_refused_[4]{};
    // `source` enlarged by MetalFX into spatial_output_; false when the device or the sizes do not allow it.
    bool record_spatial(Object commands, const Texture& source, unsigned source_width, unsigned source_height,
                        unsigned target_width, unsigned target_height);
    std::uint64_t smaa_used_ = 0;  // idle_clock() when SMAA's three targets were last asked for

public:
    // svc.display: the pictures one output's frames keep, traded with these for the length of its picture
    // (renderer_mtl_display.mm), so that neither output makes the other's again.
    struct Targets {
        Targets() noexcept;
        ~Targets();
        Targets(const Targets&) = delete;
        Targets& operator=(const Targets&) = delete;
        Target edges, weights, stencil, antialiased, scaled, internal, spatial_output;
        std::shared_ptr<Texture> traded;
        std::unique_ptr<SpatialScaler> spatial;
        std::uint64_t traded_used = 0, smaa_used = 0;
        unsigned spatial_refused[4]{};
        unsigned part_width = 0, part_height = 0;
        bool scene_traded = false;
    };
    void swap_targets(Targets& other) noexcept;
};

}  // namespace galaxy::render::mtl
