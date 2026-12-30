// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only

#include "display_window_win32.h"

#include "galaxy/render/vk/vk_context.h"

#include <d3d11_1.h>
#include <dxgi1_5.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>

namespace galaxy::render::vk {

using Microsoft::WRL::ComPtr;

struct WindowDevice {
    ComPtr<IDXGIFactory2> factory;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    bool tearing = false;

    // The device on the renderer's card, made at the first window and again after it was lost.
    bool ready() {
        if (device && device->GetDeviceRemovedReason() == S_OK) {
            return true;
        }
        context.Reset();
        device.Reset();
        factory.Reset();
        const std::uint64_t luid = Context::get().luid();
        ComPtr<IDXGIAdapter1> card;
        HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
        for (UINT i = 0u; SUCCEEDED(hr); ++i) {
            ComPtr<IDXGIAdapter1> next;
            hr = factory->EnumAdapters1(i, &next);
            DXGI_ADAPTER_DESC1 desc{};
            if (SUCCEEDED(hr) && SUCCEEDED(next->GetDesc1(&desc)) && std::memcmp(&desc.AdapterLuid, &luid, sizeof(luid)) == 0) {
                card = next;
                break;
            }
        }
        if (card) {
            const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
            hr = D3D11CreateDevice(card.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 2u,
                                   D3D11_SDK_VERSION, &device, nullptr, &context);
        }
        if (!device) {
            std::fprintf(stderr, "[display] no Direct3D 11 device for the windows (0x%08lX)\n", static_cast<unsigned long>(hr));
            return false;
        }
        ComPtr<IDXGIFactory5> factory5;
        BOOL allowed = FALSE;
        tearing = SUCCEEDED(factory.As(&factory5)) &&
                  SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allowed, sizeof(allowed))) &&
                  allowed == TRUE;
        return true;
    }
};

namespace {

struct Pictures final : WindowPictures {
    VkDevice device = VK_NULL_HANDLE;
    std::array<VkDeviceMemory, kWindowPictures> memory{};
    std::array<ComPtr<ID3D11Texture2D>, kWindowPictures> textures;

    ~Pictures() override {
        for (std::uint32_t i = 0u; i < kWindowPictures; ++i) {
            if (images[i] != VK_NULL_HANDLE) vkDestroyImage(device, images[i], nullptr);
            if (memory[i] != VK_NULL_HANDLE) vkFreeMemory(device, memory[i], nullptr);
        }
    }

    // A Direct3D texture of the size and Vulkan's image of the same memory.
    bool make(std::uint32_t index, ID3D11Device* d3d, std::uint32_t width, std::uint32_t height) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1u;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
        ComPtr<IDXGIResource1> resource;
        HANDLE handle = nullptr;
        HRESULT hr = d3d->CreateTexture2D(&desc, nullptr, &textures[index]);
        if (SUCCEEDED(hr)) hr = textures[index].As(&resource);
        if (SUCCEEDED(hr)) {
            hr = resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &handle);
        }
        if (FAILED(hr)) {
            std::fprintf(stderr, "[display] no shared texture (0x%08lX)\n", static_cast<unsigned long>(hr));
            return false;
        }
        const VkResult result = import(index, handle, width, height);
        CloseHandle(handle);
        if (result != VK_SUCCESS) {
            std::fprintf(stderr, "[display] Vulkan does not take the shared texture (%d)\n", static_cast<int>(result));
        }
        return result == VK_SUCCESS;
    }

