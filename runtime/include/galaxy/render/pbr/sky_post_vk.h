// SPDX-License-Identifier: GPL-3.0-only
// Walks a frame's list (sky_post_gpu.h) on Vulkan, as sky_post_d3d12.h does on Direct3D 12: makes its images, its pipelines
// and its views, puts each image in the use the list says, and calls back for what only the renderer can do. It records into
// the caller's command buffer and asks the caller for memory and for the frame's descriptor sets.
//
// What it needs of the device is Vulkan 1.1's (the viewport of negative height), shaderStorageImageExtendedFormats (r8, rg8,
// r16, rg32f and r11f_g11f_b10f images written), shaderStorageImageWriteWithoutFormat (the display's image), depthClamp (a
// caster nearer the sun than its map) and what the tracer's tables need of set 1 (runtimeDescriptorArray and
// shaderSampledImageArrayNonUniformIndexing). It uses no extension, no dynamic rendering and no synchronization2.
#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <volk.h>

#include "galaxy/render/pbr/sky_post_gpu.h"

namespace galaxy::pbr {

// What the renderer gives and does.
class VkHost {
public:
    virtual ~VkHost() = default;

    // A set of this layout, good for this frame.
    virtual VkDescriptorSet set(VkDescriptorSetLayout layout) = 0;
    // Memory the CPU writes and the GPU reads this frame, in a buffer for uniforms, storage and copies; `cpu` null: there is
    // none.
    struct Room {
        std::byte* cpu = nullptr;
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceSize offset = 0;
    };
    virtual Room upload(std::size_t bytes, std::size_t align) = 0;
    // An image or a buffer in the device's own memory, `memory` what the renderer knows that by.
    virtual bool make(const VkImageCreateInfo& info, const char* name, VkImage& image, void*& memory) = 0;
    virtual bool make(const VkBufferCreateInfo& info, const char* name, VkBuffer& buffer, void*& memory) = 0;
    // Destroys these once the GPU is past every frame so far, the memory last.
    struct Gone {
        std::vector<VkFramebuffer> framebuffers;
        std::vector<VkImageView> views;
        VkImage image = VK_NULL_HANDLE;
        VkBuffer buffer = VK_NULL_HANDLE;
        void* memory = nullptr;
    };
    virtual void release(Gone gone) = 0;

    // One of its images (GpuImage::Depth to Output), ready for a compute program in the layout it names: read, or written
    // for Output.
    struct Image {
        VkImageView view = VK_NULL_HANDLE;
        VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    };
    virtual Image image(GpuImage image) = 0;
    // The scene by the tracer's registers (rt_bindings.hlsli).
    struct Scene {
        VkDescriptorBufferInfo frame{};                  // b0
        VkDescriptorBufferInfo items{};                  // t1
        std::array<VkDescriptorBufferInfo, 9> meshes{};  // t21 to t29; one without a buffer is not read
        VkDescriptorSet textures = VK_NULL_HANDLE;       // set 1
    };
    virtual Scene scene() = 0;
    // What throws a shadow, all of the scene about the eye and beyond the picture's edges too: no map is drawn of what is
    // not here. An item without a mesh is not a caster. As `scene`, good from the renderer's first step on.
    virtual std::span<const GpuCaster> casters() = 0;
    virtual void mark(VkCommandBuffer, GpuPart, bool) {}
};

// A program's SPIR-V by its file and its entry; empty: this build has none.
using ShaderWords = std::function<std::span<const std::byte>(std::string_view file, std::string_view entry)>;

class SkyPostVk {
public:
    // Every program's pipeline. `textures`: the layout of the scene's set 1, for compute and fragment programs. False, with why: the device refused something.
    bool start(VkDevice device, const ShaderWords& shaders, VkDescriptorSetLayout textures, VkPipelineCache cache, std::string& why);
    // The GPU is past every frame when this is called.
    void stop(VkHost& host);
    void forget(VkHost& host);       // as SkyPostD3D12::forget
    bool started() const { return device_ != VK_NULL_HANDLE; }

    // A frame's list, in stretches, for the renderer draws its glass between some of these passes and its interface between
    // others. `begin` makes the list's images; `plan` then stays as it is until the frame's last stretch. `next` records on
    // to the renderer's next step and gives it in `step`, its images in the use the step has for them: the renderer records
    // that step and calls `next` again. A null step: the list is done. False, with why: the device has no memory for an
    // image or the host none for an upload. What was recorded of the frame is then thrown away, and the next list comes
    // after SkyPostGpu::forget and forget here.
    bool begin(const GpuPlan& plan, VkHost& host, std::string& why);
    bool next(VkCommandBuffer commands, VkHost& host, const GpuPass*& step, std::string& why);

    // An image of the list's, for the renderer's own steps; null: it is not made.
    VkImage image(GpuImage image) const;
    VkImageView view(GpuImage image);

private:
    struct Program {
        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;
    };
    struct Made {
        GpuTarget target{};
        VkImage image = VK_NULL_HANDLE;
        VkBuffer buffer = VK_NULL_HANDLE;
        void* memory = nullptr;
        std::map<std::pair<std::uint32_t, std::uint32_t>, VkImageView> views;  // by the first level and how many
        std::vector<VkImageView> slices;                                       // a map's, each with its framebuffer
        std::vector<VkFramebuffer> framebuffers;
    };
    bool make(const GpuTarget& target, VkHost& host, Made& out);
    void drop(Made& made, VkHost& host);
    VkImageView view_of(Made& made, std::uint32_t level, std::uint32_t levels, bool write);
    void change(VkCommandBuffer commands, const GpuPass& pass);
    bool fill(VkCommandBuffer commands, const GpuFill& fill, VkHost& host);
    bool compute(VkCommandBuffer commands, const GpuPass& pass, VkHost& host, std::string& why);
    bool start_casters(const ShaderWords& shaders, VkDescriptorSetLayout textures, VkPipelineCache cache, std::string& why);
    bool shadows(VkCommandBuffer commands, const float4 (&clip)[4], GpuFormat format, VkHost& host);

    VkDevice device_ = VK_NULL_HANDLE;
    VkSampler samplers_[3] = {};                             // by GpuSampler
    VkRenderPass maps_[2] = {};                              // of 32 bits, of 16
    Program casts_;                                          // the casters' layouts
    VkPipeline casters_[2][2] = {};                          // of 16 bits; with holes
    VkDescriptorSet cast_[2] = {};                           // this frame's, once a map is drawn
    std::map<std::pair<std::string, std::string>, Program> programs_;
    std::map<GpuImage, Made> made_;
    const GpuPlan* plan_ = nullptr;                          // the frame's, and how far it is recorded
    std::size_t at_ = 0;
    VkHost::Room constants_{};
};

}  // namespace galaxy::pbr
