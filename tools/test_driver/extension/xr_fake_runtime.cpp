// The tests' stand-in OpenXR runtime, in the test extension (never in an install): what svc.xr's host side speaks to when
// GALAXY_TEST_XR_RUNTIME names it, through the same xrNegotiateLoaderRuntimeInterface a real runtime answers.
//
// A headset of two eyes 64 mm apart with off-centre fields of view (50 degrees out, 40 in, 42 up, 48 down), and two
// controllers, on a fixed script counted in frames (xrWaitFrame): the head looks ahead, then from frame 150 is turned 30
// degrees to the left. Left hand: stick forward, trigger half, primary button. Right hand: stick left, trigger and grip
// full, menu button. A haptic pulse of full strength for 5 seconds on the right hand makes it end the session (a lost
// headset). It draws nothing to anyone: its swapchain images are the program's own textures, and at frames 100 and 250 it
// writes what each eye's holds as xr-eye-<frame>-<eye>.bmp beside the test's plan. Its own log lines start "[xr-fake]";
// a call made out of order is a line with "violation".
//
// GALAXY_TEST_XR_FAKE makes it want what a device may not give: "vk-ext" a Vulkan extension every card has, "vk-missing"
// one no card has, "other-card" another graphics card than the program draws on. "slow-card" lets the program's own card
// finish each picture 40 ms after its release (Direct3D 12 and Vulkan), as a card behind with its work does.

// On Linux it takes Vulkan only (the program's one renderer there).

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <unknwn.h>
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#define XR_USE_GRAPHICS_API_D3D12
#define FAKE_EXPORT __declspec(dllexport)
#else
#include <dlfcn.h>
#define FAKE_EXPORT __attribute__((visibility("default")))
#endif
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#define XR_USE_GRAPHICS_API_VULKAN
#define XR_NO_PROTOTYPES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
    constexpr std::uint32_t kImages = 3;
    constexpr std::uint64_t kTurnAt = 150;

    std::string sLines;  // every line said, for nebula_xr_fake_count

    void say(const char* text, long long a = 0, long long b = 0) {
        char line[256];
        std::snprintf(line, sizeof(line), "[xr-fake] %s %lld %lld\n", text, a, b);
        std::fputs(line, stderr);
        std::fflush(stderr);
        sLines += line;
    }

    XrResult violation(const char* what) {
        say((std::string("violation: ") + what).c_str());
        return XR_ERROR_CALL_ORDER_INVALID;
    }

    struct Vk {
        VkInstance instance = VK_NULL_HANDLE;
        VkPhysicalDevice physical = VK_NULL_HANDLE;
        VkDevice device = VK_NULL_HANDLE;
        VkQueue queue = VK_NULL_HANDLE;
        VkCommandPool pool = VK_NULL_HANDLE;
        PFN_vkGetInstanceProcAddr gipa = nullptr;
        PFN_vkGetDeviceProcAddr gdpa = nullptr;
    };

    struct Swapchain {
        std::uint32_t width = 0, height = 0;
        std::int64_t format = 0;
        std::uint32_t next = 0;
        bool acquired = false, waited = false;
        std::uint32_t current = 0;
        std::uint32_t released = 0;
#if defined(_WIN32)
        ID3D12Resource* d3d12[kImages] = {};
        ID3D11Texture2D* d3d11[kImages] = {};
        std::uint64_t used = 0;  // the queue's mark after the last picture released
#endif
        VkImage vk[kImages] = {};
        VkDeviceMemory memory[kImages] = {};
        std::vector<VkFence> marks;  // the queue's mark after each picture released
    };

    struct Action {
        std::string name;
        XrActionType type;
    };

    struct Space {
        int kind;  // 0 local, 1 view, 2 left grip, 3 right grip
    };

    struct Runtime {
        bool instance = false;
        bool session = false;
        bool begun = false;
        bool in_frame = false;
        bool waited = false;
        std::uint64_t frames = 0;
        std::chrono::steady_clock::time_point ended{};  // the last xrEndFrame of this session
        std::deque<XrSessionState> states;
        std::vector<std::string> paths;  // XrPath is index + 1
#if defined(_WIN32)
        ID3D12Device* device12 = nullptr;
        ID3D12CommandQueue* queue12 = nullptr;
        ID3D12Fence* marks12 = nullptr;
        std::uint64_t marked = 0;
        ID3D11Device* device11 = nullptr;
#endif
        Vk vk;
        std::vector<Swapchain*> chains;
    } rt;

    // "slow-card": the queue waits at a gate after each picture released, and a thread opens it 40 ms later.
    struct SlowCard {
        using Clock = std::chrono::steady_clock;
#if defined(_WIN32)
        ID3D12Fence* gate12 = nullptr;
#endif
        VkSemaphore gate = VK_NULL_HANDLE;
        PFN_vkSignalSemaphore signal = nullptr;
        VkDevice device = VK_NULL_HANDLE;
        std::uint64_t asked = 0;
        std::mutex lock;
        std::condition_variable changed;
        std::deque<std::pair<Clock::time_point, std::uint64_t>> due;
        bool ending = false;
        std::thread opener;

        void open(std::uint64_t value) {
#if defined(_WIN32)
            if (gate12 != nullptr) {
                (void)gate12->Signal(value);
            }
#endif
            if (gate != VK_NULL_HANDLE) {
                VkSemaphoreSignalInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
                info.semaphore = gate;
                info.value = value;
                (void)signal(device, &info);
            }
        }
        void run() {
            std::unique_lock<std::mutex> guard(lock);
            while (!ending || !due.empty()) {
                if (due.empty()) {
                    changed.wait(guard);
                } else if (const auto [at, value] = due.front(); Clock::now() < at) {
                    changed.wait_until(guard, at);
                } else {
                    due.pop_front();
                    open(value);
                }
            }
        }
        std::uint64_t next() {
            const std::lock_guard<std::mutex> guard(lock);
            due.emplace_back(Clock::now() + std::chrono::milliseconds(40), ++asked);
            changed.notify_one();
            return asked;
        }
        // Every gate is open when this returns.
        void end() {
            if (opener.joinable()) {
                {
                    const std::lock_guard<std::mutex> guard(lock);
                    ending = true;
                    changed.notify_one();
                }
                opener.join();
            }
            ending = false;
            asked = 0;
        }
    } slow;

    template <typename T>
    T handle_of(void* pointer) {
        return (T)(std::uintptr_t)pointer;
    }

    template <typename T>
    void* pointer_of(T handle) {
        return (void*)(std::uintptr_t)handle;
    }

    const XrSession kSession = (XrSession)(std::uintptr_t)0x5E55u;

