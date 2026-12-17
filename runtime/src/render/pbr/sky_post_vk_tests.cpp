// SPDX-License-Identifier: GPL-3.0-only
// The GPU's list walked on Vulkan with the game's own programs, with no window: the picture of a small scene against what
// looks from the same pixels say of it (gpu_scene.h). On a device in software where there is one, else on the integrated
// graphics, else on the graphics card; a computer with none of them runs nothing. The validation layer is on where the
// loader finds it (VK_ADD_LAYER_PATH).
#if !defined(GALAXY_PBR_SEAT)  // the renderer's library holds it
#define VOLK_IMPLEMENTATION
#endif
#include <volk.h>

#include "gpu_scene.h"
#include "pbr_tests.h"

#include "galaxy/render/pbr/pbr_shaders.h"
#include "galaxy/render/pbr/sky_post_vk.h"
#if defined(GALAXY_PBR_SEAT)
#include "galaxy/render/gpu_upload_ring.h"
#include "galaxy/render/pbr/sky_post_seat_vk.h"
#include "galaxy/render/vk/vk_context.h"
#endif

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string_view>

using namespace galaxy::pbr;
using namespace pbr_tests;

namespace {

void must(VkResult r, const char* what) {
    if (r != VK_SUCCESS) {
        std::printf("FAILED: %s (%d)\n", what, static_cast<int>(r));
        std::exit(1);
    }
}

#if defined(GALAXY_PBR_SEAT)
using galaxy::render::vk::Context;

// The walker through the renderer's own ring, allocator and deferred releases (sky_post_seat_vk.h), as the game has it. The
// device is the one the renderer's context makes.
class Walker {
public:
    bool start(VkDevice, const ShaderWords& shaders, VkDescriptorSetLayout textures, VkPipelineCache cache, std::string& why) {
        uploads_.initialize(Context::get().device(), "sky and post test", std::size_t{64} << 10, kFrames, 0, true);
        seat_.emplace(SkyPostSeatVk::Renderer{[this](VkDescriptorSetLayout layout) { return host_->set(layout); }, &uploads_});
        return seat_->start(shaders, textures, cache, why);
    }
    // `room`: the buffer the scene's tables lie in, by its address.
    void tables(VkBuffer room, std::uint64_t address) { room_ = room, address_ = address; }
    bool begin(const GpuPlan& plan, VkHost& host, std::string& why) {
        host_ = &host;
        uploads_.begin_frame(++frame_ % kFrames);
        const VkHost::Scene from = host.scene();
        const auto at = [&](const VkDescriptorBufferInfo& b) { return b.buffer == room_ ? galaxy::render::rt::BufferView{address_ + b.offset, b.range} : galaxy::render::rt::BufferView{}; };
        scene_ = {};
        scene_.tables.constants = at(from.frame);
        scene_.tables.buffers[0] = at(from.items);
        for (std::size_t n = 0; n < from.meshes.size(); ++n) {
            scene_.tables.mesh[n] = at(from.meshes[n]);
        }
        scene_.casters = host.casters();
        for (const GpuImage i : {GpuImage::Depth, GpuImage::Visibility, GpuImage::Motion, GpuImage::Interface, GpuImage::Upscaled, GpuImage::Output}) {
            const VkHost::Image theirs = host.image(i);
            scene_.image(i) = {theirs.view, static_cast<std::uint32_t>(theirs.layout)};
        }
        return seat_->begin(plan, scene_, from.textures, why);
    }
    bool next(VkCommandBuffer commands, VkHost&, const GpuPass*& step, std::string& why) { return seat_->next(commands, step, why); }
    VkImage image(GpuImage image) const { return seat_->made(image); }
    void forget(VkHost& host) { host_ = &host, seat_->forget(); }
    void stop(VkHost&) { seat_->stop(), uploads_.reset(); }

private:
    static constexpr unsigned kFrames = 2;
    VkHost* host_ = nullptr;
    unsigned frame_ = 0;
    VkBuffer room_ = VK_NULL_HANDLE;
    std::uint64_t address_ = 0;
    galaxy::render::UploadRing uploads_;
    std::optional<SkyPostSeatVk> seat_;
    SkyPostScene scene_;
};
#else
using Walker = SkyPostVk;
#endif

class TestHost final : public VkHost {
public:
    // False: there is no Vulkan device that has what the passes need.
    bool start([[maybe_unused]] std::string_view wanted) {
#if defined(GALAXY_PBR_SEAT)
        Context& context = Context::get();
        if (!context.initialize("", true, {})) {
            return false;
        }
        instance_ = context.instance(), device_ = context.device(), queue_ = context.queue(), family_ = context.queue_family();
        checks_ = vkCreateDebugUtilsMessengerEXT != nullptr;
        listen();
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(context.physical_device(), &p);
        vkGetPhysicalDeviceMemoryProperties(context.physical_device(), &memory_);
        name_ = p.deviceName;
#else
        if (volkInitialize() != VK_SUCCESS) {
            return false;
        }
        std::uint32_t count = 0;
        vkEnumerateInstanceLayerProperties(&count, nullptr);
        std::vector<VkLayerProperties> layers(count);
        vkEnumerateInstanceLayerProperties(&count, layers.data());
        const char* const layer = "VK_LAYER_KHRONOS_validation";
        checks_ = std::any_of(layers.begin(), layers.end(), [&](const VkLayerProperties& l) { return std::string_view(l.layerName) == layer; });
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.apiVersion = VK_API_VERSION_1_2;
        const char* const utils = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
        VkInstanceCreateInfo ii{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ii.pApplicationInfo = &app;
        ii.enabledLayerCount = ii.enabledExtensionCount = checks_ ? 1u : 0u;
        ii.ppEnabledLayerNames = &layer;
        ii.ppEnabledExtensionNames = &utils;
        if (vkCreateInstance(&ii, nullptr, &instance_) != VK_SUCCESS) {
            return false;
        }
        volkLoadInstance(instance_);
        listen();
        if (!choose(wanted)) {
            return false;
        }
        vkGetDeviceQueue(device_, family_, 0, &queue_);
#endif
        return made();
    }
    void listen() {
        if (checks_) {
            VkDebugUtilsMessengerCreateInfoEXT m{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
            m.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
            m.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
            m.pfnUserCallback = [](VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* d, void* me) -> VkBool32 {
                static_cast<TestHost*>(me)->said_.push_back(d->pMessage);
                return VK_FALSE;
            };
            m.pUserData = this;
            must(vkCreateDebugUtilsMessengerEXT(instance_, &m, nullptr, &messenger_), "the checks' messages");
        }
    }
    bool made() {
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pi.queueFamilyIndex = family_;
        must(vkCreateCommandPool(device_, &pi, nullptr, &pool_), "a command pool");
        VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ca.commandPool = pool_;
        ca.commandBufferCount = 1;
        must(vkAllocateCommandBuffers(device_, &ca, &commands_), "a command buffer");
        const VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        must(vkCreateFence(device_, &fi, nullptr, &fence_), "a fence");
        VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount = kMarks;
        must(vkCreateQueryPool(device_, &qi, nullptr, &queries_), "the times' queries");

        const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 512}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1024}, {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1024},
                                              {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 512}, {VK_DESCRIPTOR_TYPE_SAMPLER, 512}};
        VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        di.maxSets = 256;
        di.poolSizeCount = static_cast<std::uint32_t>(std::size(sizes));
        di.pPoolSizes = sizes;
        must(vkCreateDescriptorPool(device_, &di, nullptr, &sets_), "a descriptor pool");
        // The scene's textures: one, which the cut-out box names.
        const VkDescriptorSetLayoutBinding slot{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 16, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        const VkDescriptorBindingFlags partly = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
        VkDescriptorSetLayoutBindingFlagsCreateInfo bf{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
        bf.bindingCount = 1;
        bf.pBindingFlags = &partly;
        VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, &bf};
        li.bindingCount = 1;
        li.pBindings = &slot;
        must(vkCreateDescriptorSetLayout(device_, &li, nullptr, &textures_), "the textures' layout");

        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size = kRoom;
        bi.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
#if defined(GALAXY_PBR_SEAT)
        tables_memory_ = Context::get().create_buffer(bi.size, bi.usage, "scene tables");
        room_.buffer = tables_memory_->buffer, room_.at = tables_memory_->mapped;
        walker_.tables(tables_memory_->buffer, tables_memory_->address);
#else
        room_ = mapped(bi, false);
#endif

        own(GpuImage::Depth, VK_FORMAT_R32_SFLOAT);
        own(GpuImage::Visibility, VK_FORMAT_R32G32_UINT);
        own(GpuImage::Motion, VK_FORMAT_R32G32_SFLOAT);
        own(GpuImage::Interface, VK_FORMAT_R8G8B8A8_UNORM);
        own(GpuImage::Upscaled, VK_FORMAT_R16G16B16A16_SFLOAT);
        own(GpuImage::Output, VK_FORMAT_R8G8B8A8_UNORM);
        own(GpuImage::None, VK_FORMAT_R8G8B8A8_UNORM);   // the scene's texture
        new_.clear();

        std::string why;
        if (!walker_.start(device_, pbr_shader_spirv, textures_, VK_NULL_HANDLE, why)) {
            std::printf("FAILED: the passes do not start: %s\n", why.c_str());
            std::exit(1);
        }
        for (const std::string& s : said_) {
            std::printf("  %s\n", s.c_str());
        }
        expect(said_.empty(), "the passes' pipelines start with nothing said");
        said_.clear();
        return true;
    }