private:
    VkResult import(std::uint32_t index, HANDLE handle, std::uint32_t width, std::uint32_t height) {
        constexpr VkExternalMemoryHandleTypeFlagBits kind = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
        const VkPhysicalDevice physical = Context::get().physical_device();
        const auto properties_of = reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
            vkGetDeviceProcAddr(device, "vkGetMemoryWin32HandlePropertiesKHR"));
        VkPhysicalDeviceExternalImageFormatInfo external{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
        external.handleType = kind;
        VkPhysicalDeviceImageFormatInfo2 format{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
        format.pNext = &external;
        format.format = kWindowFormat;
        format.type = VK_IMAGE_TYPE_2D;
        format.tiling = VK_IMAGE_TILING_OPTIMAL;
        format.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        VkExternalImageFormatProperties shares{VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
        VkImageFormatProperties2 has{VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
        has.pNext = &shares;
        VkResult result = vkGetPhysicalDeviceImageFormatProperties2(physical, &format, &has);
        if (result != VK_SUCCESS) {
            return result;
        }
        if (properties_of == nullptr ||
            (shares.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) == 0u) {
            return VK_ERROR_FEATURE_NOT_PRESENT;
        }
        VkExternalMemoryImageCreateInfo shared{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
        shared.handleTypes = kind;
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.pNext = &shared;
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = kWindowFormat;
        info.extent = {width, height, 1u};
        info.mipLevels = info.arrayLayers = 1u;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = format.usage;
        if (result = vkCreateImage(device, &info, nullptr, &images[index]); result != VK_SUCCESS) {
            return result;
        }
        VkMemoryRequirements needs{};
        vkGetImageMemoryRequirements(device, images[index], &needs);
        VkMemoryWin32HandlePropertiesKHR of{VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
        if (result = properties_of(device, kind, handle, &of); result != VK_SUCCESS) {
            return result;
        }
        VkPhysicalDeviceMemoryProperties types{};
        vkGetPhysicalDeviceMemoryProperties(physical, &types);
        const std::uint32_t fits = needs.memoryTypeBits & of.memoryTypeBits;
        std::uint32_t type = 0u;
        while (type < types.memoryTypeCount && ((fits >> type) & 1u) == 0u) {
            ++type;
        }
        if (type == types.memoryTypeCount) {
            return VK_ERROR_FEATURE_NOT_PRESENT;
        }
        VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        dedicated.image = images[index];
        VkImportMemoryWin32HandleInfoKHR from{VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
        from.pNext = &dedicated;
        from.handleType = kind;
        from.handle = handle;
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.pNext = &from;
        allocate.allocationSize = needs.size;
        allocate.memoryTypeIndex = type;
        if (result = vkAllocateMemory(device, &allocate, nullptr, &memory[index]); result != VK_SUCCESS) {
            return result;
        }
        return vkBindImageMemory(device, images[index], memory[index], 0u);
    }
};

class Presenter final : public WindowPresenter {
public:
    Presenter(const WindowDevice& device, HWND window) : device_(device), window_(window) {}
    ~Presenter() override {
        chain_.Reset();
        // A flip chain goes only once the context lets go of it, and a window takes no second one before that.
        device_.context->Flush();
    }

    std::shared_ptr<WindowPictures> pictures(std::uint32_t width, std::uint32_t height) override {
        HRESULT hr = S_OK;
        if (chain_) {
            hr = chain_->ResizeBuffers(kWindowPictures, width, height, DXGI_FORMAT_R8G8B8A8_UNORM, flags());
        } else {
            DXGI_SWAP_CHAIN_DESC1 desc{};
            desc.BufferCount = kWindowPictures;
            desc.Width = width;
            desc.Height = height;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            desc.SampleDesc.Count = 1u;
            desc.Scaling = DXGI_SCALING_STRETCH;
            desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
            desc.Flags = flags();
            hr = device_.factory->CreateSwapChainForHwnd(device_.device.Get(), window_, &desc, nullptr, nullptr, &chain_);
            // Alt+Enter is the game's, never this window's into an exclusive full screen.
            (void)device_.factory->MakeWindowAssociation(window_, DXGI_MWA_NO_WINDOW_CHANGES | DXGI_MWA_NO_ALT_ENTER);
        }
        if (FAILED(hr)) {
            std::fprintf(stderr, "[display] no swap chain for a window (0x%08lX)\n", static_cast<unsigned long>(hr));
            return nullptr;
        }
        auto made = std::make_shared<Pictures>();
        made->device = Context::get().device();
        for (std::uint32_t i = 0u; i < kWindowPictures; ++i) {
            if (!made->make(i, device_.device.Get(), width, height)) {
                return nullptr;
            }
        }
        return made;
    }

    void show(WindowPictures& pictures, std::uint32_t index, VkSemaphore drawn, std::uint64_t value) override {
        VkSemaphoreWaitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
        wait.semaphoreCount = 1u;
        wait.pSemaphores = &drawn;
        wait.pValues = &value;
        const auto waits = vkWaitSemaphores != nullptr ? vkWaitSemaphores : vkWaitSemaphoresKHR;
        if (waits(Context::get().device(), &wait, 2'000'000'000ull) != VK_SUCCESS) {
            failed_.store(true, std::memory_order_release);  // the picture stays busy: the card may still draw it
            return;
        }
        ID3D11DeviceContext* const context = device_.context.Get();
        ComPtr<ID3D11Texture2D> buffer;
        HRESULT hr = chain_->GetBuffer(0u, IID_PPV_ARGS(&buffer));
        if (SUCCEEDED(hr)) {
            context->CopyResource(buffer.Get(), static_cast<Pictures&>(pictures).textures[index].Get());
            ComPtr<ID3D11Query> copied;
            const D3D11_QUERY_DESC event{D3D11_QUERY_EVENT, 0u};
            if (SUCCEEDED(device_.device->CreateQuery(&event, &copied))) {
                context->End(copied.Get());
            }
            hr = chain_->Present(0u, DXGI_PRESENT_DO_NOT_WAIT | (device_.tearing ? DXGI_PRESENT_ALLOW_TEARING : 0u));
            context->Flush();
            // Vulkan draws into the picture again after the copy.
            for (int turn = 0; copied && turn < 200 && context->GetData(copied.Get(), nullptr, 0u, 0u) == S_FALSE; ++turn) {
                Sleep(turn < 20 ? 0u : 1u);
            }
        }
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG) {
            failed_.store(true, std::memory_order_release);
        }
        pictures.busy[index].store(false, std::memory_order_release);
    }

private:
    [[nodiscard]] UINT flags() const noexcept { return device_.tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u; }

    const WindowDevice device_;  // its own references: a lost device is replaced for the windows opened next
    HWND window_ = nullptr;
    ComPtr<IDXGISwapChain1> chain_;
};

}  // namespace

std::shared_ptr<WindowDevice> window_device() {
    return std::make_shared<WindowDevice>();
}

bool windows_through_dxgi() {
    const Context& context = Context::get();
    return context.timeline_semaphores() && context.luid() != 0u &&
           vkGetDeviceProcAddr(context.device(), "vkGetMemoryWin32HandlePropertiesKHR") != nullptr;
}

std::shared_ptr<WindowPresenter> WindowPresenter::open(const std::shared_ptr<WindowDevice>& device, void* window) {
    if (IsWindow(static_cast<HWND>(window)) == FALSE || !device->ready()) {
        return nullptr;
    }
    return std::make_shared<Presenter>(*device, static_cast<HWND>(window));
}

}  // namespace galaxy::render::vk