#define VK_DEVICE_FN(name) const auto name = reinterpret_cast<PFN_##name>(rt.vk.gdpa(rt.vk.device, #name))
#define VK_INSTANCE_FN(name) const auto name = reinterpret_cast<PFN_##name>(rt.vk.gipa(rt.vk.instance, #name))

    // One command buffer, run and waited for.
    template <typename Record>
    void vk_run(const Record& record) {
        VK_DEVICE_FN(vkAllocateCommandBuffers);
        VK_DEVICE_FN(vkFreeCommandBuffers);
        VK_DEVICE_FN(vkBeginCommandBuffer);
        VK_DEVICE_FN(vkEndCommandBuffer);
        VK_DEVICE_FN(vkQueueSubmit);
        VK_DEVICE_FN(vkQueueWaitIdle);
        VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        info.commandPool = rt.vk.pool;
        info.commandBufferCount = 1u;
        VkCommandBuffer commands = VK_NULL_HANDLE;
        if (vkAllocateCommandBuffers(rt.vk.device, &info, &commands) != VK_SUCCESS) {
            return;
        }
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(commands, &begin);
        record(commands);
        vkEndCommandBuffer(commands);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1u;
        submit.pCommandBuffers = &commands;
        vkQueueSubmit(rt.vk.queue, 1u, &submit, VK_NULL_HANDLE);
        vkQueueWaitIdle(rt.vk.queue);
        vkFreeCommandBuffers(rt.vk.device, rt.vk.pool, 1u, &commands);
    }

    void vk_layout(VkCommandBuffer commands, VkImage image, VkImageLayout from, VkImageLayout to) {
        VK_DEVICE_FN(vkCmdPipelineBarrier);
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.oldLayout = from;
        barrier.newLayout = to;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0u, 0u,
                             nullptr, 0u, nullptr, 1u, &barrier);
    }

    bool vk_memory_type(std::uint32_t bits, VkMemoryPropertyFlags want, std::uint32_t& out) {
        VK_INSTANCE_FN(vkGetPhysicalDeviceMemoryProperties);
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceMemoryProperties(rt.vk.physical, &memory);
        for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
            if ((bits & (1u << i)) != 0u && (memory.memoryTypes[i].propertyFlags & want) == want) {
                out = i;
                return true;
            }
        }
        return false;
    }

    bool make_images(Swapchain& chain) {
        for (std::uint32_t i = 0; i < kImages; ++i) {
#if defined(_WIN32)
            if (rt.device12 != nullptr) {
                D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
                D3D12_RESOURCE_DESC desc{};
                desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                desc.Width = chain.width;
                desc.Height = chain.height;
                desc.DepthOrArraySize = 1u;
                desc.MipLevels = 1u;
                desc.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;  // as XR_KHR_D3D12_enable has a runtime make them
                desc.SampleDesc.Count = 1u;
                desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                if (FAILED(rt.device12->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                                D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                                                                IID_PPV_ARGS(&chain.d3d12[i])))) {
                    return false;
                }
            } else if (rt.device11 != nullptr) {
                D3D11_TEXTURE2D_DESC desc{};
                desc.Width = chain.width;
                desc.Height = chain.height;
                desc.MipLevels = desc.ArraySize = 1u;
                desc.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
                desc.SampleDesc.Count = 1u;
                desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
                if (FAILED(rt.device11->CreateTexture2D(&desc, nullptr, &chain.d3d11[i]))) {
                    return false;
                }
            } else
#endif
            {
                VK_DEVICE_FN(vkCreateImage);
                VK_DEVICE_FN(vkGetImageMemoryRequirements);
                VK_DEVICE_FN(vkAllocateMemory);
                VK_DEVICE_FN(vkBindImageMemory);
                VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
                info.imageType = VK_IMAGE_TYPE_2D;
                info.format = static_cast<VkFormat>(chain.format);
                info.extent = {chain.width, chain.height, 1u};
                info.mipLevels = info.arrayLayers = 1u;
                info.samples = VK_SAMPLE_COUNT_1_BIT;
                info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                if (vkCreateImage(rt.vk.device, &info, nullptr, &chain.vk[i]) != VK_SUCCESS) {
                    return false;
                }
                VkMemoryRequirements needs{};
                vkGetImageMemoryRequirements(rt.vk.device, chain.vk[i], &needs);
                VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
                allocate.allocationSize = needs.size;
                if (!vk_memory_type(needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, allocate.memoryTypeIndex) ||
                    vkAllocateMemory(rt.vk.device, &allocate, nullptr, &chain.memory[i]) != VK_SUCCESS ||
                    vkBindImageMemory(rt.vk.device, chain.vk[i], chain.memory[i], 0u) != VK_SUCCESS) {
                    return false;
                }
                vk_run([&](VkCommandBuffer commands) {
                    vk_layout(commands, chain.vk[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                });
            }
        }
        return true;
    }

    // ---- The eyes' pictures, written ----

    // Read from the system's block, not the C library's copy of it: a test sets these while the runtime is loaded.
    std::string environment(const char* name) {
#if defined(_WIN32)
        char value[2048];
        const DWORD length = GetEnvironmentVariableA(name, value, sizeof(value));
        return length == 0u || length >= sizeof(value) ? std::string() : std::string(value, length);
#else
        const char* value = std::getenv(name);
        return value == nullptr ? std::string() : std::string(value);
#endif
    }

    std::string dump_folder() {
        const std::string out = environment("NEBULA_XR_FAKE_OUT");
        if (!out.empty()) {
            return out;
        }
        const std::string plan = environment("LUMA_HARNESS_PLAN");
        if (plan.empty()) {
            return {};
        }
        std::string folder = plan;
        const std::size_t cut = folder.find_last_of("/\\");
        return cut == std::string::npos ? std::string() : folder.substr(0, cut);
    }

    void write_bmp(const std::string& path, const std::uint8_t* rgba, std::uint32_t pitch, std::uint32_t width,
                   std::uint32_t height) {
#if defined(_WIN32)
        FILE* file = nullptr;
        if (fopen_s(&file, path.c_str(), "wb") != 0 || file == nullptr) {
#else
        FILE* file = std::fopen(path.c_str(), "wb");
        if (file == nullptr) {
#endif
            return;
        }
        const std::uint32_t row = (width * 3u + 3u) & ~3u;
        std::uint8_t header[54] = {'B', 'M'};  // the file's header and the picture's, little-endian, 24 bits a pixel
        const auto put = [&header](int at, std::uint32_t value) {
            for (int i = 0; i < 4; ++i) {
                header[at + i] = static_cast<std::uint8_t>(value >> (8 * i));
            }
        };
        put(2, 54u + row * height);
        put(10, 54u);
        put(14, 40u);
        put(18, width);
        put(22, height);
        put(26, 1u | (24u << 16));
        std::fwrite(header, sizeof(header), 1, file);
        std::vector<std::uint8_t> line(row, 0);
        for (std::uint32_t y = height; y-- > 0u;) {
            const std::uint8_t* from = rgba + static_cast<std::size_t>(y) * pitch;
            for (std::uint32_t x = 0; x < width; ++x) {
                line[x * 3u] = from[x * 4u + 2u];
                line[x * 3u + 1u] = from[x * 4u + 1u];
                line[x * 3u + 2u] = from[x * 4u];
            }
            std::fwrite(line.data(), 1, row, file);
        }
        std::fclose(file);
    }

    void dump(Swapchain& chain, const std::string& path) {
        const std::uint32_t image = chain.released;
#if defined(_WIN32)
        if (rt.device12 != nullptr) {
            ID3D12Resource* source = chain.d3d12[image];
            const D3D12_RESOURCE_DESC desc = source->GetDesc();
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT foot{};
            UINT64 bytes = 0;
            rt.device12->GetCopyableFootprints(&desc, 0u, 1u, 0u, &foot, nullptr, nullptr, &bytes);
            D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
            D3D12_RESOURCE_DESC buffer{};
            buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            buffer.Width = bytes;
            buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1u;
            buffer.SampleDesc.Count = 1u;
            buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            ID3D12Resource* readback = nullptr;
            ID3D12CommandAllocator* allocator = nullptr;
            ID3D12GraphicsCommandList* list = nullptr;
            ID3D12Fence* fence = nullptr;
            if (SUCCEEDED(rt.device12->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST,
                                                               nullptr, IID_PPV_ARGS(&readback))) &&
                SUCCEEDED(rt.device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) &&
                SUCCEEDED(rt.device12->CreateCommandList(0u, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, nullptr, IID_PPV_ARGS(&list))) &&
                SUCCEEDED(rt.device12->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
                D3D12_RESOURCE_BARRIER barrier{};
                barrier.Transition.pResource = source;
                barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
                barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
                list->ResourceBarrier(1u, &barrier);
                D3D12_TEXTURE_COPY_LOCATION to{};
                to.pResource = readback;
                to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                to.PlacedFootprint = foot;
                D3D12_TEXTURE_COPY_LOCATION from{};
                from.pResource = source;
                from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                list->CopyTextureRegion(&to, 0u, 0u, 0u, &from, nullptr);
                barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
                barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
                list->ResourceBarrier(1u, &barrier);
                list->Close();
                ID3D12CommandList* lists[] = {list};
                rt.queue12->ExecuteCommandLists(1u, lists);
                rt.queue12->Signal(fence, 1u);
                while (fence->GetCompletedValue() < 1u) {
                    Sleep(1);
                }
                void* mapped = nullptr;
                if (SUCCEEDED(readback->Map(0u, nullptr, &mapped))) {
                    write_bmp(path, static_cast<const std::uint8_t*>(mapped), foot.Footprint.RowPitch, chain.width, chain.height);
                    readback->Unmap(0u, nullptr);
                }
            }
            if (fence != nullptr) fence->Release();
            if (list != nullptr) list->Release();
            if (allocator != nullptr) allocator->Release();
            if (readback != nullptr) readback->Release();
        } else if (rt.device11 != nullptr) {
            D3D11_TEXTURE2D_DESC desc{};
            chain.d3d11[image]->GetDesc(&desc);
            desc.Usage = D3D11_USAGE_STAGING;
            desc.BindFlags = 0u;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ID3D11Texture2D* staging = nullptr;
            ID3D11DeviceContext* context = nullptr;
            rt.device11->GetImmediateContext(&context);
            if (SUCCEEDED(rt.device11->CreateTexture2D(&desc, nullptr, &staging))) {
                context->CopyResource(staging, chain.d3d11[image]);
                D3D11_MAPPED_SUBRESOURCE mapped{};
                if (SUCCEEDED(context->Map(staging, 0u, D3D11_MAP_READ, 0u, &mapped))) {
                    write_bmp(path, static_cast<const std::uint8_t*>(mapped.pData), mapped.RowPitch, chain.width, chain.height);
                    context->Unmap(staging, 0u);
                }
                staging->Release();
            }
            context->Release();
        } else
#endif
        {
            VK_DEVICE_FN(vkCreateBuffer);
            VK_DEVICE_FN(vkDestroyBuffer);
            VK_DEVICE_FN(vkGetBufferMemoryRequirements);
            VK_DEVICE_FN(vkAllocateMemory);
            VK_DEVICE_FN(vkFreeMemory);
            VK_DEVICE_FN(vkBindBufferMemory);
            VK_DEVICE_FN(vkMapMemory);
            VK_DEVICE_FN(vkCmdCopyImageToBuffer);
            VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            info.size = static_cast<VkDeviceSize>(chain.width) * chain.height * 4u;
            info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            VkBuffer buffer = VK_NULL_HANDLE;
            if (vkCreateBuffer(rt.vk.device, &info, nullptr, &buffer) != VK_SUCCESS) {
                return;
            }
            VkMemoryRequirements needs{};
            vkGetBufferMemoryRequirements(rt.vk.device, buffer, &needs);
            VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocate.allocationSize = needs.size;
            VkDeviceMemory memory = VK_NULL_HANDLE;
            if (vk_memory_type(needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                               allocate.memoryTypeIndex) &&
                vkAllocateMemory(rt.vk.device, &allocate, nullptr, &memory) == VK_SUCCESS &&
                vkBindBufferMemory(rt.vk.device, buffer, memory, 0u) == VK_SUCCESS) {
                vk_run([&](VkCommandBuffer commands) {
                    vk_layout(commands, chain.vk[image], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                    VkBufferImageCopy region{};
                    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
                    region.imageExtent = {chain.width, chain.height, 1u};
                    vkCmdCopyImageToBuffer(commands, chain.vk[image], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1u, &region);
                    vk_layout(commands, chain.vk[image], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                });
                void* mapped = nullptr;
                if (vkMapMemory(rt.vk.device, memory, 0u, VK_WHOLE_SIZE, 0u, &mapped) == VK_SUCCESS) {
                    write_bmp(path, static_cast<const std::uint8_t*>(mapped), chain.width * 4u, chain.width, chain.height);
                }
            }
            vkDestroyBuffer(rt.vk.device, buffer, nullptr);
            if (memory != VK_NULL_HANDLE) {
                vkFreeMemory(rt.vk.device, memory, nullptr);
            }
        }
    }

    // ---- Poses ----

    XrPosef head_pose() {
        const float yaw = rt.frames >= kTurnAt ? 30.0f * 3.14159265f / 180.0f : 0.0f;
        XrPosef pose{};
        pose.orientation = {0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f)};
        return pose;
    }

    // A place in the head's axes, turned with the head.
    XrPosef at_head(float x, float y, float z) {
        XrPosef pose = head_pose();
        const float s = 2.0f * pose.orientation.y * pose.orientation.w;
        const float c = 1.0f - 2.0f * pose.orientation.y * pose.orientation.y;
        pose.position = {c * x + s * z, y, -s * x + c * z};
        return pose;
    }

    // ---- The entry points ----

#define FAKE(name) XrResult XRAPI_CALL name

    FAKE(EnumerateInstanceExtensionProperties)(const char*, std::uint32_t room, std::uint32_t* count, XrExtensionProperties* out) {
        const char* names[] = {
#if defined(_WIN32)
            XR_KHR_D3D12_ENABLE_EXTENSION_NAME, XR_KHR_D3D11_ENABLE_EXTENSION_NAME,
#endif
            XR_KHR_VULKAN_ENABLE_EXTENSION_NAME};
        const auto have = static_cast<std::uint32_t>(sizeof(names) / sizeof(names[0]));
        *count = have;
        if (room == 0u) {
            return XR_SUCCESS;
        }
        if (room < have) {
            return XR_ERROR_SIZE_INSUFFICIENT;
        }
        for (std::uint32_t i = 0; i < have; ++i) {
            std::snprintf(out[i].extensionName, sizeof(out[i].extensionName), "%s", names[i]);
            out[i].extensionVersion = 1u;
        }
        return XR_SUCCESS;
    }

    FAKE(CreateInstance)(const XrInstanceCreateInfo* info, XrInstance* out) {
        if (rt.instance) {
            return violation("a second instance");
        }
        rt = Runtime{};
        rt.instance = true;
        *out = (XrInstance)(std::uintptr_t)0x1234u;
        say("instance for", info->enabledExtensionCount);
        return XR_SUCCESS;
    }

    FAKE(DestroyInstance)(XrInstance) {
        if (rt.session) {
            (void)violation("the instance destroyed with its session");
        }
        if (!rt.chains.empty()) {
            (void)violation("swapchains left at the instance's end");
        }
        say("instance destroyed after frames", static_cast<long long>(rt.frames));
        rt.instance = false;
        return XR_SUCCESS;
    }

    FAKE(GetInstanceProperties)(XrInstance, XrInstanceProperties* out) {
        out->runtimeVersion = XR_MAKE_VERSION(1, 0, 0);
        std::snprintf(out->runtimeName, sizeof(out->runtimeName), "%s", "Nebula test runtime");
        return XR_SUCCESS;
    }

    FAKE(GetSystem)(XrInstance, const XrSystemGetInfo*, XrSystemId* out) {
        *out = 7u;
        return XR_SUCCESS;
    }

    FAKE(EnumerateViewConfigurationViews)(XrInstance, XrSystemId, XrViewConfigurationType, std::uint32_t room,
                                          std::uint32_t* count, XrViewConfigurationView* out) {
        *count = 2u;
        if (room >= 2u) {
            for (int i = 0; i < 2; ++i) {
                out[i].recommendedImageRectWidth = out[i].recommendedImageRectHeight = 1024u;
                out[i].maxImageRectWidth = out[i].maxImageRectHeight = 8192u;
                out[i].recommendedSwapchainSampleCount = out[i].maxSwapchainSampleCount = 1u;
            }
        }
        return XR_SUCCESS;
    }

#if defined(_WIN32)
    FAKE(GetD3D12GraphicsRequirementsKHR)(XrInstance, XrSystemId, XrGraphicsRequirementsD3D12KHR* out) {
        // Whatever card the program draws on: its own adapter is asked of the device at the session.
        out->adapterLuid = {};
        out->minFeatureLevel = D3D_FEATURE_LEVEL_11_0;
        IDXGIFactory1* factory = nullptr;
        IDXGIAdapter1* adapter = nullptr;
        if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) && SUCCEEDED(factory->EnumAdapters1(0u, &adapter))) {
            DXGI_ADAPTER_DESC1 desc{};
            adapter->GetDesc1(&desc);
            out->adapterLuid = desc.AdapterLuid;
        }
        if (adapter != nullptr) adapter->Release();
        if (factory != nullptr) factory->Release();
        const std::string warp = environment("NEBULA_XR_FAKE_LUID");
        if (!warp.empty()) {
            out->adapterLuid.LowPart = std::strtoul(warp.c_str(), nullptr, 10);
            out->adapterLuid.HighPart = 0;
        }
        if (environment("GALAXY_TEST_XR_FAKE") == "other-card") {
            out->adapterLuid.LowPart ^= 0x5A5A5A5Au;
        }
        return XR_SUCCESS;
    }

    FAKE(GetD3D11GraphicsRequirementsKHR)(XrInstance, XrSystemId, XrGraphicsRequirementsD3D11KHR* out) {
        out->adapterLuid = {};
        if (environment("GALAXY_TEST_XR_FAKE") == "other-card") {
            out->adapterLuid.LowPart = 0x5A5A5A5Au;
        }
        out->minFeatureLevel = D3D_FEATURE_LEVEL_11_0;
        return XR_SUCCESS;
    }

#endif

    XrResult names(const std::string& text, std::uint32_t room, std::uint32_t* count, char* out) {
        *count = static_cast<std::uint32_t>(text.size() + 1u);
        if (room == 0u) {
            return XR_SUCCESS;
        }
        if (room < *count) {
            return XR_ERROR_SIZE_INSUFFICIENT;
        }
        std::memcpy(out, text.c_str(), *count);
        return XR_SUCCESS;
    }

    FAKE(GetVulkanInstanceExtensionsKHR)(XrInstance, XrSystemId, std::uint32_t room, std::uint32_t* count, char* out) {
        const std::string wanted = environment("GALAXY_TEST_XR_FAKE") == "vk-ext" ? "VK_KHR_external_memory_capabilities" : "";
        return names(wanted, room, count, out);
    }

    FAKE(GetVulkanDeviceExtensionsKHR)(XrInstance, XrSystemId, std::uint32_t room, std::uint32_t* count, char* out) {
        const std::string fake = environment("GALAXY_TEST_XR_FAKE");
        const std::string wanted = fake == "vk-ext" ? "VK_KHR_shader_draw_parameters VK_KHR_external_memory"
                                   : fake == "vk-missing" ? "VK_NEBULA_not_there" : "";
        return names(wanted, room, count, out);
    }

    FAKE(GetVulkanGraphicsRequirementsKHR)(XrInstance, XrSystemId, XrGraphicsRequirementsVulkanKHR* out) {
        out->minApiVersionSupported = XR_MAKE_VERSION(1, 1, 0);
        out->maxApiVersionSupported = XR_MAKE_VERSION(1, 4, 0);
        return XR_SUCCESS;
    }

    FAKE(GetVulkanGraphicsDeviceKHR)(XrInstance, XrSystemId, VkInstance instance, VkPhysicalDevice* out) {
#if defined(_WIN32)
        const HMODULE library = LoadLibraryW(L"vulkan-1.dll");
        rt.vk.gipa = library == nullptr
            ? nullptr
            : reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(library, "vkGetInstanceProcAddr"));
#else
        void* const library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
        rt.vk.gipa = library == nullptr ? nullptr
                                        : reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr"));
#endif
        if (rt.vk.gipa == nullptr) {
            return XR_ERROR_RUNTIME_FAILURE;
        }
        rt.vk.instance = instance;
        VK_INSTANCE_FN(vkEnumeratePhysicalDevices);
        std::uint32_t count = 8u;
        VkPhysicalDevice devices[8] = {};
        vkEnumeratePhysicalDevices(instance, &count, devices);
        VK_INSTANCE_FN(vkGetPhysicalDeviceProperties);
        *out = count != 0u ? devices[0] : VK_NULL_HANDLE;
        for (std::uint32_t i = 0; i < count; ++i) {
            VkPhysicalDeviceProperties properties{};
            vkGetPhysicalDeviceProperties(devices[i], &properties);
            if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
                *out = devices[i];
                break;
            }
        }
        if (environment("GALAXY_TEST_XR_FAKE") == "other-card") {
            *out = reinterpret_cast<VkPhysicalDevice>(static_cast<std::uintptr_t>(0x5A5Au));  // only ever compared
        }
        return XR_SUCCESS;
    }

    FAKE(CreateSession)(XrInstance, const XrSessionCreateInfo* info, XrSession* out) {
        if (rt.session || info->next == nullptr) {
            return violation("a session without a device or a second one");
        }
        const auto* head = static_cast<const XrBaseInStructure*>(info->next);
#if defined(_WIN32)
        if (head->type == XR_TYPE_GRAPHICS_BINDING_D3D12_KHR) {
            const auto* binding = reinterpret_cast<const XrGraphicsBindingD3D12KHR*>(head);
            rt.device12 = binding->device;
            rt.queue12 = binding->queue;
            rt.marked = 0;
            (void)rt.device12->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&rt.marks12));
            if (environment("GALAXY_TEST_XR_FAKE") == "slow-card" &&
                SUCCEEDED(rt.device12->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&slow.gate12)))) {
                slow.opener = std::thread([] { slow.run(); });
            }
            say("session on Direct3D 12");
        } else if (head->type == XR_TYPE_GRAPHICS_BINDING_D3D11_KHR) {
            rt.device11 = reinterpret_cast<const XrGraphicsBindingD3D11KHR*>(head)->device;
            say("session on Direct3D 11");
        } else