    Shown walk(const GpuPlan& p, const GpuScene& s, const GpuScene::Picture& pic, const EnhancedView& v) {
        Shown out;
        plan_ = &p, picture_ = &pic;
        used_ = 0, marks_ = 0;
        must(vkResetDescriptorPool(device_, sets_, 0), "the frame's sets");
        must(vkResetCommandPool(device_, pool_, 0), "the frame's commands");
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        must(vkBeginCommandBuffer(commands_, &bi), "a command buffer");
        vkCmdResetQueryPool(commands_, queries_, 0, kMarks);
        if (timed) {
            keep_awake();
        }
        if (fresh_) {
            for (auto& [image, mine] : images_) {
                move(mine.image, VK_IMAGE_LAYOUT_UNDEFINED, ready(image));
            }
            fresh_ = false;
        }
        casters_ = s.casters(v);
        const auto frame = s.frame_words(), items = s.items(), meshes = s.meshes(v);
        tables_.frame = put(frame.data(), frame.size());
        tables_.items = put(items.data(), items.size());
        tables_.meshes = {};
        tables_.meshes[0] = tables_.meshes[8] = put(meshes.data(), meshes.size());  // the first arena and the matrices; no other is
        tables_.textures = set(textures_);
        if (s.cut_out) {
            fill(GpuImage::None, s.art().data(), 4);
        }
        const VkDescriptorImageInfo art{VK_NULL_HANDLE, images_[GpuImage::None].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const VkWriteDescriptorSet named{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, tables_.textures, 0, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &art, nullptr, nullptr};
        vkUpdateDescriptorSets(device_, 1, &named, 0, nullptr);

        std::string why;
        bool walked = walker_.begin(p, *this, why);
        stain();
        const GpuPass* now = nullptr;
        while (walked && (walked = walker_.next(commands_, *this, now, why)) && now != nullptr) {
            step(*now);
        }
        expect(walked, "the list is walked: " + why);
        const Back shown = quiet ? Back{} : read_back(images_[GpuImage::Output].image, VK_IMAGE_LAYOUT_GENERAL, GpuScene::width, GpuScene::height, 4);
        const VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(commands_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0, nullptr);
        must(vkEndCommandBuffer(commands_), "the list is sound");
#if defined(GALAXY_PBR_SEAT)
        Context& context = Context::get();
        must(context.wait(context.submit_frame({&commands_, 1})) ? VK_SUCCESS : VK_TIMEOUT, "the list is done");
        context.collect();
#else
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &commands_;
        must(vkQueueSubmit(queue_, 1, &si, fence_), "the list is taken");
        must(vkWaitForFences(device_, 1, &fence_, VK_TRUE, UINT64_MAX), "the list is done");
        must(vkResetFences(device_, 1, &fence_), "a fence");
#endif
        times();
        if (light_.bytes != nullptr) {
            out.light.width = GpuScene::width, out.light.height = GpuScene::height;
            out.light.texels = halves(light_);
        }
        if (about_.bytes != nullptr) {
            out.about = halves(about_);
        }
        if (shown.bytes != nullptr) {
            out.output.resize(shown.count / 4);
            std::memcpy(out.output.data(), shown.bytes, shown.count);
        }
        light_ = about_ = {};
        for (const Gone& g : gone_) {
            destroy(g);
        }
        gone_.clear();
        out.faults = static_cast<std::uint32_t>(said_.size());
        out.fault = said_.empty() ? "" : said_.front();
        said_.clear();
        return out;
    }
    void forget() {
        walker_.forget(*this);
        for (const Gone& g : gone_) {
            destroy(g);
        }
        gone_.clear();
    }
    void stop() {
        walker_.stop(*this);
        forget();
        for (const Gone& g : kept_) {
            destroy(g);
        }
        vkDestroyCommandPool(device_, pool_, nullptr);
        vkDestroyFence(device_, fence_, nullptr);
        vkDestroyQueryPool(device_, queries_, nullptr);
        vkDestroyDescriptorPool(device_, sets_, nullptr);
        vkDestroyDescriptorSetLayout(device_, textures_, nullptr);
#if !defined(GALAXY_PBR_SEAT)
        // The layer names what the passes left behind.
        vkDestroyDevice(device_, nullptr);
#endif
        expect(said_.empty(), "the passes stop with nothing said and nothing left: " + (said_.empty() ? std::string() : said_.front()));
        if (messenger_ != VK_NULL_HANDLE) {
            vkDestroyDebugUtilsMessengerEXT(instance_, messenger_, nullptr);
        }
#if defined(GALAXY_PBR_SEAT)
        tables_memory_.reset();
        Context::get().shutdown();
#else
        vkDestroyInstance(instance_, nullptr);
#endif
    }

    // ---- What the walker asks for.
    VkDescriptorSet set(VkDescriptorSetLayout layout) override {
        VkDescriptorSetAllocateInfo a{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        a.descriptorPool = sets_;
        a.descriptorSetCount = 1;
        a.pSetLayouts = &layout;
        VkDescriptorSet out = VK_NULL_HANDLE;
        vkAllocateDescriptorSets(device_, &a, &out);
        return out;
    }
    Room upload(std::size_t bytes, std::size_t align) override {
        used_ = (used_ + align - 1) / align * align;
        if (used_ + bytes > kRoom) {
            return {};
        }
        const Room r{room_.at + used_, room_.buffer, used_};
        used_ += bytes;
        return r;
    }
    bool make(const VkImageCreateInfo& info, const char*, VkImage& image, void*& memory) override {
        VkMemoryRequirements need;
        if (vkCreateImage(device_, &info, nullptr, &image) != VK_SUCCESS) {
            return false;
        }
        vkGetImageMemoryRequirements(device_, image, &need);
        const VkDeviceMemory m = room_of(need, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        memory = reinterpret_cast<void*>(m);
        new_.push_back({m, need.size, image, info});
        return m != VK_NULL_HANDLE && vkBindImageMemory(device_, image, m, 0) == VK_SUCCESS;
    }
    bool make(const VkBufferCreateInfo& info, const char*, VkBuffer& buffer, void*& memory) override {
        VkMemoryRequirements need;
        if (vkCreateBuffer(device_, &info, nullptr, &buffer) != VK_SUCCESS) {
            return false;
        }
        vkGetBufferMemoryRequirements(device_, buffer, &need);
        const VkDeviceMemory m = room_of(need, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        memory = reinterpret_cast<void*>(m);
        new_.push_back({m, need.size, {}, {}});
        return m != VK_NULL_HANDLE && vkBindBufferMemory(device_, buffer, m, 0) == VK_SUCCESS;
    }
    void release(Gone gone) override { gone_.push_back(std::move(gone)); }
    Image image(GpuImage image) override { return {images_.at(image).view, ready(image)}; }
    Scene scene() override { return tables_; }
    void step(const GpuPass& pass) {
        switch (pass.step) {
            case RendererStep::Visibility:
                if (quiet && filled_) {
                    break;  // the same picture as the frame before's
                }
                fill(GpuImage::Depth, picture_->depth.data(), 4);
                fill(GpuImage::Visibility, picture_->visibility.data(), 8);
                fill(GpuImage::Motion, picture_->motion.data(), 8);
                fill(GpuImage::Interface, picture_->interface_.data(), 4);
                filled_ = true;
                break;
            case RendererStep::Trace: {
                const auto about = std::find_if(plan_->targets.begin(), plan_->targets.end(), [](const GpuTarget& t) { return t.image == GpuImage::SkyPicture; });
                about_ = read_back(walker_.image(GpuImage::SkyPicture), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, about->width, about->height, 8);
                // The tracer's stand-in: one light over the whole picture.
                const VkClearColorValue grey{{4.0f, 4.0f, 4.0f, 1.0f}};
                const VkImageSubresourceRange whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                all_before();
                vkCmdClearColorImage(commands_, walker_.image(GpuImage::Lit), VK_IMAGE_LAYOUT_GENERAL, &grey, 1, &whole);
                all_before();
                break;
            }
            case RendererStep::Upscale: {
                const VkImage from = walker_.image(plan_->light), to = images_[GpuImage::Upscaled].image;
                if (!quiet) {
                    light_ = read_back(from, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GpuScene::width, GpuScene::height, 8);
                }
                move(from, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                move(to, ready(GpuImage::Upscaled), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                VkImageCopy c{};
                c.srcSubresource = c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                c.extent = {GpuScene::width, GpuScene::height, 1};
                vkCmdCopyImage(commands_, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
                move(to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, ready(GpuImage::Upscaled));
                move(from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                break;
            }
            case RendererStep::Air:
            case RendererStep::Mods:
            case RendererStep::Show: break;
        }
    }
    std::span<const GpuCaster> casters() override { return casters_; }
    void mark(VkCommandBuffer, GpuPart, bool) override {
        if (timed && marks_ < kMarks) {
            vkCmdWriteTimestamp(commands_, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queries_, marks_++);
        }
    }

    bool checks() const { return checks_; }
    const std::string& name() const { return name_; }
    bool timed = false;   // every mark is a timestamp
    bool quiet = false;   // nothing is read back, and the scene's images are filled once
    std::vector<double> took;  // each pass of the last list, ms

private:
    static constexpr std::size_t kRoom = std::size_t{512} << 20;
    static constexpr std::uint32_t kMarks = 1024;
    static constexpr std::uint32_t kNoNumber = 0x7FC07FC0;  // as one number of 32 bits and as two of 16
    struct Mapped {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        std::byte* at = nullptr;
    };
    struct Back {
        const std::byte* bytes = nullptr;
        std::size_t count = 0;
    };
    struct New {
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDeviceSize bytes = 0;
        VkImage image = VK_NULL_HANDLE;  // none: a buffer
        VkImageCreateInfo info{};
    };
    struct Mine {
        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
    };

    static VkImageLayout ready(GpuImage image) { return image == GpuImage::Output ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; }

    bool choose(std::string_view wanted) {
        std::uint32_t count = 0;
        vkEnumeratePhysicalDevices(instance_, &count, nullptr);
        std::vector<VkPhysicalDevice> all(count);
        vkEnumeratePhysicalDevices(instance_, &count, all.data());
        const auto rank = [&](VkPhysicalDevice d) {
            VkPhysicalDeviceProperties p;
            vkGetPhysicalDeviceProperties(d, &p);
            if (!wanted.empty()) {
                return std::string_view(p.deviceName).find(wanted) != std::string_view::npos ? 0 : 9;
            }
            return p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? 0 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 1 : 2;
        };
        std::stable_sort(all.begin(), all.end(), [&](VkPhysicalDevice a, VkPhysicalDevice b) { return rank(a) < rank(b); });
        for (const VkPhysicalDevice d : all) {
            VkPhysicalDeviceProperties p;
            vkGetPhysicalDeviceProperties(d, &p);
            VkPhysicalDeviceVulkan12Features have12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
            VkPhysicalDeviceFeatures2 have{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &have12};
            if (p.apiVersion < VK_API_VERSION_1_2 || rank(d) == 9) {
                continue;
            }
            vkGetPhysicalDeviceFeatures2(d, &have);
            VkPhysicalDeviceVulkan12Features want12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
            VkPhysicalDeviceFeatures2 want{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &want12};
            want.features.shaderStorageImageExtendedFormats = want.features.shaderStorageImageWriteWithoutFormat = VK_TRUE;
            want.features.depthClamp = VK_TRUE;
            want12.runtimeDescriptorArray = want12.shaderSampledImageArrayNonUniformIndexing = want12.descriptorBindingPartiallyBound = VK_TRUE;
            if (!have.features.shaderStorageImageExtendedFormats || !have.features.shaderStorageImageWriteWithoutFormat || !have.features.depthClamp || !have12.runtimeDescriptorArray || !have12.shaderSampledImageArrayNonUniformIndexing ||
                !have12.descriptorBindingPartiallyBound) {
                continue;
            }
            std::uint32_t families = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(d, &families, nullptr);
            std::vector<VkQueueFamilyProperties> f(families);
            vkGetPhysicalDeviceQueueFamilyProperties(d, &families, f.data());
            const VkQueueFlags both = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
            const auto at = std::find_if(f.begin(), f.end(), [&](const VkQueueFamilyProperties& q) { return (q.queueFlags & both) == both; });
            if (at == f.end()) {
                continue;
            }
            family_ = static_cast<std::uint32_t>(at - f.begin());
            const float one = 1.0f;
            VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
            q.queueFamilyIndex = family_;
            q.queueCount = 1;
            q.pQueuePriorities = &one;
            VkDeviceCreateInfo c{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &want};
            c.queueCreateInfoCount = 1;
            c.pQueueCreateInfos = &q;
            if (vkCreateDevice(d, &c, nullptr, &device_) != VK_SUCCESS) {
                continue;
            }
            volkLoadDevice(device_);
            vkGetPhysicalDeviceMemoryProperties(d, &memory_);
            tick_ = p.limits.timestampPeriod;
            name_ = p.deviceName;
            return true;
        }
        return false;
    }
    VkDeviceMemory room_of(const VkMemoryRequirements& need, VkMemoryPropertyFlags want) {
        for (std::uint32_t n = 0; n < memory_.memoryTypeCount; ++n) {
            if ((need.memoryTypeBits >> n & 1u) != 0 && (memory_.memoryTypes[n].propertyFlags & want) == want) {
                const VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, need.size, n};
                VkDeviceMemory m = VK_NULL_HANDLE;
                if (vkAllocateMemory(device_, &a, nullptr, &m) == VK_SUCCESS) {
                    return m;
                }
            }
        }
        return VK_NULL_HANDLE;
    }
    Mapped mapped(const VkBufferCreateInfo& info, bool read) {
        Mapped out;
        VkMemoryRequirements need;
        must(vkCreateBuffer(device_, &info, nullptr, &out.buffer), "a buffer");
        vkGetBufferMemoryRequirements(device_, out.buffer, &need);
        // Seen by the CPU without a flush: coherent. A read back is faster cached, where a coherent type is also cached;
        // some devices have none (Intel's Meteor Lake on Mesa: its cached type is not coherent), as the renderer's own
        // read backs allow (vk_context.cpp, BufferPlace::HostRead: cached preferred, not required).
        const VkMemoryPropertyFlags seen = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        out.memory = read ? room_of(need, seen | VK_MEMORY_PROPERTY_HOST_CACHED_BIT) : VK_NULL_HANDLE;
        if (out.memory == VK_NULL_HANDLE) {
            out.memory = room_of(need, seen);
        }
        if (out.memory == VK_NULL_HANDLE) {
            std::printf("FAILED: no memory the CPU sees for a %llu byte buffer\n", static_cast<unsigned long long>(need.size));
            std::exit(1);
        }
        must(vkBindBufferMemory(device_, out.buffer, out.memory, 0), "a buffer's memory");
        must(vkMapMemory(device_, out.memory, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&out.at)), "a buffer's memory");
        kept_.push_back({{}, {}, VK_NULL_HANDLE, out.buffer, reinterpret_cast<void*>(out.memory)});
        return out;
    }
    void own(GpuImage image, VkFormat format) {
        VkImageCreateInfo i{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        i.imageType = VK_IMAGE_TYPE_2D;
        i.format = format;
        i.extent = {GpuScene::width, GpuScene::height, 1};
        i.mipLevels = i.arrayLayers = 1;
        i.samples = VK_SAMPLE_COUNT_1_BIT;
        i.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (image == GpuImage::Output ? VK_IMAGE_USAGE_STORAGE_BIT : VK_IMAGE_USAGE_SAMPLED_BIT);
        Mine& m = images_[image];
        void* memory = nullptr;
        expect(make(i, "", m.image, memory), gpu_image_name(image));
        VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        v.image = m.image;
        v.viewType = VK_IMAGE_VIEW_TYPE_2D;
        v.format = format;
        v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        must(vkCreateImageView(device_, &v, nullptr, &m.view), "a view");
        kept_.push_back({{}, {m.view}, m.image, VK_NULL_HANDLE, memory});
    }
    void destroy(const Gone& g) {
        for (const VkFramebuffer f : g.framebuffers) {
            vkDestroyFramebuffer(device_, f, nullptr);
        }
        for (const VkImageView v : g.views) {
            vkDestroyImageView(device_, v, nullptr);
        }
        vkDestroyImage(device_, g.image, nullptr);
        vkDestroyBuffer(device_, g.buffer, nullptr);
        vkFreeMemory(device_, reinterpret_cast<VkDeviceMemory>(g.memory), nullptr);
    }
    // What was just made holds what was there before, as a renderer's memory does (a driver gives a program zeros the first
    // time): here what is no number, which no share of nought takes out again, so that a place read before it is written
    // shows in the picture.
    void stain() {
        for (const New& n : new_) {
            if (n.image != VK_NULL_HANDLE) {
                // A map has no such use of its own: another image over the same memory has.
                VkImage over = n.image;
                const bool map = (n.info.usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
                if (map) {
                    VkImageCreateInfo i = n.info;
                    i.usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                    Gone g;
                    must(vkCreateImage(device_, &i, nullptr, &g.image), "an image over new memory");
                    VkMemoryRequirements need;
                    vkGetImageMemoryRequirements(device_, g.image, &need);
                    gone_.push_back(g);
                    if (need.size > n.bytes) {
                        continue;
                    }
                    must(vkBindImageMemory(device_, g.image, n.memory, 0), "an image over new memory");
                    over = g.image;
                }
                const VkImageSubresourceRange all{static_cast<VkImageAspectFlags>(map ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, n.info.mipLevels, 0, n.info.arrayLayers};
                const VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                             VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, over, all};
                vkCmdPipelineBarrier(commands_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
                if (map) {
                    const VkClearDepthStencilValue near_{0.1f, 0};
                    vkCmdClearDepthStencilImage(commands_, over, VK_IMAGE_LAYOUT_GENERAL, &near_, 1, &all);
                } else {
                    VkClearColorValue none;
                    std::fill(std::begin(none.uint32), std::end(none.uint32), kNoNumber);
                    vkCmdClearColorImage(commands_, over, VK_IMAGE_LAYOUT_GENERAL, &none, 1, &all);
                }
                continue;
            }
            VkBufferCreateInfo b{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            b.size = n.bytes;
            b.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            Gone over;
            must(vkCreateBuffer(device_, &b, nullptr, &over.buffer), "a buffer over new memory");
            VkMemoryRequirements need;
            vkGetBufferMemoryRequirements(device_, over.buffer, &need);
            must(vkBindBufferMemory(device_, over.buffer, n.memory, 0), "a buffer over new memory");
            vkCmdFillBuffer(commands_, over.buffer, 0, VK_WHOLE_SIZE, kNoNumber);
            gone_.push_back(over);
        }
        if (!new_.empty()) {
            all_before();
        }
        new_.clear();
    }
    VkDescriptorBufferInfo put(const void* from, std::size_t bytes) {
        const Room r = upload(bytes, 256);
        std::memcpy(r.cpu, from, bytes);
        return {r.buffer, r.offset, bytes};
    }
    // Work before the first mark: a card with a millisecond a frame to do turns its clock down, and the times go up.
    void keep_awake() {
        if (load_ == VK_NULL_HANDLE) {
            VkBufferCreateInfo b{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            b.size = VkDeviceSize{256} << 20;
            b.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            void* memory = nullptr;
            expect(make(b, "", load_, memory), "room for the load");
            kept_.push_back({{}, {}, VK_NULL_HANDLE, load_, memory});
        }
        for (std::uint32_t n = 0; n < 40; ++n) {
            vkCmdFillBuffer(commands_, load_, 0, VK_WHOLE_SIZE, n);
            all_before();
        }
    }
    void all_before() {
        const VkMemoryBarrier m{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
        vkCmdPipelineBarrier(commands_, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &m, 0, nullptr, 0, nullptr);
    }
    void move(VkImage image, VkImageLayout from, VkImageLayout to) {
        const VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, from, to,
                                     VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        vkCmdPipelineBarrier(commands_, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    }
    static VkBufferImageCopy whole(VkDeviceSize at, std::uint32_t width, std::uint32_t height) { return {at, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {width, height, 1}}; }
    void fill(GpuImage image, const void* from, std::size_t texel) {
        const VkImage to = images_.at(image).image;
        const VkDescriptorBufferInfo r = put(from, std::size_t{GpuScene::width} * GpuScene::height * texel);
        const VkBufferImageCopy c = whole(r.offset, GpuScene::width, GpuScene::height);
        move(to, ready(image), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        vkCmdCopyBufferToImage(commands_, r.buffer, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        move(to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, ready(image));
    }
    Back read_back(VkImage from, VkImageLayout layout, std::uint32_t width, std::uint32_t height, std::size_t texel) {
        const std::size_t bytes = std::size_t{width} * height * texel;
        Mapped& m = backs_[bytes];
        if (m.buffer == VK_NULL_HANDLE) {
            VkBufferCreateInfo b{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            b.size = bytes;
            b.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            m = mapped(b, true);
        }
        const VkBufferImageCopy c = whole(0, width, height);
        move(from, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        vkCmdCopyImageToBuffer(commands_, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m.buffer, 1, &c);
        move(from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout);
        return {m.at, bytes};
    }
    static std::vector<float> halves(const Back& b) {
        std::vector<float> out(b.count / 2);
        for (std::size_t n = 0; n < out.size(); ++n) {
            std::uint16_t h;
            std::memcpy(&h, b.bytes + n * 2, 2);
            out[n] = half_value(h);
        }
        return out;
    }
    void times() {
        took.assign(marks_ / 2, 0.0);
        std::vector<std::uint64_t> at(marks_);
        if (marks_ == 0 || vkGetQueryPoolResults(device_, queries_, 0, marks_, at.size() * 8, at.data(), 8, VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
            return;
        }
        for (std::size_t n = 0; n < took.size(); ++n) {
            took[n] = static_cast<double>(at[n * 2 + 1] - at[n * 2]) * tick_ * 1e-6;
        }
    }

    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    std::vector<std::string> said_;
    bool checks_ = false;
    std::string name_;
    VkPhysicalDeviceMemoryProperties memory_{};
    float tick_ = 1.0f;
    VkDevice device_ = VK_NULL_HANDLE;
    std::uint32_t family_ = 0;
    VkQueue queue_ = VK_NULL_HANDLE;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer commands_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
    VkQueryPool queries_ = VK_NULL_HANDLE;
    std::uint32_t marks_ = 0;
    VkDescriptorPool sets_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout textures_ = VK_NULL_HANDLE;
    Mapped room_;
    VkBuffer load_ = VK_NULL_HANDLE;
    std::size_t used_ = 0;
    std::map<std::size_t, Mapped> backs_;
    std::map<GpuImage, Mine> images_;
    bool fresh_ = true, filled_ = false;
    std::vector<Gone> gone_;
    std::vector<New> new_;   // since the last list
    std::vector<Gone> kept_;  // to the end
#if defined(GALAXY_PBR_SEAT)
    std::shared_ptr<galaxy::render::vk::Buffer> tables_memory_;
#endif
    Walker walker_;

    const GpuPlan* plan_ = nullptr;
    const GpuScene::Picture* picture_ = nullptr;
    Scene tables_{};
    std::vector<GpuCaster> casters_;
    Back light_, about_;
};

// The passes' times on the chosen device: "times DEVICE WIDTH HEIGHT desktop|handheld|phone FOLDER [LAMPS]". No test: a measurement.
int the_times(int argc, char** argv) {
    GpuScene::width = static_cast<std::uint32_t>(std::atoi(argv[3])), GpuScene::height = static_cast<std::uint32_t>(std::atoi(argv[4]));
    const std::string_view kind = argv[5];
    GpuScene::folder = argv[6];
    TestHost host;
    if (!host.start(argv[2])) {
        std::printf("no such device\n");
        return 1;
    }
    host.timed = host.quiet = true;
    const GpuScene scene;
    const EnhancedChoices choices = kind == "phone" ? EnhancedChoices::phone() : kind == "handheld" ? EnhancedChoices::handheld() : EnhancedChoices::desktop();
    SkyPostGpu gpu(choices);
    std::vector<Lamp> lamps = GpuScene::torches();
    lamps.resize(std::min<std::size_t>(lamps.size(), argc > 7 ? static_cast<std::size_t>(std::atoi(argv[7])) : lamps.size()));
    const GpuView first = scene.view(0.0f, 0, 1);
    const GpuScene::Picture picture = scene.picture(first.eye, first.eye);
    // By the program, the middle of forty frames each.
    std::map<std::string, std::vector<double>> programs;
    std::vector<double> whole;
    for (std::uint32_t n = 0; n < 60; ++n) {
        GpuView v = scene.view(0.0f, n, 1);
        const GpuPlan plan = gpu.plan(PictureMode::Enhanced, v, scene.stage(true), lamps, {}, {});
        host.walk(plan, scene, picture, v.eye);
        std::map<std::string, double> one;
        double all = 0.0;
        std::size_t k = 0;
        for (const GpuPass& p : plan.passes) {
            if (n >= 20 && p.work != GpuWork::Renderer && k < host.took.size()) {
                one[p.work == GpuWork::SunMap ? "sun maps" : p.work == GpuWork::LampFace ? "lamp maps" : p.work != GpuWork::Compute ? "copies" : std::string(p.file) + " " + p.entry] += host.took[k];
                all += host.took[k++];
            }
        }
        for (const auto& [name, ms] : one) {
            programs[name].push_back(ms);
        }
        if (n >= 20) {
            whole.push_back(all);
        }
    }
    const auto middle = [](std::vector<double> v) {
        std::sort(v.begin(), v.end());
        return v[v.size() / 2];
    };
    std::printf("%s, %u x %u, %s, %zu lamps: %.3f ms\n", host.name().c_str(), GpuScene::width, GpuScene::height, argv[5], lamps.size(), middle(whole));
    for (const auto& [name, each] : programs) {
        std::printf("  %-34s %.3f\n", name.c_str(), middle(each));
    }
    host.stop();
    return 0;
}

}  // namespace

// The folder of the importer's golden files, another for the pictures (or ""), and a part of the device's name.
int main(int argc, char** argv) {
    if (argc >= 7 && std::string_view(argv[1]) == "times") {
        return the_times(argc, argv);
    }
    GpuScene::folder = argc > 1 ? argv[1] : ".";
    TestHost host;
    if (!host.start(argc > 3 ? argv[3] : "")) {
        std::printf("NOT RUN: no Vulkan 1.2 device here has what the passes need\n");
        return 77;  // nothing was judged: skipped, never passed
    }
    std::printf("Vulkan on %s, the validation layer %s\n", host.name().c_str(), host.checks() ? "on" : "not found");
    const WalkGpu walk = [&](const GpuPlan& p, const GpuScene& s, const GpuScene::Picture& pic, const EnhancedView& v) { return host.walk(p, s, pic, v); };
    the_picture("vulkan", walk, [&] { host.forget(); }, argc > 2 ? argv[2] : "");
    the_planted_list("vulkan", walk, [&] { host.forget(); }, host.checks());
    host.stop();
    return result();
}
