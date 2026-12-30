// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The game's bloom on Metal: the operator of game_bloom.h (game_bloom.hlsl, turned to MSL and compiled into the app's
// utility.metallib at build) over the scene target. When it is not ready the game draws its own chains
// (NEBULA_OPTION_BLOOM 0). As vk/game_bloom_vk.h for Vulkan.
//
// Plain C++ (mtl_context.h): Metal's objects are mtl::Object.
#pragma once

#include "galaxy/render/mtl/mtl_context.h"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace galaxy::render::mtl {

class GameBloom {
public:
    GameBloom() = default;
    GameBloom(const GameBloom&) = delete;
    GameBloom& operator=(const GameBloom&) = delete;
    ~GameBloom() { shutdown(); }

    // Makes the passes: the compute pipelines and the composite for each scene pass in `passes` (another pass's at its
    // first use). Run at the renderer's start on a worker of its own, joined before the first frame. True when ready.
    // `depth_format`: the scene pass's depth and stencil target.
    bool initialize(Format depth_format, std::span<const ScenePassFormat> passes);
    void shutdown() noexcept;
    [[nodiscard]] bool ready() const noexcept { return ready_; }

    // As game_bloom.h's: Restore draws the kept scene alone (the game's own chain, the NATIVE setting).
    enum class Kind : std::uint8_t { Restore = 0, Normal = 1, Simple = 2 };
    struct Params {
        Kind kind = Kind::Normal;
        float threshold = 128.0f;
        unsigned channel = 0;
        float tap1 = 42.0f / 255.0f;
        float tap2 = 21.0f / 255.0f;
        float intensity = 1.0f;
        float ring_x = 1.0f;
        float ring_y = 1.0f;
        float strength = 1.0f;
    };
    struct Inputs {
        Texture* color = nullptr;  // the scene target's single-sample colour (no pass open)
        unsigned frame_width = 0;  // the frame in scene target pixels (the part of it drawn in)
        unsigned frame_height = 0;
        unsigned extent_width = 0;  // the scene target's size (0: the frame's)
        unsigned extent_height = 0;
        unsigned lowest_sixteenths = 16u;  // the smallest dynamic resolution step the frame may take (16: none)
        float scale = 1.0f;
        bool traced = false;  // the tracer drew the frame: its glow is light (game_bloom_shape.h light_glow)
        [[nodiscard]] unsigned whole_width() const noexcept { return extent_width != 0u ? extent_width : frame_width; }
        [[nodiscard]] unsigned whole_height() const noexcept { return extent_height != 0u ? extent_height : frame_height; }
    };
    // BloomEffect::preDraw, BloomEffectSimple::draw with the game's own chain: the scene before the bloom works over
    // it. `commands`: an id<MTLCommandBuffer> with no encoder open.
    bool keep(Object commands, const Inputs& in);
    // Keeping without a copy: the scene target continues on the texture this returns (the hand-over makes one when it
    // does not fit), and its picture is the kept scene. The composite writes the kept scene's alpha with its colour.
    [[nodiscard]] std::shared_ptr<Texture> take_kept_image();
    void keep_picture(std::shared_ptr<Texture> picture);
    [[nodiscard]] bool kept_by_trade(const Inputs& in) const;
    [[nodiscard]] std::shared_ptr<Texture> take_kept_back();
    void set_aside(std::shared_ptr<Texture> picture);
    void give_glow(std::shared_ptr<Texture> glow);
    // The chain before its composite, recorded with no encoder open; false when there is nothing to draw.
    bool prepare(Object commands, const Inputs& in, const Params& params);
    // The composite prepare() set up, in the open scene pass `encoder` (an id<MTLRenderCommandEncoder>) whose colour is
    // `color_format` over `samples` samples a pixel.
    void finish(Object encoder, Format color_format, unsigned samples);
    // A picture of the scene target's own format drawn back over the frame, each pixel's channels as they were (the
    // composite's kind 0, which loads the pixel): a capture that took the scene target's texture continues the scene
    // from it. prepare_draw_back with no encoder open (it may make the composite); false: the capture copies instead.
    // draw_back in the open scene pass `encoder`.
    [[nodiscard]] bool prepare_draw_back(Format color_format, unsigned samples);
    void draw_back(Object encoder, Format color_format, unsigned samples, const Texture& picture, unsigned width,
                   unsigned height);
    // Once a frame: hands back the textures no pass has asked for in kIdleSteps game steps (idle_clock.h); prepare() makes them again.
    void trim_idle();

private:
    // game_bloom.hlsl's BloomConstants (pushed).
    struct Constants {
        std::uint32_t size[4];
        float sigma[4];
        float params[4];
        float uv[4];
    };
    enum Program : unsigned { kDown, kBox, kBlur, kCompositeVs, kCompositePs, kCompositeAddPs, kProgramCount };
    bool build();
    void destroy() noexcept;
    [[nodiscard]] Object composite_pipeline(Format color_format, unsigned samples, bool additive = false);
    bool ensure(std::shared_ptr<Texture>& target, unsigned width, unsigned height, Format format, bool work, const char* name);
    // The scene target colour's frame into `target` (its format).
    bool copy_frame(Object commands, const Inputs& in, std::shared_ptr<Texture>& target, const char* name);
    // One compute pass: t0-t2 read, u0-u2 written (null: the unused slot's texture).
    void dispatch(Object compute_encoder, Program program, const Constants& c, std::array<const Texture*, 3> sampled,
                  std::array<const Texture*, 3> storage, unsigned width, unsigned height) const;

