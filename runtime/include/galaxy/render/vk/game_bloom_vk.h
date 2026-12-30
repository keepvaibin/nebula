// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The game's bloom on Vulkan: the operator of game_bloom.h (game_bloom.hlsl, compiled on the device on a worker
// thread) over the RGBA8 scene target. Until it is ready the game draws its own chains (NEBULA_OPTION_BLOOM 0).
#pragma once

#include "galaxy/render/vk/vk_context.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include <vulkan/vulkan_core.h>

namespace galaxy::render::vk {

class GameBloomVk {
public:
    // The renderer's descriptor sets for one pass.
    using SetAllocator = std::function<VkDescriptorSet(VkDescriptorSetLayout)>;

    GameBloomVk() = default;
    GameBloomVk(const GameBloomVk&) = delete;
    GameBloomVk& operator=(const GameBloomVk&) = delete;
    ~GameBloomVk() { shutdown(); }

    // A scene target pass the composite draws in, and log2 of its samples.
    struct ScenePass {
        VkRenderPass pass = VK_NULL_HANDLE;
        unsigned samples_log2 = 0;
    };
    // Makes the compute pipelines, and the composite's for each of `scene_passes` (every scene target pass the renderer
    // can open), so none is made in the middle of play (P-052): at the start, on a worker; device objects only. True
    // when ready; false leaves the game drawing its own bloom.
    bool initialize(std::vector<ScenePass> scene_passes);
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
        Texture* color = nullptr;   // the scene target's single-sample colour (COLOR_ATTACHMENT_OPTIMAL, no render pass open)
        unsigned frame_width = 0;   // the frame in scene target pixels (the part of it drawn in)
        unsigned frame_height = 0;
        unsigned extent_width = 0;  // the scene target's size (0: the frame's)
        unsigned extent_height = 0;
        unsigned lowest_sixteenths = 16u;  // the smallest dynamic resolution step the frame may take (16: none)
        float scale = 1.0f;
        bool unclamped = false;  // HDR output keeps light past white: the bloom from the real brightness
        bool traced = false;     // the tracer drew the frame: its glow is light (bloom::light_glow)
        [[nodiscard]] unsigned whole_width() const noexcept { return extent_width != 0u ? extent_width : frame_width; }
        [[nodiscard]] unsigned whole_height() const noexcept { return extent_height != 0u ? extent_height : frame_height; }
    };
    // BloomEffect::preDraw, BloomEffectSimple::draw with the game's own chain: the scene before the bloom works over it.
    bool keep(VkCommandBuffer commands, const Inputs& in);
    // Keeping without a copy: the scene target continues on the image this returns (the hand-over makes one when it
    // does not fit), and its picture is the kept scene. The composite writes the kept scene's alpha with its colour.
    [[nodiscard]] std::shared_ptr<Texture> take_kept_image();
    void keep_picture(std::shared_ptr<Texture> picture);
    [[nodiscard]] bool kept_by_trade(const Inputs& in) const;
    [[nodiscard]] std::shared_ptr<Texture> take_kept_back();
    void set_aside(std::shared_ptr<Texture> picture);
    // R8.6: normal bloom when kept_by_trade swaps the untouched kept scene back before prepare() and hands in the
    // dedicated glow target (`give_glow`); simple bloom reads `in.color` in place without copying or swapping.
    void give_glow(std::shared_ptr<Texture> glow);
    // The chain before its composite, recorded with no render pass open; false when there is nothing to draw.
    bool prepare(VkCommandBuffer commands, const Inputs& in, const Params& params, const SetAllocator& allocate);
    // The composite prepare() set up, in the open scene target pass `pass` of 2^samples_log2 samples (additive for R8.6
    // when the untouched scene stayed in place; overwrite only on MSAA normal fallback).
    void finish(VkCommandBuffer commands, VkRenderPass pass, unsigned samples_log2, const SetAllocator& allocate);
    // A picture of the scene target's own format drawn back over the frame, each pixel's channels as they were (the
    // composite's kind 0, which loads the pixel): a capture that took the scene target's image continues the scene from
    // it. prepare_draw_back with no render pass open (it may make the composite and the unused slot's image); false: the
    // capture copies instead. draw_back in the open scene target pass `pass`, `picture` shader-readable.
    [[nodiscard]] bool prepare_draw_back(VkCommandBuffer commands, VkRenderPass pass, unsigned samples_log2);
    void draw_back(VkCommandBuffer commands, VkRenderPass pass, unsigned samples_log2, const SetAllocator& allocate,
                   const Texture& picture, unsigned width, unsigned height);
    // Once a frame, outside a submission being recorded: hands back the images no pass has asked for in kIdleSteps game steps (the
    // bloom switched off, a scene without one, the other bloom's kind); prepare() makes them again. The images go
    // through the context's deferred destruction, behind the fence of any submission naming them.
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


public:
    // The images and what is pending of one picture: an output of svc.display keeps its own (swap_targets puts `other`'s
    // in place and hands back these).
    struct Targets {
        bool kept = false, glow_given = false, pending = false, pending_additive = false;
        Constants composite_constants{};
        std::array<const Texture*, 3> composite_inputs{};
        unsigned composite_width = 0, composite_height = 0;
        std::shared_ptr<Texture> keep, glow, lit, work, box_tmp, mask, level1, level2_in, level2;
        std::array<std::shared_ptr<Texture>, 3> blur_h, blur2_h;
        std::uint64_t keep_used = 0, lit_used = 0, glow_used = 0, work_used = 0, normal_used = 0;
    };
    void swap_targets(Targets& other) noexcept;

private:
    bool build();
    void destroy() noexcept;
    [[nodiscard]] VkShaderModule module(Program program) const;
    [[nodiscard]] VkPipeline composite_pipeline(VkRenderPass pass, unsigned samples_log2, bool additive);
    bool ensure(std::shared_ptr<Texture>& target, unsigned width, unsigned height, VkFormat format, bool work,
                const char* name);
    // The unused slots' image, in GENERAL as their descriptors name it (no render pass open).
    bool ensure_unused_slot(VkCommandBuffer commands);
    // The scene target colour's frame into `target` (its format), left shader-readable.
    bool copy_frame(VkCommandBuffer commands, const Inputs& in, std::shared_ptr<Texture>& target, const char* name);
    // Set 0 for a pass: t0-t2 and u0-u2 (null: the unused slot's image); `first_layout` the first's when given.
    [[nodiscard]] VkDescriptorSet set_of(const SetAllocator& allocate, std::array<const Texture*, 3> sampled,
                                         std::array<const Texture*, 3> storage,
                                         VkImageLayout first_layout = VK_IMAGE_LAYOUT_UNDEFINED) const;
    void dispatch(VkCommandBuffer commands, Program program, const Constants& c, VkDescriptorSet set, unsigned width,
                  unsigned height) const;