#endif
        if (head->type == XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR) {
            const auto* binding = reinterpret_cast<const XrGraphicsBindingVulkanKHR*>(head);
            rt.vk.device = binding->device;
            rt.vk.physical = binding->physicalDevice;
            VK_INSTANCE_FN(vkGetDeviceProcAddr);
            rt.vk.gdpa = vkGetDeviceProcAddr;
            VK_DEVICE_FN(vkGetDeviceQueue);
            VK_DEVICE_FN(vkCreateCommandPool);
            vkGetDeviceQueue(rt.vk.device, binding->queueFamilyIndex, binding->queueIndex, &rt.vk.queue);
            VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            pool.queueFamilyIndex = binding->queueFamilyIndex;
            vkCreateCommandPool(rt.vk.device, &pool, nullptr, &rt.vk.pool);
            if (environment("GALAXY_TEST_XR_FAKE") == "slow-card") {
                VK_DEVICE_FN(vkCreateSemaphore);
                VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
                type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
                VkSemaphoreCreateInfo gate{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
                gate.pNext = &type;
                slow.device = rt.vk.device;
                slow.signal = reinterpret_cast<PFN_vkSignalSemaphore>(rt.vk.gdpa(rt.vk.device, "vkSignalSemaphore"));
                if (slow.signal != nullptr && vkCreateSemaphore(rt.vk.device, &gate, nullptr, &slow.gate) == VK_SUCCESS) {
                    slow.opener = std::thread([] { slow.run(); });
                }
            }
            say("session on Vulkan");
        } else {
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        }
        rt.session = true;
        rt.states = {XR_SESSION_STATE_IDLE, XR_SESSION_STATE_READY};
        *out = kSession;
        return XR_SUCCESS;
    }

    FAKE(DestroySession)(XrSession) {
        if (!rt.session) {
            return violation("no session to destroy");
        }
        slow.end();
#if defined(_WIN32)
        if (slow.gate12 != nullptr) slow.gate12->Release();
        slow.gate12 = nullptr;
#endif
        if (slow.gate != VK_NULL_HANDLE) {
            VK_DEVICE_FN(vkDestroySemaphore);
            VK_DEVICE_FN(vkDeviceWaitIdle);
            (void)vkDeviceWaitIdle(rt.vk.device);
            vkDestroySemaphore(rt.vk.device, slow.gate, nullptr);
            slow.gate = VK_NULL_HANDLE;
        }
        if (rt.vk.pool != VK_NULL_HANDLE) {
            VK_DEVICE_FN(vkDestroyCommandPool);
            vkDestroyCommandPool(rt.vk.device, rt.vk.pool, nullptr);
            rt.vk.pool = VK_NULL_HANDLE;
        }
        rt.session = rt.begun = rt.in_frame = rt.waited = false;
        rt.ended = {};
#if defined(_WIN32)
        if (rt.marks12 != nullptr) rt.marks12->Release();
        rt.marks12 = nullptr;
        rt.device12 = nullptr;
        rt.queue12 = nullptr;
        rt.device11 = nullptr;
#endif
        rt.states.clear();
        say("session destroyed");
        return XR_SUCCESS;
    }

    FAKE(PollEvent)(XrInstance, XrEventDataBuffer* out) {
        if (rt.states.empty()) {
            return XR_EVENT_UNAVAILABLE;
        }
        auto* change = reinterpret_cast<XrEventDataSessionStateChanged*>(out);
        change->type = XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED;
        change->next = nullptr;
        change->session = kSession;
        change->state = rt.states.front();
        change->time = 0;
        rt.states.pop_front();
        return XR_SUCCESS;
    }

    FAKE(BeginSession)(XrSession, const XrSessionBeginInfo*) {
        if (!rt.session || rt.begun) {
            return violation("begin session twice");
        }
        rt.begun = true;
        rt.states.push_back(XR_SESSION_STATE_SYNCHRONIZED);
        rt.states.push_back(XR_SESSION_STATE_VISIBLE);
        rt.states.push_back(XR_SESSION_STATE_FOCUSED);
        say("session begun");
        return XR_SUCCESS;
    }

    FAKE(EndSession)(XrSession) {
        rt.begun = false;
        return XR_SUCCESS;
    }

    FAKE(CreateReferenceSpace)(XrSession, const XrReferenceSpaceCreateInfo* info, XrSpace* out) {
        *out = handle_of<XrSpace>(new Space{info->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_VIEW ? 1 : 0});
        return XR_SUCCESS;
    }

    FAKE(DestroySpace)(XrSpace space) {
        delete static_cast<Space*>(pointer_of(space));
        return XR_SUCCESS;
    }

    FAKE(CreateActionSet)(XrInstance, const XrActionSetCreateInfo*, XrActionSet* out) {
        *out = (XrActionSet)(std::uintptr_t)0xA5E7u;
        return XR_SUCCESS;
    }

    FAKE(DestroyActionSet)(XrActionSet) { return XR_SUCCESS; }

    FAKE(CreateAction)(XrActionSet, const XrActionCreateInfo* info, XrAction* out) {
        *out = handle_of<XrAction>(new Action{info->actionName, info->actionType});
        return XR_SUCCESS;
    }

    FAKE(StringToPath)(XrInstance, const char* text, XrPath* out) {
        for (std::size_t i = 0; i < rt.paths.size(); ++i) {
            if (rt.paths[i] == text) {
                *out = i + 1u;
                return XR_SUCCESS;
            }
        }
        rt.paths.emplace_back(text);
        *out = rt.paths.size();
        return XR_SUCCESS;
    }

    bool right_hand(XrPath path) {
        return path >= 1u && path <= rt.paths.size() && rt.paths[path - 1u] == "/user/hand/right";
    }

    FAKE(SuggestInteractionProfileBindings)(XrInstance, const XrInteractionProfileSuggestedBinding* suggested) {
        say("bindings", suggested->countSuggestedBindings);
        return XR_SUCCESS;
    }

    FAKE(AttachSessionActionSets)(XrSession, const XrSessionActionSetsAttachInfo*) { return XR_SUCCESS; }

    FAKE(CreateActionSpace)(XrSession, const XrActionSpaceCreateInfo* info, XrSpace* out) {
        *out = handle_of<XrSpace>(new Space{right_hand(info->subactionPath) ? 3 : 2});
        return XR_SUCCESS;
    }

    FAKE(SyncActions)(XrSession, const XrActionsSyncInfo*) { return XR_SUCCESS; }

    const std::string& action_name(XrAction action) {
        return static_cast<Action*>(pointer_of(action))->name;
    }

    FAKE(GetActionStateBoolean)(XrSession, const XrActionStateGetInfo* get, XrActionStateBoolean* out) {
        const bool right = right_hand(get->subactionPath);
        out->isActive = XR_TRUE;
        out->currentState = action_name(get->action) == (right ? "menu" : "primary") ? XR_TRUE : XR_FALSE;
        return XR_SUCCESS;
    }

    FAKE(GetActionStateFloat)(XrSession, const XrActionStateGetInfo* get, XrActionStateFloat* out) {
        const bool right = right_hand(get->subactionPath);
        out->isActive = XR_TRUE;
        out->currentState = action_name(get->action) == "trigger" ? (right ? 1.0f : 0.5f) : (right ? 1.0f : 0.0f);
        return XR_SUCCESS;
    }

    FAKE(GetActionStateVector2f)(XrSession, const XrActionStateGetInfo* get, XrActionStateVector2f* out) {
        const bool right = right_hand(get->subactionPath);
        out->isActive = XR_TRUE;
        out->currentState = right ? XrVector2f{-1.0f, 0.0f} : XrVector2f{0.0f, 1.0f};
        return XR_SUCCESS;
    }

    FAKE(GetActionStatePose)(XrSession, const XrActionStateGetInfo*, XrActionStatePose* out) {
        out->isActive = XR_TRUE;
        return XR_SUCCESS;
    }

    FAKE(LocateSpace)(XrSpace space, XrSpace, XrTime, XrSpaceLocation* out) {
        const int kind = static_cast<Space*>(pointer_of(space))->kind;
        out->locationFlags = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
        out->pose = kind == 2 ? at_head(-0.25f, -0.3f, -0.4f) : kind == 3 ? at_head(0.25f, -0.3f, -0.4f) : head_pose();
        return XR_SUCCESS;
    }

    FAKE(LocateViews)(XrSession, const XrViewLocateInfo*, XrViewState* state, std::uint32_t room, std::uint32_t* count,
                      XrView* out) {
        *count = 2u;
        state->viewStateFlags = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
        if (room < 2u) {
            return XR_ERROR_SIZE_INSUFFICIENT;
        }
        const float degree = 3.14159265f / 180.0f;
        for (int eye = 0; eye < 2; ++eye) {
            out[eye].pose = at_head(eye == 0 ? -0.032f : 0.032f, 0.0f, 0.0f);
            out[eye].fov.angleLeft = -(eye == 0 ? 50.0f : 40.0f) * degree;
            out[eye].fov.angleRight = (eye == 0 ? 40.0f : 50.0f) * degree;
            out[eye].fov.angleUp = 42.0f * degree;
            out[eye].fov.angleDown = -48.0f * degree;
        }
        return XR_SUCCESS;
    }

    FAKE(ApplyHapticFeedback)(XrSession, const XrHapticActionInfo* info, const XrHapticBaseHeader* feedback) {
        const auto* vibration = reinterpret_cast<const XrHapticVibration*>(feedback);
        const bool right = right_hand(info->subactionPath);
        say("haptic hand, percent", right ? 1 : 0, static_cast<long long>(vibration->amplitude * 100.0f + 0.5f));
        if (right && vibration->amplitude >= 1.0f && vibration->duration >= 4999000000LL) {
            say("the headset is taken away");
            rt.states.push_back(XR_SESSION_STATE_LOSS_PENDING);
        }
        return XR_SUCCESS;
    }

    FAKE(EnumerateSwapchainFormats)(XrSession, std::uint32_t room, std::uint32_t* count, std::int64_t* out) {
        std::int64_t formats[2] = {VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_R8G8B8A8_UNORM};
#if defined(_WIN32)
        if (rt.vk.device == VK_NULL_HANDLE) {
            formats[0] = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            formats[1] = DXGI_FORMAT_R8G8B8A8_UNORM;
        }
#endif
        *count = 2u;
        if (room >= 2u) {
            out[0] = formats[0];
            out[1] = formats[1];
        }
        return XR_SUCCESS;
    }

    FAKE(CreateSwapchain)(XrSession, const XrSwapchainCreateInfo* info, XrSwapchain* out) {
        auto* chain = new Swapchain{};
        chain->width = info->width;
        chain->height = info->height;
        chain->format = info->format;
        if (!make_images(*chain)) {
            delete chain;
            return XR_ERROR_RUNTIME_FAILURE;
        }
        rt.chains.push_back(chain);
        *out = handle_of<XrSwapchain>(chain);
        say("swapchain", chain->width, chain->height);
        return XR_SUCCESS;
    }

    // An application's commands that draw into an image are on the queue when it releases it.
    void mark_used(Swapchain& chain) {
#if defined(_WIN32)
        if (rt.queue12 != nullptr && rt.marks12 != nullptr) {
            if (slow.gate12 != nullptr) (void)rt.queue12->Wait(slow.gate12, slow.next());
            chain.used = ++rt.marked;
            (void)rt.queue12->Signal(rt.marks12, chain.used);
        }
#endif
        if (rt.vk.device != VK_NULL_HANDLE) {
            VK_DEVICE_FN(vkCreateFence);
            VK_DEVICE_FN(vkDestroyFence);
            VK_DEVICE_FN(vkGetFenceStatus);
            VK_DEVICE_FN(vkQueueSubmit);
            while (!chain.marks.empty() && vkGetFenceStatus(rt.vk.device, chain.marks.front()) == VK_SUCCESS) {
                vkDestroyFence(rt.vk.device, chain.marks.front(), nullptr);
                chain.marks.erase(chain.marks.begin());
            }
            const VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            VkFence fence = VK_NULL_HANDLE;
            std::uint64_t value = 0;
            const VkPipelineStageFlags all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
            VkTimelineSemaphoreSubmitInfo values{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
            values.waitSemaphoreValueCount = 1u;
            values.pWaitSemaphoreValues = &value;
            VkSubmitInfo gate{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            gate.pNext = &values;
            gate.waitSemaphoreCount = 1u;
            gate.pWaitSemaphores = &slow.gate;
            gate.pWaitDstStageMask = &all;
            // The mark first: it is passed when the application's own commands are, not when this gate opens. The gate holds
            // what comes after it.
            if (vkCreateFence(rt.vk.device, &info, nullptr, &fence) == VK_SUCCESS &&
                vkQueueSubmit(rt.vk.queue, 0u, nullptr, fence) == VK_SUCCESS) {
                chain.marks.push_back(fence);
            }
            if (slow.gate != VK_NULL_HANDLE) {
                value = slow.next();
                (void)vkQueueSubmit(rt.vk.queue, 1u, &gate, VK_NULL_HANDLE);
            }
        }
    }

    // xrDestroySwapchain: "All submitted graphics API commands that refer to swapchain must have completed execution."
    // Said, then waited for: a test must not hang the computer's graphics card.
    void hold_unused(Swapchain& chain) {
        bool busy = false;
#if defined(_WIN32)
        if (rt.marks12 != nullptr && rt.marks12->GetCompletedValue() < chain.used) {
            busy = true;
            (void)rt.marks12->SetEventOnCompletion(chain.used, nullptr);
        }
#endif
        if (rt.vk.device != VK_NULL_HANDLE) {
            VK_DEVICE_FN(vkDestroyFence);
            VK_DEVICE_FN(vkWaitForFences);
            for (const VkFence fence : chain.marks) {
                // The mark is passed a moment after the commands before it: an application that waited for those has done so.
                if (vkWaitForFences(rt.vk.device, 1u, &fence, VK_TRUE, 5000000u) == VK_TIMEOUT) {
                    busy = true;
                    (void)vkWaitForFences(rt.vk.device, 1u, &fence, VK_TRUE, 5000000000u);
                }
                vkDestroyFence(rt.vk.device, fence, nullptr);
            }
            chain.marks.clear();
        }
        if (busy) {
            (void)violation("a swapchain destroyed while the graphics card draws into it");
        }
    }

    FAKE(DestroySwapchain)(XrSwapchain handle) {
        auto* chain = static_cast<Swapchain*>(pointer_of(handle));
        hold_unused(*chain);
        for (std::uint32_t i = 0; i < kImages; ++i) {
#if defined(_WIN32)
            if (chain->d3d12[i] != nullptr) chain->d3d12[i]->Release();
            if (chain->d3d11[i] != nullptr) chain->d3d11[i]->Release();
#endif
            if (chain->vk[i] != VK_NULL_HANDLE) {
                VK_DEVICE_FN(vkDestroyImage);
                VK_DEVICE_FN(vkFreeMemory);
                vkDestroyImage(rt.vk.device, chain->vk[i], nullptr);
                vkFreeMemory(rt.vk.device, chain->memory[i], nullptr);
            }
        }
        for (std::size_t i = 0; i < rt.chains.size(); ++i) {
            if (rt.chains[i] == chain) {
                rt.chains.erase(rt.chains.begin() + static_cast<std::ptrdiff_t>(i));
                break;
            }
        }
        delete chain;
        return XR_SUCCESS;
    }

    FAKE(EnumerateSwapchainImages)(XrSwapchain handle, std::uint32_t room, std::uint32_t* count, XrSwapchainImageBaseHeader* out) {
        auto* chain = static_cast<Swapchain*>(pointer_of(handle));
        *count = kImages;
        if (room < kImages) {
            return room == 0u ? XR_SUCCESS : XR_ERROR_SIZE_INSUFFICIENT;
        }
        for (std::uint32_t i = 0; i < kImages; ++i) {
#if defined(_WIN32)
            if (out[0].type == XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR) {
                reinterpret_cast<XrSwapchainImageD3D12KHR*>(out)[i].texture = chain->d3d12[i];
            } else if (out[0].type == XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR) {
                reinterpret_cast<XrSwapchainImageD3D11KHR*>(out)[i].texture = chain->d3d11[i];
            } else
#endif
            {
                reinterpret_cast<XrSwapchainImageVulkanKHR*>(out)[i].image = chain->vk[i];
            }
        }
        return XR_SUCCESS;
    }

    FAKE(AcquireSwapchainImage)(XrSwapchain handle, const XrSwapchainImageAcquireInfo*, std::uint32_t* index) {
        auto* chain = static_cast<Swapchain*>(pointer_of(handle));
        if (chain->acquired) {
            return violation("acquire while held");
        }
        chain->acquired = true;
        chain->waited = false;
        chain->current = chain->next;
        chain->next = (chain->next + 1u) % kImages;
        *index = chain->current;
        return XR_SUCCESS;
    }

    FAKE(WaitSwapchainImage)(XrSwapchain handle, const XrSwapchainImageWaitInfo*) {
        auto* chain = static_cast<Swapchain*>(pointer_of(handle));
        if (!chain->acquired || chain->waited) {
            return violation("wait without acquire");
        }
        chain->waited = true;
        return XR_SUCCESS;
    }

    FAKE(ReleaseSwapchainImage)(XrSwapchain handle, const XrSwapchainImageReleaseInfo*) {
        auto* chain = static_cast<Swapchain*>(pointer_of(handle));
        if (!chain->acquired || !chain->waited) {
            return violation("release without wait");
        }
        chain->acquired = chain->waited = false;
        chain->released = chain->current;
        mark_used(*chain);
        return XR_SUCCESS;
    }

    FAKE(WaitFrame)(XrSession, const XrFrameWaitInfo*, XrFrameState* out) {
        if (!rt.begun) {
            return violation("wait frame before the session begins");
        }
        if (rt.waited) {
            return violation("two waits without a begin");
        }
        rt.waited = true;
        ++rt.frames;
        out->predictedDisplayTime = static_cast<XrTime>(rt.frames) * 11111111;
        out->predictedDisplayPeriod = 11111111;
        out->shouldRender = XR_TRUE;
        return XR_SUCCESS;
    }

    FAKE(BeginFrame)(XrSession, const XrFrameBeginInfo*) {
        if (!rt.waited || rt.in_frame) {
            return violation("begin frame");
        }
        rt.waited = false;
        rt.in_frame = true;
        return XR_SUCCESS;
    }

    FAKE(EndFrame)(XrSession, const XrFrameEndInfo* info) {
        if (!rt.in_frame) {
            return violation("end frame without begin");
        }
        rt.in_frame = false;
        // Frames go on while the program loads: a second without one is what a runtime takes for a program that hangs.
        const auto now = std::chrono::steady_clock::now();
        if (rt.ended != std::chrono::steady_clock::time_point{}) {
            const auto gap = std::chrono::duration_cast<std::chrono::milliseconds>(now - rt.ended).count();
            if (gap > 1000) {
                say("long gap between frames, ms and frame", gap, static_cast<long long>(rt.frames));
            }
        }
        rt.ended = now;
        const bool dumped = rt.frames == 100u || rt.frames == 250u;
        if (info->layerCount == 1u) {
            const auto* layer = reinterpret_cast<const XrCompositionLayerProjection*>(info->layers[0]);
            if (layer->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION || layer->viewCount != 2u) {
                return violation("layer");
            }
            for (std::uint32_t eye = 0; eye < 2u; ++eye) {
                auto* chain = static_cast<Swapchain*>(pointer_of(layer->views[eye].subImage.swapchain));
                if (chain->acquired) {
                    (void)violation("a layer's image still held");
                }
                if (rt.frames % 100u == 1u || dumped) {
                    std::fprintf(stderr, "[xr-fake] frame %llu eye %u fov %.1f %.1f yaw %.3f x %.4f size %u %u\n",
                                 static_cast<unsigned long long>(rt.frames), eye,
                                 layer->views[eye].fov.angleLeft * 57.29578f, layer->views[eye].fov.angleRight * 57.29578f,
                                 layer->views[eye].pose.orientation.y, layer->views[eye].pose.position.x, chain->width,
                                 chain->height);
                }
                const std::string folder = dump_folder();
                if (dumped && !folder.empty()) {
                    char name[64];
                    std::snprintf(name, sizeof(name), "/xr-eye-%llu-%u.bmp", static_cast<unsigned long long>(rt.frames), eye);
                    dump(*chain, folder + name);
                    rt.ended = std::chrono::steady_clock::now();  // writing the picture is this runtime's time, not a gap of the program's
                }
            }
        }
        if (rt.frames % 100u == 1u) {
            say("frame, layers", static_cast<long long>(rt.frames), info->layerCount);
        }
        return XR_SUCCESS;
    }

    FAKE(GetInstanceProcAddr)(XrInstance, const char* name, PFN_xrVoidFunction* out) {
        struct Entry {
            const char* name;
            PFN_xrVoidFunction function;
        };
#define ENTRY(f) {"xr" #f, reinterpret_cast<PFN_xrVoidFunction>(f)}
        static const Entry entries[] = {
            ENTRY(EnumerateInstanceExtensionProperties), ENTRY(CreateInstance), ENTRY(DestroyInstance),
            ENTRY(GetInstanceProperties), ENTRY(GetSystem), ENTRY(EnumerateViewConfigurationViews),
#if defined(_WIN32)
            ENTRY(GetD3D12GraphicsRequirementsKHR), ENTRY(GetD3D11GraphicsRequirementsKHR),
#endif
            ENTRY(GetVulkanGraphicsRequirementsKHR), ENTRY(GetVulkanGraphicsDeviceKHR), ENTRY(CreateSession),
            ENTRY(GetVulkanInstanceExtensionsKHR), ENTRY(GetVulkanDeviceExtensionsKHR),
            ENTRY(DestroySession), ENTRY(PollEvent), ENTRY(BeginSession), ENTRY(EndSession), ENTRY(CreateReferenceSpace),
            ENTRY(DestroySpace), ENTRY(CreateActionSet), ENTRY(DestroyActionSet), ENTRY(CreateAction), ENTRY(StringToPath),
            ENTRY(SuggestInteractionProfileBindings), ENTRY(AttachSessionActionSets), ENTRY(CreateActionSpace),
            ENTRY(SyncActions), ENTRY(GetActionStateBoolean), ENTRY(GetActionStateFloat), ENTRY(GetActionStateVector2f),
            ENTRY(GetActionStatePose), ENTRY(LocateSpace), ENTRY(LocateViews), ENTRY(ApplyHapticFeedback),
            ENTRY(EnumerateSwapchainFormats), ENTRY(CreateSwapchain), ENTRY(DestroySwapchain), ENTRY(EnumerateSwapchainImages),
            ENTRY(AcquireSwapchainImage), ENTRY(WaitSwapchainImage), ENTRY(ReleaseSwapchainImage), ENTRY(WaitFrame),
            ENTRY(BeginFrame), ENTRY(EndFrame),
        };
        for (const Entry& entry : entries) {
            if (std::strcmp(entry.name, name) == 0) {
                *out = entry.function;
                return XR_SUCCESS;
            }
        }
        *out = nullptr;
        return XR_ERROR_FUNCTION_UNSUPPORTED;
    }
}  // namespace

// The unit test's look at what was said: the lines holding `part`.
extern "C" FAKE_EXPORT int nebula_xr_fake_count(const char* part) {
    int count = 0;
    for (std::size_t at = sLines.find(part); at != std::string::npos; at = sLines.find(part, at + 1u)) {
        ++count;
    }
    return count;
}

extern "C" FAKE_EXPORT XrResult XRAPI_CALL xrNegotiateLoaderRuntimeInterface(const XrNegotiateLoaderInfo* loader,
                                                                                       XrNegotiateRuntimeRequest* request) {
    if (loader == nullptr || request == nullptr || loader->structType != XR_LOADER_INTERFACE_STRUCT_LOADER_INFO ||
        request->structType != XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }
    request->runtimeInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
    request->runtimeApiVersion = XR_MAKE_VERSION(1, 0, 34);
    request->getInstanceProcAddr = GetInstanceProcAddr;
    return XR_SUCCESS;
}