    bool ready_ = false;
    bool kept_ = false;
    bool glow_given_ = false;  // give_glow ran since the last normal prepare
    Format depth_format_ = Format::Depth32fStencil8;
    std::array<Object, kProgramCount> functions_{};  // id<MTLFunction>, by kShaders' order
    Object sampler_ = nullptr;             // id<MTLSamplerState>: linear clamp
    Object no_depth_ = nullptr;            // id<MTLDepthStencilState>: the composite's
    std::array<Object, 3> compute_{};      // id<MTLComputePipelineState>: down, box, blur
    // The composite per scene pass: by the colour's format (the scene's, the wide scene's), sample count, and mode.
    struct Composite {
        Format color = Format::None;
        unsigned samples = 0;
        bool additive = false;
        Object pipeline = nullptr;  // id<MTLRenderPipelineState>; null with failed set: made once and not made again
        bool failed = false;
    };
    // One entry per key asked for, never evicted: the keys are the scene's formats and sample counts and the two modes, a
    // few dozen at most, and a pipeline a frame in flight uses is never let go of.
    std::vector<Composite> composites_;
    // The pending composite (prepare to finish).
    bool pending_ = false;
    bool pending_additive_ = false;
    Constants composite_constants_{};
    const Texture* composite_inputs_[3]{};
    unsigned composite_width_ = 0;
    unsigned composite_height_ = 0;
    std::shared_ptr<Texture> dummy_;      // unused slots that are read (a 1 x 1 work texture)
    std::shared_ptr<Texture> dummy_out_;  // unused slots that are written
    std::shared_ptr<Texture> keep_;    // the scene (MSAA fallback) or reusable glow texture
    std::shared_ptr<Texture> glow_;    // dedicated glow target (handed back after keep_ traded back)
    std::shared_ptr<Texture> lit_;    // the scene a traced frame's glow is added to (its composite reads what it writes over)
    std::shared_ptr<Texture> work_, box_tmp_, mask_, level1_, level2_in_, level2_;
    std::array<std::shared_ptr<Texture>, 3> blur_h_;
    std::array<std::shared_ptr<Texture>, 3> blur2_h_;
    // idle_clock() at the last use of each group.
    std::uint64_t keep_used_ = 0, lit_used_ = 0;
    std::uint64_t glow_used_ = 0;
    std::uint64_t work_used_ = 0;
    std::uint64_t normal_used_ = 0;

public:
    // svc.display: the pictures one output's frames keep, and what waits between its passes (renderer_mtl_display.mm).
    struct Targets {
        std::shared_ptr<Texture> keep, glow, lit, work, box_tmp, mask, level1, level2_in, level2;
        std::array<std::shared_ptr<Texture>, 3> blur_h, blur2_h;
        std::uint64_t keep_used = 0, lit_used = 0, glow_used = 0, work_used = 0, normal_used = 0;
        Constants composite_constants{};
        const Texture* composite_inputs[3]{};
        unsigned composite_width = 0, composite_height = 0;
        bool kept = false, glow_given = false, pending = false, pending_additive = false;
    };
    void swap_targets(Targets& other) noexcept {
        std::swap(keep_, other.keep);
        std::swap(glow_, other.glow);
        std::swap(lit_, other.lit);
        std::swap(work_, other.work);
        std::swap(box_tmp_, other.box_tmp);
        std::swap(mask_, other.mask);
        std::swap(level1_, other.level1);
        std::swap(level2_in_, other.level2_in);
        std::swap(level2_, other.level2);
        std::swap(blur_h_, other.blur_h);
        std::swap(blur2_h_, other.blur2_h);
        std::swap(keep_used_, other.keep_used);
        std::swap(lit_used_, other.lit_used);
        std::swap(glow_used_, other.glow_used);
        std::swap(work_used_, other.work_used);
        std::swap(normal_used_, other.normal_used);
        std::swap(composite_constants_, other.composite_constants);
        std::swap(composite_inputs_, other.composite_inputs);
        std::swap(composite_width_, other.composite_width);
        std::swap(composite_height_, other.composite_height);
        std::swap(kept_, other.kept);
        std::swap(glow_given_, other.glow_given);
        std::swap(pending_, other.pending);
        std::swap(pending_additive_, other.pending_additive);
    }
};

}  // namespace galaxy::render::mtl