    bool ready_ = false;
    bool kept_ = false;
    bool glow_given_ = false;  // give_glow ran since the last normal prepare

    VkDescriptorSetLayout image_layout_ = VK_NULL_HANDLE;    // set 0: t0-t2 sampled, u0-u2 storage
    VkDescriptorSetLayout sampler_layout_ = VK_NULL_HANDLE;  // set 1: s0 linear clamp (immutable)
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorPool sampler_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet sampler_set_ = VK_NULL_HANDLE;
    std::array<VkPipeline, 3> compute_{};  // down, box, blur
    // The composite per scene target pass (the renderer's passes live as long as it does).
    struct Composite {
        VkRenderPass pass = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;      // overwrite (draw_back / MSAA fallback)
        VkPipeline add_pipeline = VK_NULL_HANDLE;  // R8.6 additive (ONE + ONE, RGB mask)
    };
    std::vector<ScenePass> scene_passes_;  // initialize's: made with the compute passes
    std::vector<Composite> composites_;

    // The pending composite (prepare to finish).
    bool pending_ = false;
    bool pending_additive_ = false;
    Constants composite_constants_{};
    const Texture* composite_inputs_[3]{};
    unsigned composite_width_ = 0;
    unsigned composite_height_ = 0;

    std::shared_ptr<Texture> dummy_;  // unused slots (a 1 x 1 work image)
    std::shared_ptr<Texture> keep_;   // the kept scene (MSAA fallback) or idle glow image
    std::shared_ptr<Texture> glow_;   // the dedicated glow models target (handed back after keep_ traded back)
    std::shared_ptr<Texture> lit_;    // the scene a traced frame's glow is added to (its composite reads what it writes over)
    std::shared_ptr<Texture> work_, box_tmp_, mask_, level1_, level2_in_, level2_;
    std::array<std::shared_ptr<Texture>, 3> blur_h_;
    std::array<std::shared_ptr<Texture>, 3> blur2_h_;

    // idle_clock() at the last use of each group: the kept/glow image, the level 1 images, the normal bloom's level 2.
    std::uint64_t keep_used_ = 0, lit_used_ = 0;
    std::uint64_t glow_used_ = 0;
    std::uint64_t work_used_ = 0;
    std::uint64_t normal_used_ = 0;
};

}  // namespace galaxy::render::vk
