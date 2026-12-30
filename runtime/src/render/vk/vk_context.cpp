// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The shared Vulkan device, its submissions and deferred destruction (vk_context.h).
#include "galaxy/thread_wait.h"
#include "galaxy/render/vk/vk_context.h"
#include "../core/restore_threads.h"
#include "galaxy/path_text.h"
#include "galaxy/benchmark.h"
#include "galaxy/launch_args.h"
#include "galaxy/render/gpu_drains.h"
#include "galaxy/render/xr_bridge.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/release_worker.h"
#include "galaxy/render/renderer_choice.h"
#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/rt/rt_shaders.h"
#include "galaxy/runtime_settings.h"

#include "galaxy/render/vk/temporal_upscaler_vk.h"
#if defined(_WIN32)
#include "galaxy/render/xess_library.h"
#include "galaxy/render/vk/streamline_vk.h"
#include "galaxy/render/vk/vk_layers.h"
#endif

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#include "galaxy/windows_later.h"
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <xess/xess_vk.h>
#endif

#include "galaxy/render/gpu_types.h"

#include <vk_mem_alloc.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <utility>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <mutex>
#include <set>

#include <string>
#include <thread>

#if !defined(_WIN32)
#include <time.h>
#endif

#if defined(NEBULA_ADRENOTOOLS)
#include <adrenotools/driver.h>
#include <dlfcn.h>
#endif

namespace galaxy::render::vk {

namespace {
std::array<std::atomic<std::int64_t>, static_cast<unsigned>(DriverCall::Count)> g_driver_cpu{};
void count_pass_commands() noexcept;  // below: --diagnostics gpu-passes
void count_drains() noexcept;         // below: GPU drains in play
}  // namespace

std::int64_t thread_cpu_ns() noexcept {
#if defined(_WIN32)
    return 0;
#else
    timespec now{};
    return clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now) == 0 ? std::int64_t{now.tv_sec} * 1000000000 + now.tv_nsec : 0;
#endif
}

void note_driver_cpu(DriverCall call, std::int64_t ns) noexcept {
    g_driver_cpu[static_cast<unsigned>(call)].fetch_add(ns, std::memory_order_relaxed);
}

std::array<std::int64_t, static_cast<unsigned>(DriverCall::Count)> take_driver_cpu() noexcept {
    std::array<std::int64_t, static_cast<unsigned>(DriverCall::Count)> taken{};
    for (unsigned i = 0; i < taken.size(); ++i) {
        taken[i] = g_driver_cpu[i].exchange(0, std::memory_order_relaxed);
    }
    return taken;
}

void check(VkResult result, const char* what) {
    if (result < VK_SUCCESS) {
        if (result == VK_ERROR_DEVICE_LOST) {
            Context::get().report_device_fault(what);
        }
        throw std::runtime_error(std::string("[vulkan] ") + what + " failed: VkResult " + std::to_string(result));
    }
}

namespace {

VKAPI_ATTR VkBool32 VKAPI_CALL debug_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                             VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* data,
                                             void*) {
    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT && data != nullptr && data->pMessage != nullptr) {
        // The tags the gate's validate lane counts, as Direct3D's [D3D12-LIVE-ERR] / [D3D12-LIVE-WARN]: the layer's message id
        // (its VUID), then the message.
        const bool error = severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        std::fprintf(stderr, "[%s] id %s: %s\n", error ? "VK-LIVE-ERR" : "VK-LIVE-WARN",
                     data->pMessageIdName != nullptr ? data->pMessageIdName : "none", data->pMessage);
    }
    return VK_FALSE;
}

bool has_layer(const char* name) {
    std::uint32_t count = 0;
    vkEnumerateInstanceLayerProperties(&count, nullptr);
    std::vector<VkLayerProperties> layers(count);
    vkEnumerateInstanceLayerProperties(&count, layers.data());
    return std::any_of(layers.begin(), layers.end(),
                       [name](const VkLayerProperties& layer) { return std::strcmp(layer.layerName, name) == 0; });
}

// --diagnostics vk10-min: of the extensions only those the Vulkan 1.0 path needs (an Android 8 phone's driver may list
// no more); every other one reads as missing, so each feature takes its fallback. The debug messenger stays (it reports,
// it changes nothing drawn), and a portability device's extension stays (it must be enabled where it is listed).
bool vulkan_10_min() {
    return ::galaxy::diagnosing(::galaxy::kDiagnoseVulkan10Min);
}

bool kept_at_vulkan_10_min(const char* name) {
    for (const char* kept : {VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME, VK_EXT_DEBUG_UTILS_EXTENSION_NAME,
                             VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_MAINTENANCE1_EXTENSION_NAME, "VK_KHR_portability_subset"}) {
        if (std::strcmp(name, kept) == 0) {
            return true;
        }
    }
    return false;
}

bool has_instance_extension(const char* name) {
    if (vulkan_10_min() && !kept_at_vulkan_10_min(name)) {
        return false;
    }
    std::uint32_t count = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> extensions(count);
    vkEnumerateInstanceExtensionProperties(nullptr, &count, extensions.data());
    return std::any_of(extensions.begin(), extensions.end(), [name](const VkExtensionProperties& extension) {
        return std::strcmp(extension.extensionName, name) == 0;
    });
}

#if defined(_WIN32)
// The PCI subsystem id of the DXGI adapter with this LUID: Vulkan does not report it, and gpu_identity names it. 0
// when none matches.
std::uint32_t dxgi_subsystem(std::uint64_t luid) {
    if (luid == 0u) {
        return 0u;
    }
    const HMODULE module = ::galaxy::win::load_system_library(L"dxgi.dll");
    using Create = HRESULT(WINAPI*)(REFIID, void**);
    const auto create = module != nullptr ? reinterpret_cast<Create>(GetProcAddress(module, "CreateDXGIFactory1")) : nullptr;
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (create == nullptr || FAILED(create(IID_PPV_ARGS(&factory)))) {
        return 0u;
    }
    for (UINT index = 0u;; ++index) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(index, &adapter) == DXGI_ERROR_NOT_FOUND) {
            return 0u;
        }
        DXGI_ADAPTER_DESC1 description{};
        std::uint64_t adapter_luid = 0u;
        if (SUCCEEDED(adapter->GetDesc1(&description))) {
            static_assert(sizeof(description.AdapterLuid) == sizeof(adapter_luid));
            std::memcpy(&adapter_luid, &description.AdapterLuid, sizeof(adapter_luid));
            if (adapter_luid == luid) {
                return description.SubSysId;
            }
        }
    }
}
// Each adapter's place in Windows' order for performance (IDXGIFactory6::EnumAdapterByGpuPreference with
// DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE: external GPUs, then discrete, then integrated, and the player's choice in
// Windows' graphics settings), by LUID, so Vulkan takes the GPU Direct3D takes. Empty where DXGI 1.6 is missing.
std::vector<std::uint64_t> dxgi_performance_order() {
    std::vector<std::uint64_t> order;
    const HMODULE module = ::galaxy::win::load_system_library(L"dxgi.dll");
    using Create = HRESULT(WINAPI*)(REFIID, void**);
    const auto create = module != nullptr ? reinterpret_cast<Create>(GetProcAddress(module, "CreateDXGIFactory1")) : nullptr;
    Microsoft::WRL::ComPtr<IDXGIFactory6> factory;
    if (create == nullptr || FAILED(create(IID_PPV_ARGS(&factory)))) {
        return order;
    }
    for (UINT index = 0u;; ++index) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)))) {
            return order;
        }
        DXGI_ADAPTER_DESC1 description{};
        std::uint64_t luid = 0u;
        if (SUCCEEDED(adapter->GetDesc1(&description)) && (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0u) {
            std::memcpy(&luid, &description.AdapterLuid, sizeof(luid));
            order.push_back(luid);
        }
    }
}
#endif

#if defined(_WIN32)
// The Vulkan driver of the DXGI adapter with this LUID: the manifest its adapter key names ("VulkanDriverName", as the
// Vulkan loader reads it), its file name alone; empty when it names none (a display-only adapter, a software one).
// Drivers write the value as REG_MULTI_SZ or as REG_SZ (NVIDIA's and AMD's on the test PC: REG_SZ), and the kernel
// refuses a query of the other type (STATUS_INVALID_PARAMETER), so each type is asked in turn.
std::wstring adapter_vulkan_driver(std::uint64_t luid) {
    const HMODULE gdi = luid != 0u ? ::galaxy::win::load_system_library(L"gdi32.dll") : nullptr;
    const auto open = gdi != nullptr ? reinterpret_cast<decltype(&D3DKMTOpenAdapterFromLuid)>(GetProcAddress(gdi, "D3DKMTOpenAdapterFromLuid")) : nullptr;
    const auto query = gdi != nullptr ? reinterpret_cast<decltype(&D3DKMTQueryAdapterInfo)>(GetProcAddress(gdi, "D3DKMTQueryAdapterInfo")) : nullptr;
    const auto close = gdi != nullptr ? reinterpret_cast<decltype(&D3DKMTCloseAdapter)>(GetProcAddress(gdi, "D3DKMTCloseAdapter")) : nullptr;
    if (open == nullptr || query == nullptr || close == nullptr) {
        return {};
    }
    D3DKMT_OPENADAPTERFROMLUID opened{};
    static_assert(sizeof(opened.AdapterLuid) == sizeof(luid));
    std::memcpy(&opened.AdapterLuid, &luid, sizeof(luid));
    if (open(&opened) != 0) {
        return {};
    }
    const auto ask = [&](ULONG type) {
        std::wstring named;
        std::vector<std::uint64_t> buffer((sizeof(D3DDDI_QUERYREGISTRY_INFO) + 7u) / 8u);
        for (int attempt = 0; attempt < 2; ++attempt) {
            auto* const info = reinterpret_cast<D3DDDI_QUERYREGISTRY_INFO*>(buffer.data());
            std::memset(info, 0, buffer.size() * 8u);
            info->QueryType = D3DDDI_QUERYREGISTRY_ADAPTERKEY;
            info->QueryFlags.TranslatePath = 1u;
            info->ValueType = type;
            wcscpy_s(info->ValueName, L"VulkanDriverName");
            D3DKMT_QUERYADAPTERINFO asked{};
            asked.hAdapter = opened.hAdapter;
            asked.Type = KMTQAITYPE_QUERYREGISTRY;
            asked.pPrivateDriverData = info;
            asked.PrivateDriverDataSize = static_cast<UINT>(buffer.size() * 8u);
            if (query(&asked) != 0) {
                break;
            }
            if (info->Status == D3DDDI_QUERYREGISTRY_STATUS_BUFFER_OVERFLOW && attempt == 0) {
                buffer.resize((sizeof(D3DDDI_QUERYREGISTRY_INFO) + info->OutputValueSize + 7u) / 8u);
                continue;
            }
            if (info->Status == D3DDDI_QUERYREGISTRY_STATUS_SUCCESS) {
                named.assign(info->OutputString, wcsnlen(info->OutputString, info->OutputValueSize / sizeof(WCHAR)));
            }
            break;
        }
        return named;
    };
    std::wstring manifest = ask(REG_MULTI_SZ);
    if (manifest.empty()) {
        manifest = ask(REG_SZ);
    }
    D3DKMT_CLOSEADAPTER closed{};
    closed.hAdapter = opened.hAdapter;
    close(&closed);
    return manifest.empty() ? std::wstring{} : std::filesystem::path(manifest).filename().wstring();
}

// Every DXGI adapter with a Vulkan driver, by Nebula Settings' name for it and its own (for the GRAPHICS CARD choice when
// the loader starts one driver alone), with its driver's file name and LUID.
struct DriverAdapter {
    std::string identity;
    std::string name;
    std::wstring driver;
    std::uint64_t luid = 0u;
};
std::vector<DriverAdapter> dxgi_driver_adapters() {
    std::vector<DriverAdapter> found;
    const HMODULE module = ::galaxy::win::load_system_library(L"dxgi.dll");
    using Create = HRESULT(WINAPI*)(REFIID, void**);
    const auto create = module != nullptr ? reinterpret_cast<Create>(GetProcAddress(module, "CreateDXGIFactory1")) : nullptr;
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (create == nullptr || FAILED(create(IID_PPV_ARGS(&factory)))) {
        return found;
    }
    for (UINT index = 0u;; ++index) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(index, &adapter) == DXGI_ERROR_NOT_FOUND) {
            return found;
        }
        DXGI_ADAPTER_DESC1 description{};
        if (FAILED(adapter->GetDesc1(&description)) || (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0u) {
            continue;
        }
        DriverAdapter a;
        std::memcpy(&a.luid, &description.AdapterLuid, sizeof(a.luid));
        a.driver = adapter_vulkan_driver(a.luid);
        if (a.driver.empty()) {
            continue;
        }
        a.identity = render::gpu_identity(description.VendorId, description.DeviceId, description.SubSysId);
        char name[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, description.Description, -1, name, static_cast<int>(sizeof(name) - 1u), nullptr, nullptr);
        a.name = name;
        found.push_back(std::move(a));
    }
}

// The loader started with the rendering adapter's driver alone (select_rendering_driver).
bool s_driver_selected = false;

// The Vulkan loader starts every installed driver at the first instance call, and a driver's start-up can end the
// process: AMD's (its hook amdihk64, started by amdvlk64 as the loader negotiates with it) fast-fails when the exe's
// folder is about 174 characters or more, so on a PC with an AMD integrated GPU beside another card the Vulkan
// renderer closed at start with no word (RTQA-019). The loader starts here only the driver of the adapter that renders:
// the one chosen in Nebula Settings, else Windows' first for performance (as the device ranking takes it), by the
// manifest its adapter key names (VK_LOADER_DRIVERS_SELECT, read by the loader at its first instance call). A driver
// choice already made in the environment (the loader's own variables) stands.
void select_rendering_driver(const std::string& chosen_gpu) {
    for (const wchar_t* name : {L"VK_LOADER_DRIVERS_SELECT", L"VK_LOADER_DRIVERS_DISABLE", L"VK_DRIVER_FILES", L"VK_ICD_FILENAMES",
                                L"VK_ADD_DRIVER_FILES"}) {
        if (GetEnvironmentVariableW(name, nullptr, 0u) != 0u) {
            return;
        }
    }
    const std::vector<DriverAdapter> adapters = dxgi_driver_adapters();
    const DriverAdapter* pick = nullptr;
    for (const DriverAdapter& a : adapters) {
        if (!chosen_gpu.empty() && a.identity == chosen_gpu) {
            pick = &a;
        }
    }
    const std::vector<std::uint64_t> order = dxgi_performance_order();
    for (std::size_t i = 0; pick == nullptr && i < order.size(); ++i) {
        for (const DriverAdapter& a : adapters) {
            if (pick == nullptr && a.luid == order[i]) {
                pick = &a;
            }
        }
    }
    std::size_t others = 0u;
    for (const DriverAdapter& a : adapters) {
        others += pick != nullptr && a.driver != pick->driver ? 1u : 0u;
    }
    if (pick == nullptr || others == 0u) {
        return;
    }
    if (SetEnvironmentVariableW(L"VK_LOADER_DRIVERS_SELECT", pick->driver.c_str()) != 0) {
        s_driver_selected = true;
        std::fprintf(stderr, "[vulkan] drivers: %ls alone, the driver of %s (%zu other adapter driver(s) not started)\n",
                     pick->driver.c_str(), pick->name.c_str(), others);
    }
}
#endif

// A device as Nebula Settings names it.
struct Adapter {
    std::string identity;  // gpu_identity
    std::uint32_t subsys = 0u;
    std::uint64_t luid = 0u;  // 0: the driver gives none
};

Adapter adapter_of(VkPhysicalDevice device) {
    VkPhysicalDeviceProperties core{};
    vkGetPhysicalDeviceProperties(device, &core);
    Adapter adapter;
    // Not on a Vulkan 1.0 loader's instance, whose 1.1 commands are absent (only Android 8 and older have one).
    if (core.apiVersion >= VK_API_VERSION_1_1 && vkGetPhysicalDeviceProperties2 != nullptr) {
        VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id};
        vkGetPhysicalDeviceProperties2(device, &properties);
        if (id.deviceLUIDValid == VK_TRUE) {
            static_assert(VK_LUID_SIZE == sizeof(adapter.luid));
            std::memcpy(&adapter.luid, id.deviceLUID, sizeof(adapter.luid));
        }
    }
#if defined(_WIN32)
    adapter.subsys = dxgi_subsystem(adapter.luid);
#endif
    adapter.identity = render::gpu_identity(core.vendorID, core.deviceID, adapter.subsys);
    return adapter;
}

bool has_device_extension(VkPhysicalDevice device, const char* name) {
    if (vulkan_10_min() && !kept_at_vulkan_10_min(name)) {
        return false;
    }
    std::uint32_t count = 0;
    vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> extensions(count);
    vkEnumerateDeviceExtensionProperties(device, nullptr, &count, extensions.data());
    return std::any_of(extensions.begin(), extensions.end(), [name](const VkExtensionProperties& extension) {
        return std::strcmp(extension.extensionName, name) == 0;
    });
}

// Set once load_vulkan opened the imported driver.
bool s_imported_driver = false;

// The Vulkan loader: the system's, or on Android (arm64, Adreno) the driver the player imported (launch_args
// gpu_driver): libadrenotools opens the system's libvulkan.so in a linker namespace of its own whose driver is the
// package's library, and volk starts from that loader's vkGetInstanceProcAddr. A driver that does not open leaves the
// system's, said in the log; its "starting" file stays (RendererVk removes it only at a frame the imported driver
// showed), so the launcher tells the player and selects the system driver again.
VkResult load_vulkan() {
    if (galaxy::rt_diagnosing(galaxy::kRtDiagnoseColdPipelines)) {
        // The driver reads these as it loads, for this process alone: its disk cache is neither read nor written.
#if defined(_WIN32)
        SetEnvironmentVariableW(L"__GL_SHADER_DISK_CACHE", L"0");
        _putenv_s("__GL_SHADER_DISK_CACHE", "0");
#else
        setenv("__GL_SHADER_DISK_CACHE", "0", 1);
        setenv("MESA_SHADER_CACHE_DISABLE", "true", 1);
#endif
    }
#if defined(NEBULA_ADRENOTOOLS)
    const LaunchArgs& args = launch_args();
    if (!args.gpu_driver.empty() && !args.gpu_driver_library.empty() && !args.gpu_driver_hooks.empty()) {
        const std::string folder = galaxy::path_text(args.gpu_driver) + "/";
        void* vulkan = adrenotools_open_libvulkan(RTLD_NOW | RTLD_LOCAL, ADRENOTOOLS_DRIVER_CUSTOM, nullptr,
                                                  args.gpu_driver_hooks.c_str(), folder.c_str(),
                                                  args.gpu_driver_library.c_str(), nullptr, nullptr);
        const auto get_instance_proc_addr =
            vulkan != nullptr ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(vulkan, "vkGetInstanceProcAddr")) : nullptr;
        if (get_instance_proc_addr != nullptr) {
            volkInitializeCustom(get_instance_proc_addr);
            s_imported_driver = true;
            std::fprintf(stderr, "[vulkan] driver %s from %s\n", args.gpu_driver_library.c_str(), folder.c_str());
            return VK_SUCCESS;
        }
        if (vulkan != nullptr) {
            dlclose(vulkan);
        }
        std::fprintf(stderr, "[vulkan] the imported driver %s did not open; the system driver runs\n",
                     args.gpu_driver_library.c_str());
    }
#endif
    return volkInitialize();
}

}  // namespace

bool imported_driver_loaded() noexcept {
    return s_imported_driver;
}

Texture::~Texture() {
    Context& context = Context::get();
    if (!context.ready()) {
        return;
    }
    const VkDevice device = context.device();
    VmaAllocator_T* const allocator = context.allocator();
    const VkImage image_handle = image;
    VmaAllocation_T* const allocation_handle = allocation;
    const VkImageView views[2] = {view, target_view};
    const VkFramebuffer framebuffers[2] = {framebuffer, scene_framebuffer};
    context.defer([=] {
        for (const VkFramebuffer f : framebuffers) {
            if (f != VK_NULL_HANDLE) {
                vkDestroyFramebuffer(device, f, nullptr);
            }
        }
        for (const VkImageView v : views) {
            if (v != VK_NULL_HANDLE) {
                vkDestroyImageView(device, v, nullptr);
            }
        }
        if (image_handle != VK_NULL_HANDLE) {
            vmaDestroyImage(allocator, image_handle, allocation_handle);
        }
    }, true);
}

Buffer::~Buffer() {
    Context& context = Context::get();
    if (!context.ready() || buffer == VK_NULL_HANDLE) {
        return;
    }
    VmaAllocator_T* const allocator = context.allocator();
    const VkBuffer buffer_handle = buffer;
    VmaAllocation_T* const allocation_handle = allocation;
    const std::uint64_t address_base = address;
    Context* const owner = &context;
    context.defer([=] {
        owner->release_address(address_base);
        vmaDestroyBuffer(allocator, buffer_handle, allocation_handle);
    }, true);
}

Context& Context::get() noexcept {
    static Context context;
    return context;
}

bool Context::initialize(const std::string& chosen_gpu, bool validation,
                         std::vector<const char*> instance_extensions,
                         const std::function<VkSurfaceKHR(VkInstance)>& create_surface, VkSurfaceKHR* surface) {
    if (device_ != VK_NULL_HANDLE) {
        return true;
    }
    const struct LetGo {  // a lost device goes now, whether or not this one was made
        Context& context;
        ~LetGo() { context.let_retired_go(); }
    } let_go{*this};
    failure_.clear();
#if defined(_WIN32)
    turn_off_unstable_layers();  // before the loader's first call, which reads the layers' variables
    if (!::galaxy::launch_args().software_device) {
        select_rendering_driver(chosen_gpu);
    }
#endif
    if (load_vulkan() != VK_SUCCESS) {
        std::fprintf(stderr, "[vulkan] no Vulkan loader\n");
        if (::galaxy::launch_args().software_device) {
            // No loader, so no software device either: said at the start, and no other renderer is tried in its place.
            std::printf("%s\n", software_device_missing_line(RendererKind::kVulkan).c_str());
            failure_ = "no Vulkan driver";
            return false;
        }
        note_no_device();
        failure_ = "no Vulkan driver";
        return false;
    }
    std::vector<const char*> layers;
    if (validation && has_layer("VK_LAYER_KHRONOS_validation")) {
        layers.push_back("VK_LAYER_KHRONOS_validation");
    }
    // Object names, pass labels and the validation messages only with the validation layer or RenderDoc's capture layer
    // present: a name is a driver call per object, and the Android emulator's driver crashes on them.
    const bool debug_utils = (!layers.empty() || has_layer("VK_LAYER_RENDERDOC_Capture")) &&
                             has_instance_extension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (debug_utils) {
        instance_extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    }
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "Nebula";
    app.pEngineName = "Nebula";
    // FSR 3's shaders are SPIR-V 1.5: a Vulkan 1.2 instance where the loader has it. A 1.3 loader gets a 1.3 instance, so
    // a 1.3 device takes synchronization2 as core Vulkan (no extension).
    // A loader without vkEnumerateInstanceVersion is Vulkan 1.0, and refuses an instance that asks for more.
    std::uint32_t loader_version = VK_API_VERSION_1_0;
    if (vkEnumerateInstanceVersion != nullptr) {
        (void)vkEnumerateInstanceVersion(&loader_version);
    }
    app.apiVersion = loader_version >= VK_API_VERSION_1_3                    ? VK_API_VERSION_1_3
                     : fsr3_compiled() && loader_version >= VK_API_VERSION_1_2 ? VK_API_VERSION_1_2
                     : loader_version >= VK_API_VERSION_1_1                    ? VK_API_VERSION_1_1
                                                                               : VK_API_VERSION_1_0;
    // The physical-device queries of Vulkan 1.1 for a device of Vulkan 1.0 (core commands of a version serve only a device of
    // that version): the extension they were promoted from, wherever the loader lists it.
    const bool properties2_extension = has_instance_extension(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
    if (properties2_extension &&
        std::none_of(instance_extensions.begin(), instance_extensions.end(), [](const char* have) {
            return std::strcmp(have, VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME) == 0;
        })) {
        instance_extensions.push_back(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
    }
#if defined(_WIN32)
    // DLSS: what Streamline needs of the instance, where its files and an RTX adapter are here.
    bool streamline = !vulkan_10_min() && streamline_vk::start();
    if (streamline) {
        for (const char* name : streamline_vk::needs().instance_extensions) {
            streamline = streamline && has_instance_extension(name);
        }
    }
    if (streamline) {
        for (const char* name : streamline_vk::needs().instance_extensions) {
            if (std::none_of(instance_extensions.begin(), instance_extensions.end(),
                             [&](const char* have) { return std::strcmp(have, name) == 0; })) {
                instance_extensions.push_back(name);
            }
        }
        // Frame generation's features are Vulkan 1.3's.
        app.apiVersion = std::max(app.apiVersion, streamline_vk::needs().frame_generation && loader_version >= VK_API_VERSION_1_3
                                                      ? VK_API_VERSION_1_3
                                                      : VK_API_VERSION_1_2);
    }
#endif
#if defined(_WIN32)
    // XeSS's instance needs, where its library is here.
    if (const auto required = vulkan_10_min() ? nullptr
                              : xess_library::get<decltype(xessVKGetRequiredInstanceExtensions)>("xessVKGetRequiredInstanceExtensions")) {
        std::uint32_t count = 0u;
        const char* const* names = nullptr;
        std::uint32_t version = 0u;
        if (required(&count, &names, &version) == XESS_RESULT_SUCCESS) {
            for (std::uint32_t i = 0u; i < count; ++i) {
                if (std::none_of(instance_extensions.begin(), instance_extensions.end(),
                                 [&](const char* have) { return std::strcmp(have, names[i]) == 0; })) {
                    instance_extensions.push_back(names[i]);
                }
            }
            app.apiVersion = std::max(app.apiVersion, version);
            xess_instance_ready_ = true;
        }
    }
#endif
    // --diagnostics vk10-min: the instance an Android 8 phone's loader gives (Vulkan 1.0), whatever this loader offers.
    if (vulkan_10_min()) {
        app.apiVersion = VK_API_VERSION_1_0;
        std::fprintf(stderr, "[vulkan] vk10-min: a Vulkan 1.0 instance, of the extensions only the 1.0 path's\n");
    }
    // Present modes chosen per present (VK_EXT_swapchain_maintenance1, or its KHR form): it needs the surface extension of its
    // own kind and surface capabilities 2 on the instance; the device side is decided with the device.
    if (const char* const surface_maintenance = has_instance_extension("VK_KHR_surface_maintenance1") ? "VK_KHR_surface_maintenance1"
                                                : has_instance_extension("VK_EXT_surface_maintenance1") ? "VK_EXT_surface_maintenance1"
                                                                                                         : nullptr;
        surface_maintenance != nullptr && has_instance_extension(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME)) {
        for (const char* name : {surface_maintenance, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME}) {
            if (std::none_of(instance_extensions.begin(), instance_extensions.end(),
                             [&](const char* have) { return std::strcmp(have, name) == 0; })) {
                instance_extensions.push_back(name);
            }
        }
        surface_maintenance_khr_ = std::strcmp(surface_maintenance, "VK_KHR_surface_maintenance1") == 0;
        surface_maintenance_ = true;
    }
    // Surface capabilities 2 wherever the instance has it: present timing's surface queries (create_swapchain) need it.
    if (has_instance_extension(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME)) {
        if (std::none_of(instance_extensions.begin(), instance_extensions.end(), [](const char* have) {
                return std::strcmp(have, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME) == 0;
            })) {
            instance_extensions.push_back(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
        }
        surface_capabilities2_ = true;
    }
    // The surface's HDR formats (HDR10 ST 2084, scRGB) are listed only with this on the instance.
    if (has_instance_extension(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME)) {
        if (std::none_of(instance_extensions.begin(), instance_extensions.end(),
                         [&](const char* have) { return std::strcmp(have, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME) == 0; })) {
            instance_extensions.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
        }
        swapchain_colorspace_ = true;
    }
    // What the headset's runtime wants of the instance and the device (svc.xr), asked only when a mod that uses it is on
    // at the start: a name this system does not have is left out, and xr's start says which.
    std::vector<std::string> xr_instance;
    std::vector<std::string> xr_device;
    (void)galaxy::xr::vulkan_extensions(xr_instance, xr_device);
    for (const std::string& name : xr_instance) {
        if (has_instance_extension(name.c_str()) &&
            std::none_of(instance_extensions.begin(), instance_extensions.end(),
                         [&](const char* have) { return name == have; })) {
            instance_extensions.push_back(name.c_str());
        }
    }
    VkInstanceCreateInfo instance_info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instance_info.pApplicationInfo = &app;
    instance_info.enabledExtensionCount = static_cast<std::uint32_t>(instance_extensions.size());
    instance_info.ppEnabledExtensionNames = instance_extensions.data();
    instance_info.enabledLayerCount = static_cast<std::uint32_t>(layers.size());
    instance_info.ppEnabledLayerNames = layers.data();
    const VkResult created = vkCreateInstance(&instance_info, nullptr, &instance_);
    if (created != VK_SUCCESS) {
        // The result says which: no driver (VK_ERROR_INCOMPATIBLE_DRIVER), an extension or a layer missing.
        std::fprintf(stderr, "[vulkan] vkCreateInstance failed: VkResult %d (%u extensions, %u layers asked for)\n",
                     static_cast<int>(created), instance_info.enabledExtensionCount, instance_info.enabledLayerCount);
        return false;
    }
    volkLoadInstance(instance_);
    if (debug_utils && !layers.empty()) {
        VkDebugUtilsMessengerCreateInfoEXT messenger{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        messenger.messageSeverity =
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        messenger.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        messenger.pfnUserCallback = debug_message;
        vkCreateDebugUtilsMessengerEXT(instance_, &messenger, nullptr, &messenger_);
    }
    debug_names_ = debug_utils;
    VkSurfaceKHR window_surface = VK_NULL_HANDLE;
    // Every failure from here leaves no instance, device or surface behind.
    const auto fail = [&](const char* message, bool say = true) {
        if (say) std::fprintf(stderr, "[vulkan] %s\n", message);
        failure_ = message;
        if (window_surface != VK_NULL_HANDLE) {
            if (device_ != VK_NULL_HANDLE) {
                const galaxy::NamedWait waiting("vkDeviceWaitIdle");
                vkDeviceWaitIdle(device_);
            }
            vkDestroySurfaceKHR(instance_, window_surface, nullptr);
            if (surface != nullptr) {
                *surface = VK_NULL_HANDLE;
            }
        }
        shutdown();
        return false;
    };
    if (create_surface) {
        window_surface = create_surface(instance_);
        if (window_surface == VK_NULL_HANDLE) {
            return fail("the window's surface could not be created");
        }
        if (surface != nullptr) {
            *surface = window_surface;
        }
    }

    // The GPU chosen on the System page, else the first discrete device; each needs a graphics queue
    // (that presents to the surface) and the swapchain extension.
    std::uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance_, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count);
    vkEnumeratePhysicalDevices(instance_, &count, devices.data());
    // The automatic order: on Windows, Windows' order for performance (dxgi_performance_order); else and after it, a
    // discrete GPU, then an integrated one, a virtual one, any other, and a software renderer
    // last; among GPUs of one kind the one with the most memory of its own (a laptop's or desktop's stronger GPU),
    // then the driver's order. The GPU chosen in the settings comes before all of them.
    {
        const auto kind_rank = [](VkPhysicalDeviceType type) -> std::uint64_t {
            switch (type) {
                case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return 4u;
                case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 3u;
                case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return 2u;
                case VK_PHYSICAL_DEVICE_TYPE_CPU: return 0u;
                default: return 1u;
            }
        };
        struct Rank {
            bool chosen;
            std::uint64_t windows_place;  // its place in Windows' order for performance; ~0: not in it
            std::uint64_t kind;
            VkDeviceSize own_memory;
        };
#if defined(_WIN32)
        const std::vector<std::uint64_t> windows_order = dxgi_performance_order();
#endif
        std::vector<std::pair<Rank, VkPhysicalDevice>> ranked;
        ranked.reserve(devices.size());
        std::vector<GpuChoice> choices;  // every GPU but a software renderer, for the System page's GRAPHICS CARD choice
        for (const VkPhysicalDevice device : devices) {
            VkPhysicalDeviceProperties properties{};
            vkGetPhysicalDeviceProperties(device, &properties);
            VkPhysicalDeviceMemoryProperties memory{};
            vkGetPhysicalDeviceMemoryProperties(device, &memory);
            VkDeviceSize own = 0u;
            for (std::uint32_t h = 0; h < memory.memoryHeapCount; ++h) {
                if ((memory.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0u) {
                    own = std::max(own, memory.memoryHeaps[h].size);
                }
            }
            const Adapter adapter = adapter_of(device);
            const bool chosen = !chosen_gpu.empty() && adapter.identity == chosen_gpu;
            if (properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU) {
                choices.push_back(GpuChoice{adapter.identity, properties.deviceName});
            }
            std::uint64_t place = ~std::uint64_t{0};
#if defined(_WIN32)
            for (std::size_t i = 0; i < windows_order.size() && adapter.luid != 0u; ++i) {
                if (windows_order[i] == adapter.luid) {
                    place = i;
                    break;
                }
            }
#endif
            ranked.push_back({Rank{chosen, place, kind_rank(properties.deviceType), own}, device});
        }
        std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
            if (a.first.chosen != b.first.chosen) return a.first.chosen;
            if (a.first.windows_place != b.first.windows_place) return a.first.windows_place < b.first.windows_place;
            if (a.first.kind != b.first.kind) return a.first.kind > b.first.kind;
            return a.first.own_memory > b.first.own_memory;
        });
        for (std::size_t i = 0; i < ranked.size(); ++i) {
            devices[i] = ranked[i].second;
        }
#if defined(_WIN32)
        // With the rendering adapter's driver alone started, the other cards are Windows' list of them (the same
        // names: gpu_identity of the PCI ids), so the GRAPHICS CARD choice still offers them.
        if (s_driver_selected) {
            for (const DriverAdapter& a : dxgi_driver_adapters()) {
                if (std::none_of(choices.begin(), choices.end(), [&a](const GpuChoice& c) { return c.identity == a.identity; })) {
                    choices.push_back(GpuChoice{a.identity, a.name});
                }
            }
        }
#endif
        record_gpu_choices(std::move(choices));
    }
    // What the renderer needs of a device (vulkan_refusal): swapchains; Vulkan 1.1, or 1.0 with what Nebula takes from
    // 1.1 as the extensions it came from, the physical-device queries (instance) and VK_KHR_maintenance1 (the viewports'
    // negative height, the transfer bits of format features), the version in use the lower of the instance's and the
    // device's; and a graphics queue that presents. The renderer check judges every card by the same rule.
    RendererRefusal refused = RendererRefusal::kNoDevice;
    for (const VkPhysicalDevice candidate : devices) {
        VkPhysicalDeviceProperties candidate_properties{};
        vkGetPhysicalDeviceProperties(candidate, &candidate_properties);
        // --software-device: only a device of the processor type (renderer_choice.h adapter_allowed).
        if (!adapter_allowed(candidate_properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU, ::galaxy::launch_args().software_device,
                             true)) {
            continue;
        }
        VulkanFacts facts;
        facts.swapchain = has_device_extension(candidate, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        facts.version = std::min(app.apiVersion, candidate_properties.apiVersion);
        facts.properties2 = properties2_extension;
        facts.maintenance1 = has_device_extension(candidate, VK_KHR_MAINTENANCE1_EXTENSION_NAME);
        facts.presenting_queue = true;  // the queue's own search follows
        if (const RendererRefusal refusal = vulkan_refusal(facts); refusal != RendererRefusal::kNone) {
            if (refused != RendererRefusal::kVulkanVersion) refused = refusal;
            continue;
        }
        std::uint32_t families = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &families, nullptr);
        std::vector<VkQueueFamilyProperties> props(families);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &families, props.data());
        // The compute passes (AO, upscalers) are recorded on the same queue: a family with compute too where one presents
        // (the spec promises graphics with compute in some family, not in every graphics family).
        for (const VkQueueFlags wanted_flags : {VkQueueFlags{VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT}, VkQueueFlags{VK_QUEUE_GRAPHICS_BIT}}) {
            for (std::uint32_t i = 0; i < families && physical_ == VK_NULL_HANDLE; ++i) {
                VkBool32 presents = VK_TRUE;
                if (window_surface != VK_NULL_HANDLE &&
                    vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, window_surface, &presents) != VK_SUCCESS) {
                    presents = VK_FALSE;
                }
                if ((props[i].queueFlags & wanted_flags) == wanted_flags && presents == VK_TRUE) {
                    physical_ = candidate;
                    queue_family_ = i;
                    timestamp_valid_bits_ = props[i].timestampValidBits;
                }
            }
        }
        if (physical_ != VK_NULL_HANDLE) {
            break;
        }
        if (refused != RendererRefusal::kVulkanVersion) refused = RendererRefusal::kNoPresentQueue;
    }
    if (physical_ == VK_NULL_HANDLE && ::galaxy::launch_args().software_device) {
        // Said at the start, and no other renderer is tried in its place.
        const std::string missing = software_device_missing_line(RendererKind::kVulkan);
        std::printf("%s\n", missing.c_str());
        return fail(missing.c_str() + std::string("[gpu] ").size(), false);
    }
    if (physical_ == VK_NULL_HANDLE) {
        note_no_device();
        return fail(refused == RendererRefusal::kVulkanVersion
                        ? "the GPU's Vulkan driver is version 1.0 without VK_KHR_maintenance1 or "
                          "VK_KHR_get_physical_device_properties2"
                        : "no device with a graphics queue that presents to the window, and swapchains");
    }
    vkGetPhysicalDeviceProperties(physical_, &properties_);
    device_name_ = properties_.deviceName;
    // Vulkan 1.0 in use (a 1.0 device, or a 1.0 loader's instance): the parts of 1.1 Nebula uses come from the extensions
    // they were promoted from.
    // The version in use: the lower of the instance's and the device's (a device's newer core is not this instance's).
    const std::uint32_t version_in_use = std::min(app.apiVersion, properties_.apiVersion);
    const bool vulkan_1_0 = version_in_use < VK_API_VERSION_1_1;
    if (vulkan_1_0) {
        // Every physical-device query of 1.1 below goes to the extension's command of the same signature (spec, "Extending
        // Physical Device Core Functionality").
        vkGetPhysicalDeviceFeatures2 = vkGetPhysicalDeviceFeatures2KHR;
        vkGetPhysicalDeviceProperties2 = vkGetPhysicalDeviceProperties2KHR;
        vkGetPhysicalDeviceFormatProperties2 = vkGetPhysicalDeviceFormatProperties2KHR;
        vkGetPhysicalDeviceImageFormatProperties2 = vkGetPhysicalDeviceImageFormatProperties2KHR;
        vkGetPhysicalDeviceMemoryProperties2 = vkGetPhysicalDeviceMemoryProperties2KHR;
        vkGetPhysicalDeviceQueueFamilyProperties2 = vkGetPhysicalDeviceQueueFamilyProperties2KHR;
        vkGetPhysicalDeviceSparseImageFormatProperties2 = vkGetPhysicalDeviceSparseImageFormatProperties2KHR;
    }
    {
        Adapter adapter = adapter_of(physical_);
        gpu_id_ = std::move(adapter.identity);
        subsys_id_ = adapter.subsys;
        luid_ = adapter.luid;
    }
    if (!chosen_gpu.empty()) {
        std::printf("[gpu] chosen %s %s\n", chosen_gpu.c_str(),
                    gpu_id_ == chosen_gpu ? "in use" : "not present or unusable; choosing automatically");
    }
    identity_ = identify(physical_, has_device_extension(physical_, VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME));
    quirks_ = quirks_for(identity_);
    VkPhysicalDeviceFeatures available{};
    vkGetPhysicalDeviceFeatures(physical_, &available);
    // A device without a feature (as a phone's may be) is presented on any GPU by the Khronos profiles layer
    // (VK_LAYER_KHRONOS_profiles with a gpuinfo.org profile): each path below follows what the device reports.
    VkPhysicalDeviceFeatures enabled{};
    enabled.sampleRateShading = available.sampleRateShading;
    sample_rate_shading_ = available.sampleRateShading == VK_TRUE;
    enabled.samplerAnisotropy = available.samplerAnisotropy;
    enabled.textureCompressionBC = available.textureCompressionBC;
    enabled.textureCompressionASTC_LDR = available.textureCompressionASTC_LDR;
    enabled.depthClamp = available.depthClamp;
    enabled.independentBlend = available.independentBlend;
    independent_blend_ = available.independentBlend == VK_TRUE;
    // No module of Nebula's own gathers with a run-time offset (FXAA's taps are ConstOffset, EASU's gathers carry none);
    // enabled where offered for a mod's shader that does.
    enabled.shaderImageGatherExtended = available.shaderImageGatherExtended;
    enabled.pipelineStatisticsQuery = available.pipelineStatisticsQuery;
    enabled.shaderStorageImageExtendedFormats = available.shaderStorageImageExtendedFormats;
    storage_extended_formats_ = available.shaderStorageImageExtendedFormats == VK_TRUE;
    // A compute pass may write an image whose format is the image's alone.
    enabled.shaderStorageImageWriteWithoutFormat = available.shaderStorageImageWriteWithoutFormat;
    sampler_anisotropy_ = available.samplerAnisotropy == VK_TRUE;
    bc_textures_ = available.textureCompressionBC == VK_TRUE;
    astc_textures_ = available.textureCompressionASTC_LDR == VK_TRUE;
    pipeline_statistics_ = available.pipelineStatisticsQuery == VK_TRUE;
    // A secondary command buffer run while the frame's statistics query is open (RendererVk's held scene pass).
    enabled.inheritedQueries = available.inheritedQueries;
    enabled.robustBufferAccess = quirks_.robust_buffers ? available.robustBufferAccess : VK_FALSE;
    inherited_queries_ = available.inheritedQueries == VK_TRUE;

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue_info.queueFamilyIndex = queue_family_;
    queue_info.queueCount = 1;
    queue_info.pQueuePriorities = &priority;
    std::vector<const char*> device_extensions{VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    // Vulkan 1.0: maintenance1 (checked at selection) and, where both are listed, dedicated allocations for the memory
    // allocator.
    bool dedicated_extension = false;
    if (vulkan_1_0) {
        device_extensions.push_back(VK_KHR_MAINTENANCE1_EXTENSION_NAME);
        dedicated_extension = has_device_extension(physical_, VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME) &&
                              has_device_extension(physical_, VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME);
        if (dedicated_extension) {
            device_extensions.push_back(VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME);
            device_extensions.push_back(VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME);
        }
    }
    // On a Vulkan 1.2 instance and device one chain carries every promoted feature: the separate structures must not
    // appear beside it.
    const bool core_12 = app.apiVersion >= VK_API_VERSION_1_2 && properties_.apiVersion >= VK_API_VERSION_1_2;
    VkPhysicalDeviceVulkan11Features features11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    VkPhysicalDeviceVulkan12Features features12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceVulkan13Features features13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceOpticalFlowFeaturesNV optical_flow{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPTICAL_FLOW_FEATURES_NV};
    // Descriptor indexing: one array of every texture and one of every sampler, written while bound and read by an
    // index that is the same for every pixel of a draw (no non-uniform indexing). Core in Vulkan 1.2, else
    // VK_EXT_descriptor_indexing. It is used only when all of it is here.
    // The extension needs VK_KHR_maintenance3, core from Vulkan 1.1; on the 1.0 path it is enabled with it.
    const bool indexing_extension =
        !core_12 && has_device_extension(physical_, VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME) &&
        (!vulkan_1_0 || has_device_extension(physical_, VK_KHR_MAINTENANCE_3_EXTENSION_NAME));
    std::string indexing_note = "no descriptor indexing";
    if (core_12 || indexing_extension) {
        VkPhysicalDeviceDescriptorIndexingFeatures have{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES};
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &have;
        vkGetPhysicalDeviceFeatures2(physical_, &features);
        VkPhysicalDeviceDescriptorIndexingProperties limits{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES};
        VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        properties.pNext = &limits;
        vkGetPhysicalDeviceProperties2(physical_, &properties);
        // The shaders' arrays are runtime-sized (OpTypeRuntimeArray: runtimeDescriptorArray) and the image set's length is
        // chosen at allocation (descriptorBindingVariableDescriptorCount).
        const bool bits = have.runtimeDescriptorArray == VK_TRUE && have.descriptorBindingPartiallyBound == VK_TRUE &&
                          have.descriptorBindingSampledImageUpdateAfterBind == VK_TRUE &&
                          have.descriptorBindingUpdateUnusedWhilePending == VK_TRUE &&
                          have.descriptorBindingVariableDescriptorCount == VK_TRUE &&
                          available.shaderSampledImageArrayDynamicIndexing == VK_TRUE;
        // The image array's upper bound: the set and per-stage update-after-bind image limits, what the per-stage resource
        // limit leaves beside the sampler array and set 0's buffers (16 with room), and half of what all pools may hold
        // (a larger set is made while the frames that read the smaller finish: together at most twice the larger).
        const std::uint64_t others = std::uint64_t{kBindlessSamplerSlots} + 16u;
        const auto beyond = [others](std::uint64_t limit) { return limit > others ? limit - others : 0u; };
        // A draw's other sets and the tracer's own name sampled images beside the array (the tracer's 20: 32 with room): both
        // image limits count a pipeline layout's every set.
        const auto beside = [](std::uint64_t limit) { return limit > 32u ? limit - 32u : 0u; };
        const std::uint64_t images =
            std::min({beside(limits.maxDescriptorSetUpdateAfterBindSampledImages),
                      beside(limits.maxPerStageDescriptorUpdateAfterBindSampledImages),
                      beyond(limits.maxPerStageUpdateAfterBindResources), beyond(limits.maxUpdateAfterBindDescriptorsInAllPools) / 2u,
                      std::uint64_t{kBindlessTextureSlotsCap}});
        const bool room = images >= kBindlessTextureSlotsMin &&
                          limits.maxDescriptorSetUpdateAfterBindSamplers >= kBindlessSamplerSlots &&
                          limits.maxPerStageDescriptorUpdateAfterBindSamplers >= kBindlessSamplerSlots;
        bindless_ = bits && room && !quirks_.bound_tables;
        texture_array_max_ = bindless_ ? static_cast<std::uint32_t>(images) : 0u;
        indexing_note = bindless_               ? "descriptor indexing"
                        : !bits                 ? "descriptor indexing lacks a needed feature"
                        : !room                 ? "descriptor indexing limits below the texture and sampler arrays"
                                                : "the driver reads an image array to its layout's bound at each draw";
    }
    {
        // A bound table's maps: the per-stage image and sampler limits, and what maxPerStageResources leaves in the fragment
        // stage beside set 0's three constants buffers and three storage buffers (RendererVk::create_layouts: bindings 3
        // and 4 in both stages, 5 in the fragment stage) and at most four colour attachments (which count there). Samplers
        // do not count against maxPerStageResources.
        const VkPhysicalDeviceLimits& limits = properties_.limits;
        constexpr std::uint32_t kBesideMaps = 3u + 3u + 4u;
        const std::uint32_t by_resources = limits.maxPerStageResources > kBesideMaps ? limits.maxPerStageResources - kBesideMaps : 0u;
        table_slots_ = std::min({limits.maxPerStageDescriptorSampledImages, limits.maxPerStageDescriptorSamplers, by_resources});
    }
    std::vector<float> queue_priorities(1u, priority);
    VkDeviceQueueCreateInfo queue_infos[3]{};
    std::uint32_t queue_info_count = 1u;
    bool generation_device = false;
    std::uint32_t optical_flow_family = UINT32_MAX;
#if defined(_WIN32)
    const bool dlss_device = streamline && core_12 && streamline_vk::device_meets_needs(physical_);
    if (dlss_device) {
        const streamline_vk::Needs& needs = streamline_vk::needs();
        for (const char* name : needs.device_extensions) {
            device_extensions.push_back(name);
        }
        features12 = needs.features12;
        std::uint32_t families = 0u;
        vkGetPhysicalDeviceQueueFamilyProperties(physical_, &families, nullptr);
        std::vector<VkQueueFamilyProperties> props(families);
        vkGetPhysicalDeviceQueueFamilyProperties(physical_, &families, props.data());
        std::uint32_t extra = needs.graphics_queues + needs.compute_queues;
        // Frame generation on a Vulkan 1.3 instance and device that give all it asks.
        const std::uint32_t generation_extra = needs.generation_graphics_queues + needs.generation_compute_queues;
        if (needs.frame_generation && app.apiVersion >= VK_API_VERSION_1_3 &&
            1u + generation_extra <= props[queue_family_].queueCount &&
            streamline_vk::device_meets_generation_needs(physical_, optical_flow_family)) {
            generation_device = true;
            extra = generation_extra;
            for (const char* name : needs.generation_extensions) {
                device_extensions.push_back(name);
            }
            features13.synchronization2 = VK_TRUE;
            VkPhysicalDeviceVulkan13Features have13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
            VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
            features.pNext = &have13;
            vkGetPhysicalDeviceFeatures2(physical_, &features);
            features13.maintenance4 = have13.maintenance4;
            features13.privateData = have13.privateData;  // Streamline's private data slots
            optical_flow.opticalFlow = optical_flow_family != UINT32_MAX ? VK_TRUE : VK_FALSE;
        }
        if (1u + extra <= props[queue_family_].queueCount) {
            queue_priorities.assign(1u + extra, priority);
            queue_info.queueCount = 1u + extra;
            queue_info.pQueuePriorities = queue_priorities.data();
        }
    }
#endif
    // FSR 3 frame generation's acquiring and presenting queues, last in the family.
    std::uint32_t generation_queues_at = 0u;
    if (fsr_frame_generation_compiled()) {
        std::uint32_t families = 0u;
        vkGetPhysicalDeviceQueueFamilyProperties(physical_, &families, nullptr);
        std::vector<VkQueueFamilyProperties> props(families);
        vkGetPhysicalDeviceQueueFamilyProperties(physical_, &families, props.data());
        if (queue_info.queueCount + 2u <= props[queue_family_].queueCount) {
            generation_queues_at = queue_info.queueCount;
            queue_priorities.assign(queue_info.queueCount + 2u, priority);
            queue_info.queueCount += 2u;
            queue_info.pQueuePriorities = queue_priorities.data();
        }
    }
    // The tracer's async compute queue: one more of the graphics family, last, where the family has one to spare.
    std::uint32_t async_queue_at = 0u;
    {
        std::uint32_t families = 0u;
        vkGetPhysicalDeviceQueueFamilyProperties(physical_, &families, nullptr);
        std::vector<VkQueueFamilyProperties> props(families);
        vkGetPhysicalDeviceQueueFamilyProperties(physical_, &families, props.data());
        if (queue_info.queueCount + 1u <= props[queue_family_].queueCount) {
            async_queue_at = queue_info.queueCount;
            queue_priorities.assign(queue_info.queueCount + 1u, priority);
            queue_info.queueCount += 1u;
            queue_info.pQueuePriorities = queue_priorities.data();
        }
    }
    queue_infos[0] = queue_info;
    if (optical_flow_family != UINT32_MAX) {
        queue_infos[1].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queue_infos[1].queueFamilyIndex = optical_flow_family;
        queue_infos[1].queueCount = 1u;
        queue_infos[1].pQueuePriorities = &priority;
        queue_info_count = 2u;
    }
    // Timeline semaphores: the core feature of Vulkan 1.2 or the extension's, wherever the device has it. One for the graphics
    // queue's frame sync (submit, completed_value, wait) and, with a transfer-only queue family, one for that queue's copies.
    bool timeline_wanted = false;
    if (version_in_use >= VK_API_VERSION_1_2 ||
        has_device_extension(physical_, VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME)) {
        VkPhysicalDeviceTimelineSemaphoreFeatures have{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &have;
        vkGetPhysicalDeviceFeatures2(physical_, &features);
        timeline_wanted = have.timelineSemaphore == VK_TRUE;
    }
    std::uint32_t transfer_family = UINT32_MAX;
    if (timeline_wanted) {
        std::uint32_t families = 0u;
        vkGetPhysicalDeviceQueueFamilyProperties(physical_, &families, nullptr);
        std::vector<VkQueueFamilyProperties> props(families);
        vkGetPhysicalDeviceQueueFamilyProperties(physical_, &families, props.data());
        for (std::uint32_t i = 0; i < families && transfer_family == UINT32_MAX; ++i) {
            const VkQueueFlags flags = props[i].queueFlags;
            if ((flags & VK_QUEUE_TRANSFER_BIT) != 0u && (flags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) == 0u &&
                i != queue_family_ && i != optical_flow_family && props[i].queueCount != 0u) {
                transfer_family = i;
            }
        }
        if (transfer_family != UINT32_MAX) {
            queue_infos[queue_info_count].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            queue_infos[queue_info_count].queueFamilyIndex = transfer_family;
            queue_infos[queue_info_count].queueCount = 1u;
            queue_infos[queue_info_count].pQueuePriorities = &priority;
            ++queue_info_count;
        }
    }
    VkPhysicalDeviceTimelineSemaphoreFeatures timeline_features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
    if (timeline_wanted) {
        if (core_12) {
            features12.timelineSemaphore = VK_TRUE;
        } else {
            timeline_features.timelineSemaphore = VK_TRUE;
            device_extensions.push_back(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
        }
    }
    // A device that is a portability subset (MoltenVK) must have it enabled; Nebula uses nothing it leaves out.
    if (has_device_extension(physical_, "VK_KHR_portability_subset")) {
        device_extensions.push_back("VK_KHR_portability_subset");
    }
    // Presents at a requested display time (Android's swapchain implements it for every driver): the frame pacing of
    // RendererVk::end_frame.
    display_timing_ = has_device_extension(physical_, VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME);
    if (display_timing_) {
        device_extensions.push_back(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME);
    }
    // The driver's per-heap budget (the internal-resolution memory check), where it reports one.
#if defined(_WIN32)
    // What an OpenXR runtime shares its eye images through (svc.xr); unused with none.
    for (const char* name : {"VK_KHR_external_memory_win32", "VK_KHR_external_semaphore_win32",
                             "VK_KHR_external_fence_win32", "VK_KHR_win32_keyed_mutex"}) {
        if (app.apiVersion >= VK_API_VERSION_1_1 && properties_.apiVersion >= VK_API_VERSION_1_1 &&
            has_device_extension(physical_, name)) {
            device_extensions.push_back(name);
        }
    }
#endif
    memory_budget_ = has_device_extension(physical_, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    memory_reading_.forget();
    if (memory_budget_) {
        device_extensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    }
    // The HDR10 metadata of a swap chain (vkSetHdrMetadataEXT): the display's tone mapping is told the range the picture uses.
    hdr_metadata_ = swapchain_colorspace_ && has_device_extension(physical_, VK_EXT_HDR_METADATA_EXTENSION_NAME);
    if (hdr_metadata_) {
        device_extensions.push_back(VK_EXT_HDR_METADATA_EXTENSION_NAME);
    }
    // Depth clipping apart from depth clamping: with both, fragment depth (shader-written too) is clamped to the
    // viewport's range while primitives are still clipped, as D3D does.
    VkPhysicalDeviceDepthClipEnableFeaturesEXT depth_clip{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_ENABLE_FEATURES_EXT};
    if (available.depthClamp == VK_TRUE && has_device_extension(physical_, VK_EXT_DEPTH_CLIP_ENABLE_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &depth_clip;
        vkGetPhysicalDeviceFeatures2(physical_, &features);
        depth_clip_enable_ = depth_clip.depthClipEnable == VK_TRUE;
        if (depth_clip_enable_) {
            device_extensions.push_back(VK_EXT_DEPTH_CLIP_ENABLE_EXTENSION_NAME);
        }
    }
    // The fault report after a lost device (report_device_fault): the extension and its feature, enabled where both are here.
    VkPhysicalDeviceFaultFeaturesEXT fault{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT};
    if (has_device_extension(physical_, VK_EXT_DEVICE_FAULT_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &fault;
        vkGetPhysicalDeviceFeatures2(physical_, &features);
        device_fault_ = fault.deviceFault == VK_TRUE;
        device_fault_binary_ = device_fault_ && fault.deviceFaultVendorBinary == VK_TRUE &&
                               ::galaxy::diagnosing(::galaxy::kDiagnoseDeviceFaults);
        if (device_fault_) {
            device_extensions.push_back(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
            fault.pNext = nullptr;
            fault.deviceFaultVendorBinary = device_fault_binary_ ? VK_TRUE : VK_FALSE;
        }
    }
    // Writes to a texture from host memory (texture_backend_vk.cpp): the extension (core in 1.4; before 1.3 it needs two more),
    // its feature, and SHADER_READ_ONLY_OPTIMAL among the layouts it copies into, where the textures rest.
    VkPhysicalDeviceHostImageCopyFeaturesEXT host_copy{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_IMAGE_COPY_FEATURES_EXT};
    if (has_device_extension(physical_, VK_EXT_HOST_IMAGE_COPY_EXTENSION_NAME) &&
        (version_in_use >= VK_API_VERSION_1_3 ||
         (has_device_extension(physical_, VK_KHR_COPY_COMMANDS_2_EXTENSION_NAME) &&
          has_device_extension(physical_, VK_KHR_FORMAT_FEATURE_FLAGS_2_EXTENSION_NAME)))) {
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &host_copy;
        vkGetPhysicalDeviceFeatures2(physical_, &features);
        if (host_copy.hostImageCopy == VK_TRUE) {
            VkPhysicalDeviceHostImageCopyPropertiesEXT copy_properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_IMAGE_COPY_PROPERTIES_EXT};
            VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            properties.pNext = &copy_properties;
            vkGetPhysicalDeviceProperties2(physical_, &properties);  // the counts
            std::vector<VkImageLayout> destination(copy_properties.copyDstLayoutCount);
            std::vector<VkImageLayout> source(copy_properties.copySrcLayoutCount);
            copy_properties.pCopyDstLayouts = destination.data();
            copy_properties.pCopySrcLayouts = source.data();
            vkGetPhysicalDeviceProperties2(physical_, &properties);
            const std::size_t listed = std::min<std::size_t>(copy_properties.copyDstLayoutCount, destination.size());
            host_image_copy_ = std::find(destination.begin(), destination.begin() + static_cast<std::ptrdiff_t>(listed),
                                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) != destination.begin() + static_cast<std::ptrdiff_t>(listed);
        }
        if (host_image_copy_) {
            device_extensions.push_back(VK_EXT_HOST_IMAGE_COPY_EXTENSION_NAME);
            if (version_in_use < VK_API_VERSION_1_3) {
                device_extensions.push_back(VK_KHR_COPY_COMMANDS_2_EXTENSION_NAME);
                device_extensions.push_back(VK_KHR_FORMAT_FEATURE_FLAGS_2_EXTENSION_NAME);
            }
            host_copy.pNext = nullptr;
        }
    }
    // Waiting for a presented frame to show (renderer_vk.cpp present_swapchain_image): VK_KHR_present_wait on VK_KHR_present_id,
    // both features.
    VkPhysicalDevicePresentIdFeaturesKHR present_id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR};
    VkPhysicalDevicePresentWaitFeaturesKHR present_wait{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR};
    if (!quirks_.no_present_wait && has_device_extension(physical_, VK_KHR_PRESENT_ID_EXTENSION_NAME) &&
        has_device_extension(physical_, VK_KHR_PRESENT_WAIT_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &present_id;
        present_id.pNext = &present_wait;
        vkGetPhysicalDeviceFeatures2(physical_, &features);
        present_wait_ = present_id.presentId == VK_TRUE && present_wait.presentWait == VK_TRUE;
        if (present_wait_) {
            device_extensions.push_back(VK_KHR_PRESENT_ID_EXTENSION_NAME);
            device_extensions.push_back(VK_KHR_PRESENT_WAIT_EXTENSION_NAME);
        }
        present_id.pNext = nullptr;
        present_wait.pNext = nullptr;
    }
    // When each present reached the display (the pacing recorder's report, renderer_vk.cpp report_present_times):
    // VK_EXT_present_timing, which needs present id 2, calibrated timestamps and surface capabilities 2; its swap chains
    // wait with present wait 2.
    VkPhysicalDevicePresentId2FeaturesKHR present_id2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_2_FEATURES_KHR};
    VkPhysicalDevicePresentWait2FeaturesKHR present_wait2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_2_FEATURES_KHR};
    VkPhysicalDevicePresentTimingFeaturesEXT present_timing{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_TIMING_FEATURES_EXT};
    if (surface_capabilities2_ && has_device_extension(physical_, VK_KHR_PRESENT_ID_2_EXTENSION_NAME) &&
        has_device_extension(physical_, VK_KHR_PRESENT_WAIT_2_EXTENSION_NAME) &&
        has_device_extension(physical_, VK_EXT_PRESENT_TIMING_EXTENSION_NAME) &&
        has_device_extension(physical_, VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &present_id2;
        present_id2.pNext = &present_wait2;
        present_wait2.pNext = &present_timing;
        vkGetPhysicalDeviceFeatures2(physical_, &features);
        present_timing_ = present_id2.presentId2 == VK_TRUE && present_wait2.presentWait2 == VK_TRUE &&
                          present_timing.presentTiming == VK_TRUE;
        if (present_timing_) {
            for (const char* name : {VK_KHR_PRESENT_ID_2_EXTENSION_NAME, VK_KHR_PRESENT_WAIT_2_EXTENSION_NAME,
                                     VK_EXT_PRESENT_TIMING_EXTENSION_NAME, VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME}) {
                device_extensions.push_back(name);
            }
        }
        present_id2.pNext = nullptr;
        present_wait2.pNext = nullptr;
        present_timing.pNext = nullptr;
        // A present at an absolute time where the device offers it (each picture asks the refresh it was drawn for);
        // never at a time relative to the one before.
        present_at_time_ = present_timing_ && present_timing.presentAtAbsoluteTime == VK_TRUE;
        present_timing.presentAtAbsoluteTime = present_at_time_ ? VK_TRUE : VK_FALSE;
        present_timing.presentAtRelativeTime = VK_FALSE;
    }
    // --diagnostics present-records (G10.11's trace): the GPU's timestamps read in the presents' clock, by calibrated
    // timestamps under either name, where present timing has not enabled them already. Off, the device is made as before.
    if (present_timing_) {
        gpu_calibration_ = 1;
    } else if (::galaxy::diagnosing(::galaxy::kDiagnosePresentRecords)) {
        if (has_device_extension(physical_, VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME)) {
            device_extensions.push_back(VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME);
            gpu_calibration_ = 1;
        } else if (has_device_extension(physical_, VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME)) {
            device_extensions.push_back(VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME);
            gpu_calibration_ = 2;
        }
    }
    // --diagnostics gpu-passes (G10.11): a tiler's tiles for each framebuffer (note_tiles), where the driver offers them.
    VkPhysicalDeviceTilePropertiesFeaturesQCOM tiles{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TILE_PROPERTIES_FEATURES_QCOM};
    if (::galaxy::diagnosing(::galaxy::kDiagnoseGpuPasses) && has_device_extension(physical_, VK_QCOM_TILE_PROPERTIES_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &tiles;
        vkGetPhysicalDeviceFeatures2(physical_, &features);
        tile_properties_ = tiles.tileProperties == VK_TRUE;
        if (tile_properties_) {
            device_extensions.push_back(VK_QCOM_TILE_PROPERTIES_EXTENSION_NAME);
        }
        tiles.pNext = nullptr;
    }
    // --diagnostics gpu-passes (G10.11): the GPU's own counters the driver offers through VK_KHR_performance_query, named
    // once ([vk-counters]), so a split of the GPU's time by unit (vertex, binning, low-resolution depth, fetch) knows what it
    // can read. Only listed: no counter is enabled or read.
    if (::galaxy::diagnosing(::galaxy::kDiagnoseGpuPasses)) {
        if (!has_device_extension(physical_, VK_KHR_PERFORMANCE_QUERY_EXTENSION_NAME) ||
            vkEnumeratePhysicalDeviceQueueFamilyPerformanceQueryCountersKHR == nullptr) {
            std::fprintf(stderr, "[vk-counters] VK_KHR_performance_query not offered\n");
        } else {
            std::uint32_t count = 0u;
            vkEnumeratePhysicalDeviceQueueFamilyPerformanceQueryCountersKHR(physical_, queue_family_, &count, nullptr, nullptr);
            std::vector<VkPerformanceCounterKHR> counters(count, VkPerformanceCounterKHR{VK_STRUCTURE_TYPE_PERFORMANCE_COUNTER_KHR});
            std::vector<VkPerformanceCounterDescriptionKHR> names(
                count, VkPerformanceCounterDescriptionKHR{VK_STRUCTURE_TYPE_PERFORMANCE_COUNTER_DESCRIPTION_KHR});
            vkEnumeratePhysicalDeviceQueueFamilyPerformanceQueryCountersKHR(physical_, queue_family_, &count, counters.data(),
                                                                             names.data());
            std::fprintf(stderr, "[vk-counters] %u counters on the graphics queue\n", count);
            for (std::uint32_t i = 0; i < count; ++i) {
                std::fprintf(stderr, "[vk-counters] %u %s / %s\n", i, names[i].category, names[i].name);
            }
        }
    }
    // A present mode per present (the surface side was enabled on the instance): swapchain maintenance 1 and its feature.
    VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT swap_maintenance{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT};
    if (surface_maintenance_) {
        const char* const name = surface_maintenance_khr_ ? "VK_KHR_swapchain_maintenance1" : "VK_EXT_swapchain_maintenance1";
        if (has_device_extension(physical_, name)) {
            VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
            features.pNext = &swap_maintenance;
            vkGetPhysicalDeviceFeatures2(physical_, &features);
            present_mode_switching_ = swap_maintenance.swapchainMaintenance1 == VK_TRUE;
            if (present_mode_switching_) {
                device_extensions.push_back(name);
            }
            swap_maintenance.pNext = nullptr;
        }
    }
    // AMD Anti-Lag 2 (render/vendor_latency.h): the extension and its feature where the driver has both; the renderer binds
    // it as the low latency of an AMD adapter.
    VkPhysicalDeviceAntiLagFeaturesAMD anti_lag{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ANTI_LAG_FEATURES_AMD};
    anti_lag_ = false;
    if (has_device_extension(physical_, VK_AMD_ANTI_LAG_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &anti_lag;
        vkGetPhysicalDeviceFeatures2(physical_, &features);
        anti_lag_ = anti_lag.antiLag == VK_TRUE;
        if (anti_lag_) {
            device_extensions.push_back(VK_AMD_ANTI_LAG_EXTENSION_NAME);
        }
        anti_lag.pNext = nullptr;
    }
    // Graphics pipeline libraries (core/pipelines_vk.cpp): the four parts of a pipeline made once and linked quickly at a draw's
    // first use. Taken only where the driver says linking is fast (graphicsPipelineLibraryFastLinking): else a library is a
    // detour, and the monolithic pipeline stays. A driver known to crash with them is not asked (no_pipeline_libraries).
    VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT pipeline_library{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT};
    if (!quirks_.no_pipeline_libraries && has_device_extension(physical_, VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME) &&
        has_device_extension(physical_, VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &pipeline_library;
        vkGetPhysicalDeviceFeatures2(physical_, &features);
        pipeline_library.pNext = nullptr;
        VkPhysicalDeviceGraphicsPipelineLibraryPropertiesEXT library_properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_PROPERTIES_EXT};
        VkPhysicalDeviceProperties2 properties2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        properties2.pNext = &library_properties;
        vkGetPhysicalDeviceProperties2(physical_, &properties2);
        pipeline_libraries_ = pipeline_library.graphicsPipelineLibrary == VK_TRUE && library_properties.graphicsPipelineLibraryFastLinking == VK_TRUE;
        if (pipeline_libraries_) {
            device_extensions.push_back(VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME);
            device_extensions.push_back(VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME);
        }
    }
    // Synchronization2 (barriers_vk.h): copy, resolve and clear apart from other transfers, stages per image. A device
    // and instance of Vulkan 1.3 (the frame generation device always) take it as core through the 1.3 features chain;
    // a 1.2 device takes the extension where it has it; any other uses version-1 barriers.
    const bool core_13 = app.apiVersion >= VK_API_VERSION_1_3 && properties_.apiVersion >= VK_API_VERSION_1_3;
    bool sync2_core = generation_device;
    if (core_13 && !generation_device) {
        VkPhysicalDeviceVulkan13Features have13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &have13;
        vkGetPhysicalDeviceFeatures2(physical_, &features);
        sync2_core = have13.synchronization2 == VK_TRUE;
        features13.synchronization2 = have13.synchronization2;
        features13.privateData = have13.privateData;  // Streamline's private data slots
    }
    VkPhysicalDeviceSynchronization2FeaturesKHR sync2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES_KHR};
    bool sync2_extension = false;
    if (!sync2_core && has_device_extension(physical_, VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &sync2;
        vkGetPhysicalDeviceFeatures2(physical_, &features);
        sync2_extension = sync2.synchronization2 == VK_TRUE;
        if (sync2_extension) {
            device_extensions.push_back(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);
        }
        sync2.pNext = nullptr;
    }
    // Image reads past a level or its edge give 0 (device_quirks_vk.h robust_images): core in the 1.3 features chain, else
    // VK_EXT_image_robustness.
    VkPhysicalDeviceImageRobustnessFeaturesEXT image_robustness{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_ROBUSTNESS_FEATURES_EXT};
    if (quirks_.robust_images && sync2_core) {
        VkPhysicalDeviceVulkan13Features have13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &have13;
        vkGetPhysicalDeviceFeatures2(physical_, &features);
        features13.robustImageAccess = have13.robustImageAccess;
    } else if (quirks_.robust_images && has_device_extension(physical_, VK_EXT_IMAGE_ROBUSTNESS_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &image_robustness;
        vkGetPhysicalDeviceFeatures2(physical_, &features);
        image_robustness.pNext = nullptr;
        if (image_robustness.robustImageAccess == VK_TRUE) {
            device_extensions.push_back(VK_EXT_IMAGE_ROBUSTNESS_EXTENSION_NAME);
        }
    }
    // FSR 3 (temporal_upscaler_vk.cpp): half floats, 16-bit storage and its compute shaders' subgroup sizes, and a depth
    // aspect read while the stencil aspect stays an attachment (its barriers name the depth alone).
    VkPhysicalDeviceShaderFloat16Int8Features float16{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES};
    VkPhysicalDevice16BitStorageFeatures storage16{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES};
    VkPhysicalDeviceSubgroupSizeControlFeaturesEXT subgroup{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES_EXT};
    VkPhysicalDeviceSeparateDepthStencilLayoutsFeaturesKHR separate{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SEPARATE_DEPTH_STENCIL_LAYOUTS_FEATURES_KHR};
    // What keeps it off this device, named in the log (an upscaler the settings do not offer says why there).
    std::string fsr3_lacks;
    bool fsr3_device = fsr3_compiled();
    const auto fsr3_needs = [&fsr3_lacks, &fsr3_device](bool present, const char* what) {
        if (!present) {
            fsr3_device = false;
            fsr3_lacks += (fsr3_lacks.empty() ? "" : ", ") + std::string(what);
        }
        return present;
    };
    if (fsr3_device) {
        fsr3_needs(core_12, "Vulkan 1.2");
        for (const char* extension : {VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME, VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME,
                                      VK_KHR_SEPARATE_DEPTH_STENCIL_LAYOUTS_EXTENSION_NAME, VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME}) {
            fsr3_needs(has_device_extension(physical_, extension), extension);
        }
        fsr3_needs(available.independentBlend == VK_TRUE, "independentBlend");
        fsr3_needs(available.shaderInt16 == VK_TRUE, "shaderInt16");
        fsr3_needs(available.shaderStorageImageWriteWithoutFormat == VK_TRUE, "shaderStorageImageWriteWithoutFormat");
        fsr3_needs(available.shaderStorageImageExtendedFormats == VK_TRUE, "shaderStorageImageExtendedFormats");
    }
    if (fsr3_device) {
        float16.pNext = &storage16;
        storage16.pNext = &subgroup;
        subgroup.pNext = &separate;
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &float16;
        vkGetPhysicalDeviceFeatures2(physical_, &features);
        fsr3_needs(float16.shaderFloat16 == VK_TRUE, "shaderFloat16");
        fsr3_needs(storage16.storageBuffer16BitAccess == VK_TRUE, "storageBuffer16BitAccess");
        fsr3_needs(subgroup.subgroupSizeControl == VK_TRUE, "subgroupSizeControl");
        fsr3_needs(subgroup.computeFullSubgroups == VK_TRUE, "computeFullSubgroups");
        fsr3_needs(separate.separateDepthStencilLayouts == VK_TRUE, "separateDepthStencilLayouts");
        temporal_upscaling_ = fsr3_device;
        if (temporal_upscaling_) {
            enabled.shaderInt16 = VK_TRUE;
            device_extensions.push_back(VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME);
            device_extensions.push_back(VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME);
            device_extensions.push_back(VK_KHR_SEPARATE_DEPTH_STENCIL_LAYOUTS_EXTENSION_NAME);
            device_extensions.push_back(VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME);
            enabled.shaderStorageImageWriteWithoutFormat = VK_TRUE;
            enabled.shaderStorageImageExtendedFormats = VK_TRUE;
        }
    }
    if (fsr3_compiled()) {
        if (temporal_upscaling_) {
            std::fprintf(stderr, "[vulkan] FSR 3: the device has what it needs\n");
        } else {
            std::fprintf(stderr, "[vulkan] FSR 3 is not offered on this device: it lacks %s\n", fsr3_lacks.c_str());
        }
    }
    // Ray tracing (rt/rt_caps.h): acceleration structures and ray queries, with device addresses, on Vulkan 1.2
    // (descriptor indexing, SPIR-V 1.4 and the address feature are core there). Each extension and feature is asked for
    // only where the device offers all of it, so a device without ray tracing is made exactly as before and device
    // creation never fails for want of it. Nothing is allocated here: the tracer's back end makes its buffers, and only
    // when rt_start_allowed() lets it. The setting can change in play, so a capable device is made with the features
    // whatever the setting is now.
    VkPhysicalDeviceAccelerationStructureFeaturesKHR rt_structures{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
    VkPhysicalDeviceRayQueryFeaturesKHR rt_queries{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    const char* rt_empty_extension = nullptr;
    rt_caps_ = RtCaps{};
    rt_caps_.empty_slots = false;
    rt_caps_.shaders = rt_shaders_present();
    rt_caps_.bindless = bindless_;
    rt_caps_.unified_memory = properties_.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    // (Android holds no tracer, rt_active.h: its devices are made as they always were.)
    if (rt::kRtCompiledIn && core_12 && has_device_extension(physical_, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) &&
        has_device_extension(physical_, VK_KHR_RAY_QUERY_EXTENSION_NAME) &&
        has_device_extension(physical_, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME)) {
        VkPhysicalDeviceVulkan12Features have12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        rt_structures.pNext = &rt_queries;
        rt_queries.pNext = &have12;
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &rt_structures;
        vkGetPhysicalDeviceFeatures2(physical_, &features);
        rt_caps_.acceleration_structures = rt_structures.accelerationStructure == VK_TRUE && have12.bufferDeviceAddress == VK_TRUE;
        rt_caps_.ray_queries = rt_queries.rayQuery == VK_TRUE;
        // Opacity micromaps: the extension and its feature, with synchronization2's barriers (a micromap
        // build's stage has no version-1 bit).
        if (has_device_extension(physical_, VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME) && (sync2_core || sync2_extension)) {
            VkPhysicalDeviceOpacityMicromapFeaturesEXT have_micromaps{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPACITY_MICROMAP_FEATURES_EXT};
            VkPhysicalDeviceFeatures2 micromap_features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
            micromap_features.pNext = &have_micromaps;
            vkGetPhysicalDeviceFeatures2(physical_, &micromap_features);
            rt_caps_.micromaps = have_micromaps.micromap == VK_TRUE;
        }
        // A pass reads the texture a ray meets: an index that differs from pixel to pixel.
        rt_caps_.bindless = bindless_ && have12.shaderSampledImageArrayNonUniformIndexing == VK_TRUE;
        // A slot a pass leaves empty holds a null descriptor (rt_vk_backend.cpp dispatch): a set from a reset pool keeps
        // whatever an earlier set left there, a buffer freed since among it.
        rt_empty_extension = has_device_extension(physical_, VK_KHR_ROBUSTNESS_2_EXTENSION_NAME)   ? VK_KHR_ROBUSTNESS_2_EXTENSION_NAME
                             : has_device_extension(physical_, VK_EXT_ROBUSTNESS_2_EXTENSION_NAME) ? VK_EXT_ROBUSTNESS_2_EXTENSION_NAME
                                                                                                    : nullptr;
        if (rt_empty_extension != nullptr) {
            VkPhysicalDeviceRobustness2FeaturesKHR have_empty{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_KHR};
            VkPhysicalDeviceFeatures2 empty_features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
            empty_features.pNext = &have_empty;
            vkGetPhysicalDeviceFeatures2(physical_, &empty_features);
            rt_caps_.empty_slots = have_empty.nullDescriptor == VK_TRUE;
        } else {
            rt_caps_.empty_slots = false;
        }
    }
    // The prepass's pixel stage reads its triangle's number where Vulkan gives a fragment shader one: on a device with
    // geometry shaders. Without them the prepass names its item only and the surface pass finds the triangle by a ray.
    rt_caps_.triangle_ids = available.geometryShader == VK_TRUE;
    const bool rt_enable = rt_caps_.ray_queries && rt_caps_.acceleration_structures && rt_caps_.bindless && rt_caps_.empty_slots;
    if (rt_enable && rt_caps_.triangle_ids) {
        enabled.geometryShader = VK_TRUE;
    }
    // Only what the tracer uses is enabled, whatever else the device reports in these structures.
    rt_structures = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
    rt_structures.accelerationStructure = VK_TRUE;
    rt_queries = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    rt_queries.rayQuery = VK_TRUE;
    VkPhysicalDeviceOpacityMicromapFeaturesEXT micromaps_on{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPACITY_MICROMAP_FEATURES_EXT};
    micromaps_on.micromap = VK_TRUE;
    VkPhysicalDeviceRobustness2FeaturesKHR empty_on{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_KHR};
    empty_on.nullDescriptor = VK_TRUE;
    if (rt_enable) {
        device_extensions.push_back(rt_empty_extension);
        device_extensions.push_back(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
        device_extensions.push_back(VK_KHR_RAY_QUERY_EXTENSION_NAME);
        device_extensions.push_back(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
        if (rt_caps_.micromaps) {
            device_extensions.push_back(VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME);
        }
    }
    depth_clamp_ = available.depthClamp == VK_TRUE;
    VkDeviceCreateInfo device_info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    if (depth_clip_enable_) {
        depth_clip.pNext = nullptr;
        depth_clip.depthClipEnable = VK_TRUE;
        device_info.pNext = &depth_clip;
    }
    if (rt_enable) {
        empty_on.pNext = const_cast<void*>(device_info.pNext);
        rt_queries.pNext = &empty_on;
        rt_structures.pNext = &rt_queries;
        device_info.pNext = &rt_structures;
    }
    if (rt_enable && rt_caps_.micromaps) {
        micromaps_on.pNext = const_cast<void*>(device_info.pNext);
        device_info.pNext = &micromaps_on;
    }
    if (image_robustness.robustImageAccess == VK_TRUE) {
        image_robustness.pNext = const_cast<void*>(device_info.pNext);
        device_info.pNext = &image_robustness;
    }
    if (sync2_extension) {
        sync2.pNext = const_cast<void*>(device_info.pNext);
        device_info.pNext = &sync2;
    }
    if (device_fault_) {
        fault.pNext = const_cast<void*>(device_info.pNext);
        device_info.pNext = &fault;
    }
    if (host_image_copy_) {
        host_copy.pNext = const_cast<void*>(device_info.pNext);
        device_info.pNext = &host_copy;
    }
    if (present_wait_) {
        present_wait.pNext = const_cast<void*>(device_info.pNext);
        present_id.pNext = &present_wait;
        device_info.pNext = &present_id;
    }
    if (present_timing_) {
        present_timing.pNext = const_cast<void*>(device_info.pNext);
        present_wait2.pNext = &present_timing;
        present_id2.pNext = &present_wait2;
        device_info.pNext = &present_id2;
    }
    if (present_mode_switching_) {
        swap_maintenance.pNext = const_cast<void*>(device_info.pNext);
        device_info.pNext = &swap_maintenance;
    }
    if (anti_lag_) {
        anti_lag.pNext = const_cast<void*>(device_info.pNext);
        device_info.pNext = &anti_lag;
    }
    if (pipeline_libraries_) {
        pipeline_library.pNext = const_cast<void*>(device_info.pNext);
        device_info.pNext = &pipeline_library;
    }
    if (tile_properties_) {
        tiles.pNext = const_cast<void*>(device_info.pNext);
        device_info.pNext = &tiles;
    }
    if (timeline_wanted && !core_12) {
        timeline_features.pNext = const_cast<void*>(device_info.pNext);
        device_info.pNext = &timeline_features;
    }
    if (core_12) {
        if (rt_enable) {
            features12.bufferDeviceAddress = VK_TRUE;
            features12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
        }
        if (temporal_upscaling_) {
            features11.storageBuffer16BitAccess = VK_TRUE;
            features12.shaderFloat16 = VK_TRUE;
            features12.separateDepthStencilLayouts = VK_TRUE;
            if (sync2_core) {
                // On a 1.3 chain the subgroup features are its own: the separate structure must not appear beside it.
                features13.subgroupSizeControl = subgroup.subgroupSizeControl;
                features13.computeFullSubgroups = subgroup.computeFullSubgroups;
            } else {
                subgroup.pNext = const_cast<void*>(device_info.pNext);
                device_info.pNext = &subgroup;
            }
        }
        if (sync2_core) {
            // The 1.3 features structure: synchronization2 (and, on the frame generation device, its own features).
            void* tail = const_cast<void*>(device_info.pNext);
            if (generation_device) {
                optical_flow.pNext = tail;
                tail = &optical_flow;
            }
            features13.pNext = tail;
            device_info.pNext = &features13;
        }
        features12.pNext = const_cast<void*>(device_info.pNext);
        features11.pNext = &features12;
        device_info.pNext = &features11;
    }
    VkPhysicalDeviceDescriptorIndexingFeatures indexing_enabled{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES};
    if (bindless_) {
        enabled.shaderSampledImageArrayDynamicIndexing = VK_TRUE;
        if (core_12) {
            features12.runtimeDescriptorArray = VK_TRUE;
            features12.descriptorBindingVariableDescriptorCount = VK_TRUE;
            features12.descriptorBindingPartiallyBound = VK_TRUE;
            features12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
            features12.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
        } else {
            indexing_enabled.runtimeDescriptorArray = VK_TRUE;
            indexing_enabled.descriptorBindingVariableDescriptorCount = VK_TRUE;
            indexing_enabled.descriptorBindingPartiallyBound = VK_TRUE;
            indexing_enabled.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
            indexing_enabled.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
            indexing_enabled.pNext = const_cast<void*>(device_info.pNext);
            device_info.pNext = &indexing_enabled;
            device_extensions.push_back(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME);
            if (vulkan_1_0) {
                device_extensions.push_back(VK_KHR_MAINTENANCE_3_EXTENSION_NAME);
            }
        }
    }
#if defined(_WIN32)
    // XeSS's device needs, where its library is here: its features through the chain (its function adds to it).
    VkPhysicalDeviceFeatures2 enabled_chain{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    const auto xess_extensions = xess_library::get<decltype(xessVKGetRequiredDeviceExtensions)>("xessVKGetRequiredDeviceExtensions");
    const auto xess_features = xess_library::get<decltype(xessVKGetRequiredDeviceFeatures)>("xessVKGetRequiredDeviceFeatures");
    if (xess_instance_ready_ && xess_extensions != nullptr && xess_features != nullptr) {
        std::uint32_t count = 0u;
        const char* const* names = nullptr;
        bool have_all = xess_extensions(instance_, physical_, &count, &names) == XESS_RESULT_SUCCESS;
        for (std::uint32_t i = 0u; have_all && i < count; ++i) {
            have_all = has_device_extension(physical_, names[i]);
        }
        if (have_all && available.shaderStorageImageWriteWithoutFormat == VK_TRUE) {
            enabled.shaderStorageImageWriteWithoutFormat = VK_TRUE;
            enabled_chain.features = enabled;
            enabled_chain.pNext = const_cast<void*>(device_info.pNext);
            void* chain = &enabled_chain;
            if (xess_features(instance_, physical_, &chain) == XESS_RESULT_SUCCESS) {
                for (std::uint32_t i = 0u; i < count; ++i) {
                    if (std::none_of(device_extensions.begin(), device_extensions.end(),
                                     [&](const char* have) { return std::strcmp(have, names[i]) == 0; })) {
                        device_extensions.push_back(names[i]);
                    }
                }
                device_info.pNext = chain;
                xess_upscaling_ = true;
            }
        }
    }
#endif
    // A library that added its own Vulkan 1.3 features structure (a chain may hold each structure once): ours leaves
    // after its bits are set in the library's.
    if (sync2_core) {
        auto* ours = &features13;
        VkPhysicalDeviceVulkan13Features* other = nullptr;
        for (auto* node = static_cast<VkBaseOutStructure*>(const_cast<void*>(device_info.pNext)); node != nullptr; node = node->pNext) {
            if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES &&
                node != reinterpret_cast<VkBaseOutStructure*>(ours)) {
                other = reinterpret_cast<VkPhysicalDeviceVulkan13Features*>(node);
            }
        }
        if (other != nullptr) {
            other->synchronization2 = VK_TRUE;
            other->maintenance4 = (other->maintenance4 || ours->maintenance4) ? VK_TRUE : VK_FALSE;
            other->privateData = (other->privateData || ours->privateData) ? VK_TRUE : VK_FALSE;
            other->subgroupSizeControl = (other->subgroupSizeControl || ours->subgroupSizeControl) ? VK_TRUE : VK_FALSE;
            other->computeFullSubgroups = (other->computeFullSubgroups || ours->computeFullSubgroups) ? VK_TRUE : VK_FALSE;
            for (auto* node = reinterpret_cast<VkBaseOutStructure*>(&device_info); node->pNext != nullptr; node = node->pNext) {
                if (node->pNext == reinterpret_cast<VkBaseOutStructure*>(ours)) {
                    node->pNext = reinterpret_cast<VkBaseOutStructure*>(ours)->pNext;
                    break;
                }
            }
        }
    }
    // A library that added its own synchronization2 structure (a chain may hold each structure once): ours leaves.
    if (sync2_extension) {
        const auto* ours = reinterpret_cast<const VkBaseInStructure*>(&sync2);
        bool other = false;
        for (const auto* node = static_cast<const VkBaseInStructure*>(device_info.pNext); node != nullptr; node = node->pNext) {
            other = other || (node != ours && node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES);
        }
        if (other) {
            for (auto* node = reinterpret_cast<VkBaseInStructure*>(&device_info); node->pNext != nullptr;
                 node = const_cast<VkBaseInStructure*>(node->pNext)) {
                if (node->pNext == ours) {
                    node->pNext = ours->pNext;
                    break;
                }
            }
        }
    }
    device_info.queueCreateInfoCount = queue_info_count;
    queue_infos[0] = queue_info;
    device_info.pQueueCreateInfos = queue_infos;
    device_info.enabledExtensionCount = static_cast<std::uint32_t>(device_extensions.size());
    device_info.ppEnabledExtensionNames = device_extensions.data();
    device_info.pEnabledFeatures = xess_upscaling_ ? nullptr : &enabled;
    for (const std::string& name : xr_device) {
        if (has_device_extension(physical_, name.c_str())) {
            device_extensions.push_back(name.c_str());
            std::fprintf(stderr, "[xr] vulkan extension %s taken for the headset's runtime\n", name.c_str());
        }
    }
    std::sort(device_extensions.begin(), device_extensions.end(), [](const char* a, const char* b) { return std::strcmp(a, b) < 0; });
    device_extensions.erase(std::unique(device_extensions.begin(), device_extensions.end(),
                                        [](const char* a, const char* b) { return std::strcmp(a, b) == 0; }),
                            device_extensions.end());
    device_info.enabledExtensionCount = static_cast<std::uint32_t>(device_extensions.size());
    device_info.ppEnabledExtensionNames = device_extensions.data();
    enabled_device_extensions_.assign(device_extensions.begin(), device_extensions.end());
    if (vkCreateDevice(physical_, &device_info, nullptr, &device_) != VK_SUCCESS) {
        device_ = VK_NULL_HANDLE;
        return fail("vkCreateDevice failed");
    }
    volkLoadDevice(device_);
    rt_caps_.enabled = rt_enable;
    count_drains();
    if (::galaxy::diagnosing(::galaxy::kDiagnoseGpuPasses)) {
        count_pass_commands();
    }
    fault_reported_.store(false, std::memory_order_relaxed);
    simulated_loss_.store(false, std::memory_order_relaxed);
    loss_was_simulated_ = false;
    pipeline_barrier2_ = sync2_core ? vkCmdPipelineBarrier2 : sync2_extension ? vkCmdPipelineBarrier2KHR : nullptr;
    vkGetDeviceQueue(device_, queue_family_, 0, &queue_);
    {
        // What svc.xr's start holds the headset's runtime against.
        galaxy::xr::Graphics graphics;
        graphics.api = galaxy::xr::Api::Vulkan;
        graphics.vk_instance = instance_;
        graphics.vk_physical_device = physical_;
        graphics.vk_device = device_;
        graphics.vk_queue_family = queue_family_;
        std::vector<std::string> enabled(instance_extensions.begin(), instance_extensions.end());
        enabled.insert(enabled.end(), device_extensions.begin(), device_extensions.end());
        galaxy::xr::set_device(graphics, std::move(enabled));
    }
    if (timeline_wanted) {
        timeline_value_ = core_12 ? vkGetSemaphoreCounterValue : vkGetSemaphoreCounterValueKHR;
        timeline_wait_ = core_12 ? vkWaitSemaphores : vkWaitSemaphoresKHR;
        const auto make = [this](VkSemaphore& semaphore) {
            VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
            type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
            type.initialValue = 0u;
            VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            info.pNext = &type;
            return vkCreateSemaphore(device_, &info, nullptr, &semaphore) == VK_SUCCESS;
        };
        if (timeline_value_ == nullptr || timeline_wait_ == nullptr || !make(timeline_)) {
            timeline_ = VK_NULL_HANDLE;  // the fences
        } else if (transfer_family != UINT32_MAX) {
            transfer_family_ = transfer_family;
            vkGetDeviceQueue(device_, transfer_family, 0, &transfer_queue_);
            if (transfer_queue_ == VK_NULL_HANDLE || !make(transfer_timeline_)) {
                transfer_queue_ = VK_NULL_HANDLE;
                transfer_timeline_ = VK_NULL_HANDLE;
            }
        }
    }
    transfer_submitted_.store(0u, std::memory_order_relaxed);
    if (generation_queues_at != 0u) {
        vkGetDeviceQueue(device_, queue_family_, generation_queues_at, &generation_present_queue_);
        vkGetDeviceQueue(device_, queue_family_, generation_queues_at + 1u, &generation_acquire_queue_);
    }
    if (async_queue_at != 0u) {
        vkGetDeviceQueue(device_, queue_family_, async_queue_at, &async_queue_);
    }
#if defined(_WIN32)
    if (dlss_device) {
        const bool attached =
            streamline_vk::attach(instance_, physical_, device_, queue_family_, 1u, generation_device, optical_flow_family);
        // The surface again, through Streamline: it finds the window from it. The window and its queue support stay the same.
        // Never where it did not take the device: the swap chain is the driver's own then.
        if (attached && streamline_vk::presents_through_streamline() && create_surface && window_surface != VK_NULL_HANDLE) {
            streamline_vk::hook_surface_calls(instance_);
            vkDestroySurfaceKHR(instance_, window_surface, nullptr);
            window_surface = create_surface(instance_);
            if (surface != nullptr) {
                *surface = window_surface;
            }
            if (window_surface == VK_NULL_HANDLE) {
                return fail("the window's surface could not be created");
            }
        }
    }
#endif

    VmaVulkanFunctions functions{};
    functions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    functions.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
    VmaAllocatorCreateInfo allocator_info{};
    allocator_info.vulkanApiVersion = allocator_api_version(app.apiVersion, properties_.apiVersion);
    if (dedicated_extension) {
        allocator_info.flags |= VMA_ALLOCATOR_CREATE_KHR_DEDICATED_ALLOCATION_BIT;
    }
    allocator_info.physicalDevice = physical_;
    allocator_info.device = device_;
    allocator_info.instance = instance_;
    allocator_info.pVulkanFunctions = &functions;
    // Blocks of a large heap: VMA makes the first ones 1/8, 1/4 and 1/2 of this, so a device holds about what it places
    // (2 MB first, against 32 MB with VMA's 256 MB default). Resources larger than half of it (an RGBA8 picture from
    // 1920x1080 on) have memory of their own, given back whole when freed: with 64 MB blocks a 19 MB picture freed left
    // its block 45 MB empty, and VMA keeps one empty block a memory type (2A, the tablet's allocator map: 496 MB of
    // blocks for 312 MB used, 64 + 45 + 45 MB of it in three such blocks; 16 MB blocks: 343 MB).
    allocator_info.preferredLargeHeapBlockSize = VkDeviceSize{16} << 20u;
    if (memory_budget_) {
        allocator_info.flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;
    }
    if (rt_caps_.enabled) {
        // Buffers an acceleration structure is built from are named by device address (core in the device's Vulkan 1.2,
        // which allocator_api_version reports to VMA as the lower of the instance's and the device's).
        allocator_info.flags |= VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
    }
    if (vmaCreateAllocator(&allocator_info, &allocator_) != VK_SUCCESS) {
        allocator_ = nullptr;
        return fail("vmaCreateAllocator failed");
    }
    // The record the tracer's gate and back ends read (rt/rt_caps.h), from what this device was made with.
    set_rt_caps(rt_caps_);
    std::fprintf(stderr, "[vulkan] device=\"%s\" api=%u.%u driver=0x%x validation=%d\n", device_name_.c_str(),
                 VK_API_VERSION_MAJOR(properties_.apiVersion), VK_API_VERSION_MINOR(properties_.apiVersion),
                 properties_.driverVersion, layers.empty() ? 0 : 1);
    std::fprintf(stderr, "[vulkan] driver: %s; workarounds: %s\n", describe(identity_).c_str(),
                 describe(quirks_).c_str());
    std::fprintf(stderr, "[vulkan] frame sync: %s; transfer queue: %s\n",
                 timeline_ != VK_NULL_HANDLE ? "timeline semaphore" : "fences",
                 transfer_queue_ != VK_NULL_HANDLE ? ("family " + std::to_string(transfer_family_)).c_str() : "none");
    if (bindless_) {
        std::fprintf(stderr, "[vulkan] textures: bindless, image array from %u up to %u slots, %u sampler slots (%s)\n",
                     kBindlessTextureSlotsMin, texture_array_max_, kBindlessSamplerSlots, indexing_note.c_str());
    } else {
        std::fprintf(stderr, "[vulkan] textures: bound tables of up to %u maps (%s)\n", table_slots_, indexing_note.c_str());
    }
    std::fprintf(stderr,
                 "[vulkan] features: depth-clamp=%d depth-clip=%d bc=%d "
                 "anisotropy=%d display-timing=%d queues=%u temporal-upscaling=%d frame-generation-queues=%d "
                 "synchronization2=%s device-fault=%s host-image-copy=%d present-wait=%d present-mode-switching=%d pipeline-libraries=%d\n",
                 depth_clamp_, depth_clip_enable_, bc_textures_,
                 sampler_anisotropy_, display_timing_, queue_info.queueCount, temporal_upscaling_ ? 1 : 0,
                 generation_present_queue_ != VK_NULL_HANDLE ? 1 : 0,
                 sync2_core ? "core" : sync2_extension ? "extension" : "off",
                 device_fault_binary_ ? "report+binary" : device_fault_ ? "report" : "off", host_image_copy_ ? 1 : 0,
                 present_wait_ ? 1 : 0, present_mode_switching_ ? 1 : 0, pipeline_libraries_ ? 1 : 0);
    std::fprintf(stderr,
                 "[vulkan] ray tracing: device %s (ray-queries=%d acceleration-structures=%d bindless=%d null-descriptors=%d micromaps=%d "
                 "triangle-ids=%d shaders=%d)\n",
                 rt_caps_.enabled ? "made with it" : "made without it", rt_caps_.ray_queries ? 1 : 0, rt_caps_.acceleration_structures ? 1 : 0,
                 rt_caps_.bindless ? 1 : 0, rt_caps_.empty_slots ? 1 : 0, rt_caps_.micromaps ? 1 : 0, rt_caps_.triangle_ids ? 1 : 0,
                 rt_caps_.shaders ? 1 : 0);
    // The memory BufferPlace chooses from: each heap's size (L: device-local), each type's heap and flags (L device
    // local, V host visible, C coherent, $ cached, Z lazily allocated, P protected).
    {
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceMemoryProperties(physical_, &memory);
        // Resizable BAR: a heap of video memory the CPU maps that is larger than the 256 MB window, beside video memory it cannot.
        constexpr VkMemoryPropertyFlags kMapped =
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        bool large_mapped = false, unmapped_video = false;
        for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
            const VkMemoryPropertyFlags flags = memory.memoryTypes[i].propertyFlags;
            const VkDeviceSize heap_size = memory.memoryHeaps[memory.memoryTypes[i].heapIndex].size;
            large_mapped = large_mapped || ((flags & kMapped) == kMapped && heap_size > (VkDeviceSize{256} << 20u));
            unmapped_video = unmapped_video || ((flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0u &&
                                                (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) == 0u);
        }
        device_mapped_memory_ = large_mapped && unmapped_video;
        std::string text;
        for (std::uint32_t i = 0; i < memory.memoryHeapCount; ++i) {
            const VkMemoryHeap& heap = memory.memoryHeaps[i];
            text += " heap" + std::to_string(i) + '=' + std::to_string(heap.size >> 20u) + "MB" +
                    ((heap.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0u ? "L" : "");
        }
        for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
            const VkMemoryPropertyFlags flags = memory.memoryTypes[i].propertyFlags;
            text += " type" + std::to_string(i) + "=h" + std::to_string(memory.memoryTypes[i].heapIndex) + ':' +
                    ((flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0u ? "L" : "") +
                    ((flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0u ? "V" : "") +
                    ((flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0u ? "C" : "") +
                    ((flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) != 0u ? "$" : "") +
                    ((flags & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) != 0u ? "Z" : "") +
                    ((flags & VK_MEMORY_PROPERTY_PROTECTED_BIT) != 0u ? "P" : "");
        }
        std::fprintf(stderr, "[vulkan] memory:%s; video memory the CPU maps: %s\n", text.c_str(),
                     device_mapped_memory_ ? "yes" : "no");
    }
    return true;
}

void Context::shutdown(bool lost) noexcept {
    const auto began = std::chrono::steady_clock::now();
    const auto since = [](std::chrono::steady_clock::time_point then) {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - then).count();
    };
    rt_caps_ = RtCaps{};
    set_rt_caps(rt_caps_);
    if (device_ != VK_NULL_HANDLE) {
        const galaxy::NamedWait waiting("vkDeviceWaitIdle");
        vkDeviceWaitIdle(device_);
        release_shared_pipeline_cache();
    }
    const double idle_ms = since(began);
#if defined(_WIN32)
    streamline_vk::shutdown();
#endif
    const double streamline_ms = since(began) - idle_ms;
    release_wait();  // what collect() gave the release worker, before the allocator and the device go
    {
        std::lock_guard<std::mutex> lock(deferred_mutex_);
        for (Deferred& deferred : deferred_) {
            deferred.destroy();
        }
        deferred_.clear();
    }
    {
        std::lock_guard<std::mutex> lock(submit_mutex_);
        for (const Pending& pending : pending_) {
            vkDestroyFence(device_, pending.fence, nullptr);
        }
        for (const VkFence fence : free_fences_) {
            vkDestroyFence(device_, fence, nullptr);
        }
        pending_.clear();
        completed_ = submitted_.load(std::memory_order_acquire);
        free_fences_.clear();
    }
    if (device_ != VK_NULL_HANDLE) {
        if (timeline_ != VK_NULL_HANDLE) {
            vkDestroySemaphore(device_, timeline_, nullptr);
        }
        if (transfer_timeline_ != VK_NULL_HANDLE) {
            vkDestroySemaphore(device_, transfer_timeline_, nullptr);
        }
    }
    timeline_ = VK_NULL_HANDLE;
    transfer_timeline_ = VK_NULL_HANDLE;
    transfer_queue_ = VK_NULL_HANDLE;
    timeline_value_ = nullptr;
    timeline_wait_ = nullptr;
    transfer_submitted_.store(0u, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(address_mutex_);
        for (auto& page : address_pages_) delete page.exchange(nullptr, std::memory_order_relaxed);
        free_address_ids_.clear();
        next_address_id_ = 1u;
    }
    if (allocator_ != nullptr) {
        vmaDestroyAllocator(allocator_);
        allocator_ = nullptr;
    }
    const double memory_ms = since(began) - idle_ms - streamline_ms;
    if (device_ != VK_NULL_HANDLE && (retiring() || lost)) {
        const bool compiles = retiring();
        // The old device's own functions: volk's are the new device's once it is made.
        const auto destroy_cache = reinterpret_cast<PFN_vkDestroyPipelineCache>(vkGetDeviceProcAddr(device_, "vkDestroyPipelineCache"));
        const auto destroy_device = reinterpret_cast<PFN_vkDestroyDevice>(vkGetDeviceProcAddr(device_, "vkDestroyDevice"));
        if (compiles) {
            std::fprintf(stderr, "[vulkan] the lost device still compiles: it goes when that is done, and the new one is made %s\n",
                         kLostDeviceFirst ? "after it" : "beside it");
        }
        std::promise<void> go, rested;
        retired_.emplace_back([go = go.get_future(), rested = rested.get_future(), finish = std::exchange(finish_retired_, {}), caches = std::exchange(retired_caches_, {}), device = device_,
                               instance = instance_, messenger = messenger_, destroy_cache, destroy_device,
                               destroy_messenger = vkDestroyDebugUtilsMessengerEXT, destroy_instance = vkDestroyInstance, &ended = retired_ended_] {
            for (const std::function<void()>& step : finish) {
                step();
            }
            // Only once the new device is made (but see kLostDeviceFirst). NVIDIA's driver ends with a process's last
            // device, and waits for threads of its own then: up to 26 s with every processor busy, and no instance is made
            // meanwhile (F-003). Beside another device the same end takes a tenth of a second.
            go.wait();
            (void)rested.wait_for(kLostDeviceRest);
            const auto began = std::chrono::steady_clock::now();
            core::RestoreThreads lifted;  // the new device's calls wait behind what follows
#if defined(_WIN32)
            (void)SetThreadPriority(GetCurrentThread(), core::RestoreThreads::kLifted);
#endif
            for (const VkPipelineCache cache : caches) {
                destroy_cache(device, cache, nullptr);
            }
            destroy_device(device, nullptr);
            if (messenger != VK_NULL_HANDLE) {
                destroy_messenger(instance, messenger, nullptr);
            }
            destroy_instance(instance, nullptr);
            const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
            std::fprintf(stderr, "[vulkan] the lost device is gone, its end took %.0f ms (%zu threads lifted)\n", took, lifted.end());
            ended.fetch_add(1u, std::memory_order_release);
        });
        held_.push_back(std::move(go));
        resting_.push_back(std::move(rested));
        std::fprintf(stderr, "[vulkan] the lost device's end: idle and cache %.0f ms, Streamline %.0f, its memory %.0f; it goes %s\n",
                     idle_ms, streamline_ms, memory_ms, kLostDeviceFirst ? "now" : "once the new one is made");
        device_ = VK_NULL_HANDLE;
        instance_ = VK_NULL_HANDLE;
        messenger_ = VK_NULL_HANDLE;
        pipeline_barrier2_ = nullptr;
        if constexpr (kLostDeviceFirst) {
            join_retired();
        }
    }
    if (device_ != VK_NULL_HANDLE) {
        vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
        pipeline_barrier2_ = nullptr;
    }
    if (messenger_ != VK_NULL_HANDLE) {
        vkDestroyDebugUtilsMessengerEXT(instance_, messenger_, nullptr);
        messenger_ = VK_NULL_HANDLE;
    }
    if (instance_ != VK_NULL_HANDLE) {
        vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    }
    physical_ = VK_NULL_HANDLE;
    queue_ = VK_NULL_HANDLE;
    async_queue_ = VK_NULL_HANDLE;
    async_wait_ = VK_NULL_HANDLE;
    async_wait_value_ = 0u;
}

void Context::retire_with(std::function<void()> finish) { finish_retired_.push_back(std::move(finish)); }

void Context::let_retired_go() noexcept {
    for (std::promise<void>& go : held_) {
        go.set_value();
    }
    held_.clear();
}

void Context::join_retired() noexcept {
    let_retired_go();
    for (std::promise<void>& rested : resting_) {
        rested.set_value();
    }
    resting_.clear();
    for (std::thread& thread : retired_) {
        thread.join();
    }
    retired_.clear();
}

void Context::wait_next_submit(VkSemaphore timeline, std::uint64_t value) noexcept {
    std::lock_guard<std::mutex> lock(submit_mutex_);
    async_wait_ = timeline;
    async_wait_value_ = value;
}

std::uint64_t Context::submit(std::span<const VkCommandBuffer> commands, VkSemaphore wait_semaphore,
                              VkPipelineStageFlags wait_stage, VkSemaphore signal_semaphore, std::uint64_t transfer_wait) {
    std::lock_guard<std::mutex> lock(submit_mutex_);
    const bool timeline = timeline_ != VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    if (!timeline) {
        // A free fence may still be in a wait() that read it before it signalled; reset none while one is.
        if (!free_fences_.empty() && waiters_ == 0) {
            fence = free_fences_.back();
            free_fences_.pop_back();
            check(vkResetFences(device_, 1, &fence), "vkResetFences");
        } else {
            VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            check(vkCreateFence(device_, &fence_info, nullptr, &fence), "vkCreateFence");
        }
    }
    const std::uint64_t value = submitted_.load(std::memory_order_relaxed) + 1u;
    // The waits (the swap chain image's, then the transfer queue's) and the signals (this submission's value on the timeline
    // semaphore, then the present semaphore); a binary semaphore's value is ignored.
    std::array<VkSemaphore, 3> waits{};
    std::array<VkPipelineStageFlags, 3> wait_stages{};
    std::array<std::uint64_t, 3> wait_values{};
    std::uint32_t wait_count = 0u;
    if (wait_semaphore != VK_NULL_HANDLE) {
        waits[wait_count] = wait_semaphore;
        wait_stages[wait_count] = wait_stage;
        ++wait_count;
    }
    if (transfer_wait != 0u && transfer_timeline_ != VK_NULL_HANDLE) {
        // The copies' textures are acquired by barriers at the start of the batch (the draws, the tracer's passes, or a later copy into them).
        waits[wait_count] = transfer_timeline_;
        wait_stages[wait_count] =
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
        wait_values[wait_count] = transfer_wait;
        ++wait_count;
    }
    // The tracer's async compute (wait_next_submit), before the stages that read what it wrote: the tracer's passes and its
    // structures' builds alone. No draw reads the water's images or streams, so the frame's raster work runs beside it.
    const bool async_wait = async_wait_ != VK_NULL_HANDLE && async_wait_value_ != 0u;
    if (async_wait) {
        waits[wait_count] = async_wait_;
        wait_stages[wait_count] = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        wait_values[wait_count] = async_wait_value_;
        ++wait_count;
        async_wait_ = VK_NULL_HANDLE;
        async_wait_value_ = 0u;
    }
    std::array<VkSemaphore, 2> signals{};
    std::array<std::uint64_t, 2> signal_values{};
    std::uint32_t signal_count = 0u;
    if (timeline) {
        signals[signal_count] = timeline_;
        signal_values[signal_count] = value;
        ++signal_count;
    }
    if (signal_semaphore != VK_NULL_HANDLE) {
        signals[signal_count++] = signal_semaphore;
    }
    VkTimelineSemaphoreSubmitInfo timeline_info{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    timeline_info.waitSemaphoreValueCount = wait_count;
    timeline_info.pWaitSemaphoreValues = wait_values.data();
    timeline_info.signalSemaphoreValueCount = signal_count;
    timeline_info.pSignalSemaphoreValues = signal_values.data();
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.pNext = timeline || transfer_wait != 0u || async_wait ? &timeline_info : nullptr;
    submit.commandBufferCount = static_cast<std::uint32_t>(commands.size());
    submit.pCommandBuffers = commands.data();
    submit.waitSemaphoreCount = wait_count;
    submit.pWaitSemaphores = waits.data();
    submit.pWaitDstStageMask = wait_stages.data();
    submit.signalSemaphoreCount = signal_count;
    submit.pSignalSemaphores = signals.data();
    const std::int64_t cpu_start = thread_cpu_ns();
    VkResult result = VK_ERROR_DEVICE_LOST;
    if (simulated_loss_.exchange(false, std::memory_order_acq_rel)) {
        loss_was_simulated_ = true;  // a host extension's lose_gpu_device: the commands are not submitted
        // The device is alive all the same: what was submitted before ends here, as a lost device's has. Left running, the
        // recovery freed the tracer's objects under it (rt_stop, before any drain): a submission still waiting for the async
        // compute's semaphore then waited for ever, and vkDeviceWaitIdle with it (RTX 4070, Linux; DUO1/F-027).
        const galaxy::NamedWait waiting("vkDeviceWaitIdle");
        (void)vkDeviceWaitIdle(device_);
    } else {
        const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::Submit);
        const galaxy::NamedWait waiting("vkQueueSubmit");
        result = vkQueueSubmit(queue_, 1, &submit, fence);
    }
    note_driver_cpu(DriverCall::Submit, thread_cpu_ns() - cpu_start);
    if (result != VK_SUCCESS) {
        if (fence != VK_NULL_HANDLE) {
            free_fences_.push_back(fence);
        }
        check(result, "vkQueueSubmit");
    }
    if (!timeline) {
        pending_.push_back({value, fence});
    }
    submitted_.store(value, std::memory_order_release);
    return value;
}

std::uint64_t Context::submit_transfer(VkCommandBuffer commands) {
    if (transfer_queue_ == VK_NULL_HANDLE) {
        throw std::runtime_error("[vulkan] no transfer queue");
    }
    std::lock_guard<std::mutex> lock(submit_mutex_);
    const std::uint64_t value = transfer_submitted_.load(std::memory_order_relaxed) + 1u;
    VkTimelineSemaphoreSubmitInfo timeline_info{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    timeline_info.signalSemaphoreValueCount = 1u;
    timeline_info.pSignalSemaphoreValues = &value;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.pNext = &timeline_info;
    submit.commandBufferCount = 1u;
    submit.pCommandBuffers = &commands;
    submit.signalSemaphoreCount = 1u;
    submit.pSignalSemaphores = &transfer_timeline_;
    const std::int64_t cpu_start = thread_cpu_ns();
    const galaxy::NamedWait waiting("vkQueueSubmit (transfer)");
    const VkResult result = vkQueueSubmit(transfer_queue_, 1, &submit, VK_NULL_HANDLE);
    note_driver_cpu(DriverCall::Submit, thread_cpu_ns() - cpu_start);
    check(result, "vkQueueSubmit (transfer)");
    transfer_submitted_.store(value, std::memory_order_release);
    return value;
}

std::uint64_t Context::transfer_completed() {
    if (transfer_timeline_ == VK_NULL_HANDLE) {
        return 0u;
    }
    std::uint64_t value = 0u;
    const VkResult status = timeline_value_(device_, transfer_timeline_, &value);
    if (status == VK_ERROR_DEVICE_LOST) {
        report_device_fault("vkGetSemaphoreCounterValue (transfer)");
    }
    return status == VK_SUCCESS ? value : 0u;
}

bool Context::wait_transfer(std::uint64_t value, std::uint64_t timeout_ns) {
    if (value == 0u || transfer_timeline_ == VK_NULL_HANDLE) {
        return true;
    }
    if (value > transfer_submitted_.load(std::memory_order_acquire)) {
        return false;  // never submitted
    }
    VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    info.semaphoreCount = 1u;
    info.pSemaphores = &transfer_timeline_;
    info.pValues = &value;
    const std::int64_t cpu_start = thread_cpu_ns();
    const galaxy::NamedWait waiting("vkWaitSemaphores");
    const VkResult result = timeline_wait_(device_, &info, timeout_ns);
    note_driver_cpu(DriverCall::Wait, thread_cpu_ns() - cpu_start);
    if (result == VK_ERROR_DEVICE_LOST) {
        report_device_fault("vkWaitSemaphores (transfer)");
    }
    return result == VK_SUCCESS;
}

std::uint64_t Context::completed_value() {
    std::lock_guard<std::mutex> lock(submit_mutex_);
    if (timeline_ != VK_NULL_HANDLE) {
        const std::int64_t poll_start = thread_cpu_ns();
        std::uint64_t value = 0u;
        const VkResult status = timeline_value_(device_, timeline_, &value);
        note_driver_cpu(DriverCall::Poll, thread_cpu_ns() - poll_start);
        if (status == VK_SUCCESS) {
            completed_ = std::max(completed_, std::min(value, submitted_.load(std::memory_order_acquire)));
        } else if (status == VK_ERROR_DEVICE_LOST) {
            report_device_fault("vkGetSemaphoreCounterValue");
        }
        return completed_;
    }
    std::size_t done = 0;
    const std::int64_t cpu_start = thread_cpu_ns();
    while (done < pending_.size()) {
        const VkResult status = vkGetFenceStatus(device_, pending_[done].fence);
        if (status != VK_SUCCESS) {
            // Not done, or an error the next submit or wait throws; a lost device is reported here, without throwing.
            if (status == VK_ERROR_DEVICE_LOST) {
                report_device_fault("vkGetFenceStatus");
            }
            break;
        }
        completed_ = pending_[done].value;
        free_fences_.push_back(pending_[done].fence);
        ++done;
    }
    note_driver_cpu(DriverCall::Poll, thread_cpu_ns() - cpu_start);
    pending_.erase(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(done));
    return completed_;
}

bool Context::wait(std::uint64_t value, std::uint64_t timeout_ns) {
    if (timeline_ != VK_NULL_HANDLE) {
        {
            std::lock_guard<std::mutex> lock(submit_mutex_);
            if (value <= completed_) {
                return true;
            }
            if (value > submitted_.load(std::memory_order_acquire)) {
                return false;  // never submitted
            }
        }
        VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
        info.semaphoreCount = 1u;
        info.pSemaphores = &timeline_;
        info.pValues = &value;
        const std::int64_t cpu_start = thread_cpu_ns();
        const galaxy::NamedWait waiting("vkWaitSemaphores");
        const VkResult result = timeline_wait_(device_, &info, timeout_ns);
        note_driver_cpu(DriverCall::Wait, thread_cpu_ns() - cpu_start);
        if (result != VK_SUCCESS) {
            if (result == VK_ERROR_DEVICE_LOST) {
                report_device_fault("vkWaitSemaphores");
            }
            return false;
        }
        static_cast<void>(completed_value());
        return true;
    }
    VkFence fence = VK_NULL_HANDLE;
    {
        std::lock_guard<std::mutex> lock(submit_mutex_);
        if (value <= completed_) {
            return true;
        }
        for (const Pending& pending : pending_) {
            if (pending.value >= value) {
                fence = pending.fence;
                break;
            }
        }
        if (fence == VK_NULL_HANDLE) {
            return false;  // never submitted
        }
        ++waiters_;
    }
    const std::int64_t cpu_start = thread_cpu_ns();
    const galaxy::NamedWait waiting("vkWaitForFences");
    const VkResult result = vkWaitForFences(device_, 1, &fence, VK_TRUE, timeout_ns);
    note_driver_cpu(DriverCall::Wait, thread_cpu_ns() - cpu_start);
    {
        std::lock_guard<std::mutex> lock(submit_mutex_);
        --waiters_;
    }
    if (result != VK_SUCCESS) {
        if (result == VK_ERROR_DEVICE_LOST) {
            report_device_fault("vkWaitForFences");
        }
        return false;
    }
    static_cast<void>(completed_value());
    return true;
}

namespace {

// --diagnostics gpu-passes: volk's draw and attachment clear pointers wrapped to count (Context::pass_commands).
std::atomic<std::uint64_t> g_pass_commands{0};
PFN_vkCmdDraw g_draw = nullptr;
PFN_vkCmdDrawIndexed g_draw_indexed = nullptr;
PFN_vkCmdDrawIndirect g_draw_indirect = nullptr;
PFN_vkCmdDrawIndexedIndirect g_draw_indexed_indirect = nullptr;
PFN_vkCmdClearAttachments g_clear_attachments = nullptr;

void VKAPI_PTR counted_draw(VkCommandBuffer c, std::uint32_t n, std::uint32_t i, std::uint32_t v, std::uint32_t f) {
    g_pass_commands.fetch_add(1u, std::memory_order_relaxed);
    g_draw(c, n, i, v, f);
}
void VKAPI_PTR counted_draw_indexed(VkCommandBuffer c, std::uint32_t n, std::uint32_t i, std::uint32_t x, std::int32_t v,
                                    std::uint32_t f) {
    g_pass_commands.fetch_add(1u, std::memory_order_relaxed);
    g_draw_indexed(c, n, i, x, v, f);
}
void VKAPI_PTR counted_draw_indirect(VkCommandBuffer c, VkBuffer b, VkDeviceSize o, std::uint32_t n, std::uint32_t s) {
    g_pass_commands.fetch_add(1u, std::memory_order_relaxed);
    g_draw_indirect(c, b, o, n, s);
}
void VKAPI_PTR counted_draw_indexed_indirect(VkCommandBuffer c, VkBuffer b, VkDeviceSize o, std::uint32_t n,
                                             std::uint32_t s) {
    g_pass_commands.fetch_add(1u, std::memory_order_relaxed);
    g_draw_indexed_indirect(c, b, o, n, s);
}
void VKAPI_PTR counted_clear_attachments(VkCommandBuffer c, std::uint32_t n, const VkClearAttachment* a, std::uint32_t r,
                                         const VkClearRect* rects) {
    g_pass_commands.fetch_add(1u, std::memory_order_relaxed);
    g_clear_attachments(c, n, a, r, rects);
}

// After volkLoadDevice, which sets the pointers again.
void count_pass_commands() noexcept {
    g_draw = vkCmdDraw;
    vkCmdDraw = counted_draw;
    g_draw_indexed = vkCmdDrawIndexed;
    vkCmdDrawIndexed = counted_draw_indexed;
    g_draw_indirect = vkCmdDrawIndirect;
    vkCmdDrawIndirect = counted_draw_indirect;
    g_draw_indexed_indirect = vkCmdDrawIndexedIndirect;
    vkCmdDrawIndexedIndirect = counted_draw_indexed_indirect;
    g_clear_attachments = vkCmdClearAttachments;
    vkCmdClearAttachments = counted_clear_attachments;
}

// GPU drains in play (gpu_drains.h): volk's two wait-idle pointers wrapped, so a drain made through either is counted
// wherever it is made (the FFX library's through ffx_vk_forward too); none is skipped.
PFN_vkDeviceWaitIdle g_device_wait_idle = nullptr;
PFN_vkQueueWaitIdle g_queue_wait_idle = nullptr;

VkResult VKAPI_PTR counted_device_wait_idle(VkDevice device) {
    gpu_drains::note("vulkan", "vkDeviceWaitIdle");
    return g_device_wait_idle(device);
}
VkResult VKAPI_PTR counted_queue_wait_idle(VkQueue queue) {
    gpu_drains::note("vulkan", "vkQueueWaitIdle");
    return g_queue_wait_idle(queue);
}

// After volkLoadDevice, which sets the pointers again.
void count_drains() noexcept {
    if (vkDeviceWaitIdle != counted_device_wait_idle) {
        g_device_wait_idle = vkDeviceWaitIdle;
        vkDeviceWaitIdle = counted_device_wait_idle;
    }
    if (vkQueueWaitIdle != counted_queue_wait_idle) {
        g_queue_wait_idle = vkQueueWaitIdle;
        vkQueueWaitIdle = counted_queue_wait_idle;
    }
}

const char* fault_address_type(VkDeviceFaultAddressTypeEXT type) noexcept {
    switch (type) {
    case VK_DEVICE_FAULT_ADDRESS_TYPE_NONE_EXT: return "none";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_READ_INVALID_EXT: return "invalid read";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_WRITE_INVALID_EXT: return "invalid write";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_EXECUTE_INVALID_EXT: return "invalid execute";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_UNKNOWN_EXT: return "instruction pointer, unknown";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_INVALID_EXT: return "instruction pointer, invalid";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_FAULT_EXT: return "instruction pointer, fault";
    default: return "unknown";
    }
}

}  // namespace

std::uint64_t Context::pass_commands() noexcept {
    return g_pass_commands.load(std::memory_order_relaxed);
}

// vkGetDeviceFaultInfoEXT twice, as the extension asks: the counts first, then the arrays sized by them (capped, so a driver
// that reports a huge count cannot make this allocate without end).
void Context::report_device_fault(const char* where) noexcept {
    if (!device_fault_ || device_ == VK_NULL_HANDLE || vkGetDeviceFaultInfoEXT == nullptr || loss_was_simulated_ ||
        fault_reported_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    try {
        VkDeviceFaultCountsEXT counts{VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
        const VkResult first = vkGetDeviceFaultInfoEXT(device_, &counts, nullptr);
        if (first < VK_SUCCESS) {
            std::fprintf(stderr, "[vulkan] device fault after %s: the counts failed (VkResult %d)\n", where, static_cast<int>(first));
            return;
        }
        std::fprintf(stderr, "[vulkan] device fault after %s: %u address infos, %u vendor infos, %llu bytes of vendor binary\n",
                     where, counts.addressInfoCount, counts.vendorInfoCount, static_cast<unsigned long long>(counts.vendorBinarySize));
        constexpr std::uint32_t kMaxInfos = 256u;
        constexpr VkDeviceSize kMaxBinary = VkDeviceSize{64} << 20u;
        std::vector<VkDeviceFaultAddressInfoEXT> addresses(std::min(counts.addressInfoCount, kMaxInfos));
        std::vector<VkDeviceFaultVendorInfoEXT> vendors(std::min(counts.vendorInfoCount, kMaxInfos));
        std::vector<unsigned char> binary;
        if (device_fault_binary_ && counts.vendorBinarySize != 0u && counts.vendorBinarySize <= kMaxBinary) {
            binary.resize(static_cast<std::size_t>(counts.vendorBinarySize));
        }
        VkDeviceFaultCountsEXT sizes{VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
        sizes.addressInfoCount = static_cast<std::uint32_t>(addresses.size());
        sizes.vendorInfoCount = static_cast<std::uint32_t>(vendors.size());
        sizes.vendorBinarySize = binary.size();
        VkDeviceFaultInfoEXT info{VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT};
        info.pAddressInfos = addresses.empty() ? nullptr : addresses.data();
        info.pVendorInfos = vendors.empty() ? nullptr : vendors.data();
        info.pVendorBinaryData = binary.empty() ? nullptr : binary.data();
        const VkResult second = vkGetDeviceFaultInfoEXT(device_, &sizes, &info);
        if (second < VK_SUCCESS) {
            std::fprintf(stderr, "[vulkan] device fault: the details failed (VkResult %d)\n", static_cast<int>(second));
            return;
        }
        info.description[VK_MAX_DESCRIPTION_SIZE - 1u] = '\0';
        std::fprintf(stderr, "[vulkan] device fault: %s\n", info.description);
        for (std::uint32_t i = 0; i < sizes.addressInfoCount && i < addresses.size(); ++i) {
            const VkDeviceFaultAddressInfoEXT& address = addresses[i];
            // The address is exact to the precision (a power of two): the fault lies in that aligned range.
            const std::uint64_t low = address.addressPrecision > 1u ? address.reportedAddress & ~(address.addressPrecision - 1u)
                                                                    : address.reportedAddress;
            const std::uint64_t high = address.addressPrecision > 1u ? low + address.addressPrecision - 1u : address.reportedAddress;
            std::fprintf(stderr, "[vulkan] device fault address %u: %s at 0x%llx (0x%llx to 0x%llx, precision %llu)\n", i,
                         fault_address_type(address.addressType), static_cast<unsigned long long>(address.reportedAddress),
                         static_cast<unsigned long long>(low), static_cast<unsigned long long>(high),
                         static_cast<unsigned long long>(address.addressPrecision));
        }
        for (std::uint32_t i = 0; i < sizes.vendorInfoCount && i < vendors.size(); ++i) {
            VkDeviceFaultVendorInfoEXT& vendor = vendors[i];
            vendor.description[VK_MAX_DESCRIPTION_SIZE - 1u] = '\0';
            std::fprintf(stderr, "[vulkan] device fault vendor %u: %s code=0x%llx data=0x%llx\n", i, vendor.description,
                         static_cast<unsigned long long>(vendor.vendorFaultCode), static_cast<unsigned long long>(vendor.vendorFaultData));
        }
        // The vendor's own binary, for its tools: beside the run log (the settings folder's logs).
        if (!binary.empty() && sizes.vendorBinarySize != 0u && sizes.vendorBinarySize <= binary.size()) {
            const std::filesystem::path folder = ::galaxy::runtime_settings_folder() / "logs";
            std::error_code error;
            std::filesystem::create_directories(folder, error);
            const std::filesystem::path file =
                folder / ("device_fault_" + std::to_string(properties_.vendorID) + "_" + std::to_string(properties_.deviceID) + ".bin");
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            if (out) {
                out.write(reinterpret_cast<const char*>(binary.data()), static_cast<std::streamsize>(sizes.vendorBinarySize));
                std::fprintf(stderr, "[vulkan] device fault vendor binary: %llu bytes, %s\n",
                             static_cast<unsigned long long>(sizes.vendorBinarySize), galaxy::path_text(file).c_str());
            }
        }
    } catch (...) {
    }
}

std::uint64_t Context::submit_frame(std::span<const VkCommandBuffer> commands, VkSemaphore wait_semaphore,
                                    VkPipelineStageFlags wait_stage, VkSemaphore signal_semaphore,
                                    std::uint64_t transfer_wait) {
    const std::uint64_t value = submit(commands, wait_semaphore, wait_stage, signal_semaphore, transfer_wait);
    std::lock_guard<std::mutex> lock(deferred_mutex_);
    for (Deferred& deferred : deferred_) {
        if (deferred.value == 0u) {
            deferred.value = value;
        }
    }
    return value;
}

void Context::defer(std::function<void()> destroy, bool on_worker) {
    // Commands recorded into the open frame may name the object: it waits for that frame's submission (a peek or
    // one-time submission in between carries none of them).
    std::lock_guard<std::mutex> lock(deferred_mutex_);
    deferred_.push_back({0u, std::move(destroy), transfer_submitted_.load(std::memory_order_acquire), on_worker});
}

void Context::collect() {
    const std::uint64_t completed = completed_value();
    // What the transfer queue copied into or from goes after it has passed the copies submitted before the release.
    const std::uint64_t transfer_done = transfer_timeline_ != VK_NULL_HANDLE ? transfer_completed() : ~std::uint64_t{0};
    std::vector<Deferred> due;
    {
        std::lock_guard<std::mutex> lock(deferred_mutex_);
        auto split = std::stable_partition(deferred_.begin(), deferred_.end(), [completed, transfer_done](const Deferred& d) {
            return d.value == 0u || d.value > completed || d.transfer > transfer_done;
        });
        due.assign(std::make_move_iterator(split), std::make_move_iterator(deferred_.end()));
        deferred_.erase(split, deferred_.end());
    }
    // Images and buffers with their memory on the release worker: freeing an allocation takes 1 to 2 ms of driver and
    // kernel (R-009, an upload ring's old buffer).
    std::vector<std::function<void()>> released;
    for (Deferred& deferred : due) {
        if (deferred.on_worker) {
            released.push_back(std::move(deferred.destroy));
        } else {
            deferred.destroy();
        }
    }
    if (!released.empty()) {
        release_later([released = std::move(released)] {
            for (const std::function<void()>& destroy : released) destroy();
        });
    }
}

std::shared_ptr<Texture> Context::create_texture(std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                                                 VkFormat format, VkImageUsageFlags usage, bool render_target,
                                                 const char* name, VkSampleCountFlagBits samples, VkResult* refusal) {
    const auto refused = [refusal](VkResult why) {
        if (refusal != nullptr) {
            *refusal = why;
        }
        return std::shared_ptr<Texture>{};
    };
    refused(VK_SUCCESS);
    auto texture = std::make_shared<Texture>();
    VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = format;
    image_info.extent = {width, height, 1};
    image_info.mipLevels = levels;
    image_info.arrayLayers = 1;
    image_info.samples = samples;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = usage;
    image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo alloc_info{};
    alloc_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VmaAllocationInfo allocated{};
    VkResult result = VK_ERROR_FEATURE_NOT_PRESENT;
    if ((usage & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT) != 0u) {
        // Lazily allocated memory where the device has a type of it (tile-based GPUs), else as any image.
        VmaAllocationCreateInfo lazy{};
        lazy.usage = VMA_MEMORY_USAGE_GPU_LAZILY_ALLOCATED;
        lazy.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
        result = vmaCreateImage(allocator_, &image_info, &lazy, &texture->image, &texture->allocation, &allocated);
    }
    if (result != VK_SUCCESS) {
        result = vmaCreateImage(allocator_, &image_info, &alloc_info, &texture->image, &texture->allocation, &allocated);
    }
    if (result != VK_SUCCESS) {
        return refused(result);
    }
    name_allocation(texture->allocation, name);
    texture->format = format;
    texture->width = width;
    texture->height = height;
    texture->levels = levels;
    texture->usage = image_info.usage;
    texture->allocation_bytes = allocated.size;
    const bool depth = format == VK_FORMAT_D32_SFLOAT || format == VK_FORMAT_D24_UNORM_S8_UINT ||
        format == VK_FORMAT_D32_SFLOAT_S8_UINT || format == VK_FORMAT_D16_UNORM;
    VkImageViewCreateInfo view_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view_info.image = texture->image;
    view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_info.format = format;
    view_info.subresourceRange = {static_cast<VkImageAspectFlags>(depth ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                                         : VK_IMAGE_ASPECT_COLOR_BIT),
                                  0, levels, 0, 1};
    if ((usage & VK_IMAGE_USAGE_SAMPLED_BIT) != 0u) {
        result = vkCreateImageView(device_, &view_info, nullptr, &texture->view);
        if (result != VK_SUCCESS) {
            return refused(result);
        }
    }
    if (render_target) {
        view_info.subresourceRange.levelCount = 1;
        if (format == VK_FORMAT_D24_UNORM_S8_UINT || format == VK_FORMAT_D32_SFLOAT_S8_UINT) {
            view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
        }
        result = vkCreateImageView(device_, &view_info, nullptr, &texture->target_view);
        if (result != VK_SUCCESS) {
            return refused(result);
        }
    }
    if (name != nullptr) {
        set_name(VK_OBJECT_TYPE_IMAGE, reinterpret_cast<std::uint64_t>(texture->image), name);
    }
    return texture;
}

bool Context::grey_view(Texture& texture) const {
    VkImageViewCreateInfo view_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view_info.image = texture.image;
    view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_info.format = VK_FORMAT_R8_UNORM;
    view_info.components = {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R,
                            VK_COMPONENT_SWIZZLE_R};
    view_info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, texture.levels, 0, 1};
    VkImageView view = VK_NULL_HANDLE;
    if (vkCreateImageView(device_, &view_info, nullptr, &view) != VK_SUCCESS) {
        return false;
    }
    if (texture.view != VK_NULL_HANDLE) {
        vkDestroyImageView(device_, texture.view, nullptr);
    }
    texture.view = view;
    return true;
}

bool Context::device_memory_budget(std::uint64_t& usage, std::uint64_t& budget) const noexcept {
    usage = budget = 0u;
    if (memory_budget_ && physical_ != VK_NULL_HANDLE) {
        // The driver's own figures, whole-process and whoever else is on the card, by the renderers' rule (at most ten
        // reads a second).
        const std::int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch()).count();
        const auto ask = [this](std::uint64_t& used, std::uint64_t& largest) {
            VkPhysicalDeviceMemoryBudgetPropertiesEXT extension{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
            VkPhysicalDeviceMemoryProperties2 memory2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
            memory2.pNext = &extension;
            vkGetPhysicalDeviceMemoryProperties2(physical_, &memory2);
            // The largest device-local heap holds the render targets (the only one on most devices).
            for (std::uint32_t i = 0; i < memory2.memoryProperties.memoryHeapCount; ++i) {
                if ((memory2.memoryProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0u &&
                    extension.heapBudget[i] > largest) {
                    largest = extension.heapBudget[i];
                    used = extension.heapUsage[i];
                }
            }
            return true;
        };
        if (memory_reading_.read(now, false, ask, usage, budget)) {
            return true;
        }
        usage = budget = 0u;
    }
    if (allocator_ == nullptr) {
        return false;
    }
    // The allocator's copy of the heaps, read from the driver once when it was made (no heap size limit is given to it).
    const VkPhysicalDeviceMemoryProperties* properties = nullptr;
    vmaGetMemoryProperties(allocator_, &properties);
    const VkPhysicalDeviceMemoryProperties& memory = *properties;
    std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> budgets{};
    vmaGetHeapBudgets(allocator_, budgets.data());
    // The largest device-local heap holds the render targets (the only one on most devices).
    for (std::uint32_t i = 0; i < memory.memoryHeapCount; ++i) {
        if ((memory.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0u && budgets[i].budget > budget) {
            budget = budgets[i].budget;
            usage = budgets[i].usage;
        }
    }
    return budget != 0u;
}

bool Context::heap_stats(HeapStats& device_local, HeapStats& other) const noexcept {
    device_local = HeapStats{};
    other = HeapStats{};
    if (allocator_ == nullptr) {
        return false;
    }
    // The allocator's copy of the heaps, read from the driver once when it was made (no heap size limit is given to it).
    const VkPhysicalDeviceMemoryProperties* properties = nullptr;
    vmaGetMemoryProperties(allocator_, &properties);
    const VkPhysicalDeviceMemoryProperties& memory = *properties;
    std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> budgets{};
    vmaGetHeapBudgets(allocator_, budgets.data());
    VkDeviceSize largest = 0u;
    std::uint32_t chosen = VK_MAX_MEMORY_HEAPS;
    for (std::uint32_t i = 0; i < memory.memoryHeapCount; ++i) {
        if ((memory.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0u && memory.memoryHeaps[i].size > largest) {
            largest = memory.memoryHeaps[i].size;
            chosen = i;
        }
    }
    for (std::uint32_t i = 0; i < memory.memoryHeapCount; ++i) {
        const VmaStatistics& heap = budgets[i].statistics;
        HeapStats& into = i == chosen ? device_local : other;
        into.block_bytes += heap.blockBytes;
        into.allocation_bytes += heap.allocationBytes;
        into.blocks += heap.blockCount;
        into.allocations += heap.allocationCount;
    }
    return true;
}

void Context::name_allocation(VmaAllocation_T* allocation, const char* name) const noexcept {
    // --diagnostics memory only: the allocator copies the name (a string per allocation), which allocator_map shows.
    if (allocation != nullptr && name != nullptr && ::galaxy::diagnosing(::galaxy::kDiagnoseMemory)) {
        vmaSetAllocationName(allocator_, allocation, name);
    }
}

std::string Context::allocator_map() const {
    if (allocator_ == nullptr) {
        return {};
    }
    char* text = nullptr;
    vmaBuildStatsString(allocator_, &text, VK_TRUE);
    std::string out = text != nullptr ? text : "";
    vmaFreeStatsString(allocator_, text);
    for (char& c : out) {
        if (c == '\n' || c == '\r' || c == '\t') {
            c = ' ';
        }
    }
    return out;
}

std::string Context::driver_heaps() const {
    if (!memory_budget_ || physical_ == VK_NULL_HANDLE) {
        return {};
    }
    VkPhysicalDeviceMemoryBudgetPropertiesEXT extension{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    VkPhysicalDeviceMemoryProperties2 memory2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
    memory2.pNext = &extension;
    vkGetPhysicalDeviceMemoryProperties2(physical_, &memory2);
    std::string out;
    char row[96];
    for (std::uint32_t i = 0; i < memory2.memoryProperties.memoryHeapCount; ++i) {
        const bool local = (memory2.memoryProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0u;
        std::snprintf(row, sizeof(row), "%sh%u %s %.1f/%.0f", out.empty() ? "" : " | ", i, local ? "local" : "host",
                      static_cast<double>(extension.heapUsage[i]) / (1024.0 * 1024.0),
                      static_cast<double>(extension.heapBudget[i]) / (1024.0 * 1024.0));
        out += row;
    }
    return out;
}

std::uint64_t Context::driver_usage_now() const {
    if (!memory_budget_ || physical_ == VK_NULL_HANDLE) {
        return 0u;
    }
    VkPhysicalDeviceMemoryBudgetPropertiesEXT extension{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    VkPhysicalDeviceMemoryProperties2 memory2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
    memory2.pNext = &extension;
    vkGetPhysicalDeviceMemoryProperties2(physical_, &memory2);
    std::uint64_t used = 0u, largest = 0u;
    for (std::uint32_t i = 0; i < memory2.memoryProperties.memoryHeapCount; ++i) {
        const VkMemoryHeap& heap = memory2.memoryProperties.memoryHeaps[i];
        if ((heap.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0u && heap.size > largest) {
            largest = heap.size;
            used = extension.heapUsage[i];
        }
    }
    return used;
}

std::string Context::memory_type_stats() const {
    if (allocator_ == nullptr) {
        return {};
    }
    const VkPhysicalDeviceMemoryProperties* properties = nullptr;
    vmaGetMemoryProperties(allocator_, &properties);
    VmaTotalStatistics total{};
    vmaCalculateStatistics(allocator_, &total);
    const auto mb = [](VkDeviceSize bytes) { return static_cast<double>(bytes) / (1024.0 * 1024.0); };
    std::string out;
    char row[192];
    for (std::uint32_t i = 0; i < properties->memoryTypeCount; ++i) {
        const VmaDetailedStatistics& type = total.memoryType[i];
        if (type.statistics.blockCount == 0u) {
            continue;
        }
        std::snprintf(row, sizeof(row), "%st%u/h%u blocks=%u %.1f used=%.1f allocations=%u free-ranges=%u largest-free=%.1f",
                      out.empty() ? "" : " | ", i, properties->memoryTypes[i].heapIndex, type.statistics.blockCount,
                      mb(type.statistics.blockBytes), mb(type.statistics.allocationBytes), type.statistics.allocationCount,
                      type.unusedRangeCount, type.unusedRangeCount != 0u ? mb(type.unusedRangeSizeMax) : 0.0);
        out += row;
    }
    return out;
}

MappedBuffer Context::create_mapped_buffer(std::uint64_t size, VkBufferUsageFlags usage, const char* name,
                                           BufferPlace place, bool own_memory) {
    MappedBuffer out;
    VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer_info.size = size;
    buffer_info.usage = usage;
    buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    // Mapped memory is coherent: the shared ring code never flushes (every Vulkan device has a host-visible coherent
    // type). With sequential writes, preferring the device picks device memory that is also host-visible where there
    // is some, else host memory.
    if (place == BufferPlace::DeviceMapped && !device_mapped_memory_) {
        place = BufferPlace::Host;  // no bulk-mapped video memory: the device-local host-visible window is not for rings
    }
    VmaAllocationCreateInfo alloc_info{};
    alloc_info.usage = place == BufferPlace::Host || place == BufferPlace::HostRead ? VMA_MEMORY_USAGE_AUTO_PREFER_HOST
                                                                                    : VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (place == BufferPlace::HostRead) {
        // Read by the CPU too: a read of write-combined memory goes uncached, at a small part of the memory's speed.
        alloc_info.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        alloc_info.requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        alloc_info.preferredFlags = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    } else if (place != BufferPlace::Device) {
        alloc_info.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        alloc_info.requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    }
    if (own_memory) {
        alloc_info.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    }
    VmaAllocationInfo allocated{};
    if (vmaCreateBuffer(allocator_, &buffer_info, &alloc_info, &out.buffer, &out.allocation, &allocated) != VK_SUCCESS) {
        return {};
    }
    name_allocation(out.allocation, name);
    out.mapped = static_cast<std::byte*>(allocated.pMappedData);
    out.size = size;
    if (name != nullptr) {
        set_name(VK_OBJECT_TYPE_BUFFER, reinterpret_cast<std::uint64_t>(out.buffer), name);
    }
    return out;
}

std::shared_ptr<Buffer> Context::create_buffer(std::uint64_t size, VkBufferUsageFlags usage, const char* name,
                                               BufferPlace place, bool own_memory) {
    MappedBuffer made = create_mapped_buffer(size, usage, name, place, own_memory);
    if (made.buffer == VK_NULL_HANDLE) {
        return {};
    }
    auto buffer = std::make_shared<Buffer>();
    buffer->buffer = made.buffer;
    buffer->allocation = made.allocation;
    buffer->mapped = made.mapped;
    buffer->size = made.size;
    buffer->address = register_address(made.buffer);
    if (buffer->address == 0u) {
        return {};  // the reference's release destroys the buffer
    }
    return buffer;
}

std::shared_ptr<Buffer> Context::create_readback_buffer(std::uint64_t size, const char* name, VkBufferUsageFlags usage) {
    VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer_info.size = size;
    buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | usage;
    buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    // Cached host memory: the CPU reads every byte, which uncached write-combined memory makes slow. Where cached
    // memory's invalidation costs more (Mali, Adreno), coherent memory, cached as well where the device has such a type.
    VmaAllocationCreateInfo alloc_info{};
    alloc_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
    alloc_info.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    if (quirks_.coherent_readback) {
        alloc_info.requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        alloc_info.preferredFlags = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    }
    auto buffer = std::make_shared<Buffer>();
    VmaAllocationInfo allocated{};
    if (vmaCreateBuffer(allocator_, &buffer_info, &alloc_info, &buffer->buffer, &buffer->allocation, &allocated) !=
        VK_SUCCESS) {
        buffer->buffer = VK_NULL_HANDLE;
        return {};
    }
    name_allocation(buffer->allocation, name);
    buffer->mapped = static_cast<std::byte*>(allocated.pMappedData);
    buffer->size = size;
    if (name != nullptr) {
        set_name(VK_OBJECT_TYPE_BUFFER, reinterpret_cast<std::uint64_t>(buffer->buffer), name);
    }
    return buffer;
}

void Context::invalidate(const Buffer& buffer) const noexcept {
    vmaInvalidateAllocation(allocator_, buffer.allocation, 0, VK_WHOLE_SIZE);
}

std::uint64_t Context::register_address(VkBuffer buffer) {
    std::lock_guard<std::mutex> lock(address_mutex_);
    std::uint32_t id = 0;
    if (!free_address_ids_.empty()) {
        id = free_address_ids_.back();
        free_address_ids_.pop_back();
    } else if (next_address_id_ < kAddressIds) {
        id = next_address_id_++;
    } else {
        throw std::runtime_error("Vulkan buffer address ID representation exhausted");
    }
    auto& entry = address_pages_[id >> kAddressPageBits];
    AddressPage* page = entry.load(std::memory_order_relaxed);
    if (!page) {
        page = new AddressPage{};
        entry.store(page, std::memory_order_release);
    }
    page->slots[id & (kAddressPageSize - 1u)].store(buffer, std::memory_order_release);
    return static_cast<std::uint64_t>(id) << kAddressShift;
}

void Context::release_address(std::uint64_t address) noexcept {
    const std::uint64_t id = address >> kAddressShift;
    if (id == 0u || id >= kAddressIds) {
        return;
    }
    std::lock_guard<std::mutex> lock(address_mutex_);
    AddressPage* page = address_pages_[id >> kAddressPageBits].load(std::memory_order_relaxed);
    if (!page) return;
    page->slots[id & (kAddressPageSize - 1u)].store(VK_NULL_HANDLE, std::memory_order_release);
    free_address_ids_.push_back(static_cast<std::uint32_t>(id));
}

void Context::note_tiles(VkFramebuffer framebuffer, const char* what, std::uint32_t width, std::uint32_t height) const {
    if (!tile_properties_ || framebuffer == VK_NULL_HANDLE || vkGetFramebufferTilePropertiesQCOM == nullptr) {
        return;
    }
    static std::mutex lock;
    static std::set<std::string> logged;
    const std::string key = std::string(what) + " " + std::to_string(width) + "x" + std::to_string(height);
    {
        const std::lock_guard guard(lock);
        if (!logged.insert(key).second) {
            return;
        }
    }
    std::uint32_t count = 0u;
    vkGetFramebufferTilePropertiesQCOM(device_, framebuffer, &count, nullptr);
    std::vector<VkTilePropertiesQCOM> tiles(count, VkTilePropertiesQCOM{VK_STRUCTURE_TYPE_TILE_PROPERTIES_QCOM});
    if (count != 0u) {
        vkGetFramebufferTilePropertiesQCOM(device_, framebuffer, &count, tiles.data());
    }
    std::string text = "[vk-tiles] " + key + ":";
    for (std::uint32_t s = 0; s < count; ++s) {
        const VkTilePropertiesQCOM& t = tiles[s];
        const std::uint32_t across = t.tileSize.width != 0u ? (width + t.tileSize.width - 1u) / t.tileSize.width : 0u;
        const std::uint32_t down = t.tileSize.height != 0u ? (height + t.tileSize.height - 1u) / t.tileSize.height : 0u;
        text += " subpass " + std::to_string(s) + " tile " + std::to_string(t.tileSize.width) + "x" +
                std::to_string(t.tileSize.height) + " apron " + std::to_string(t.apronSize.width) + "x" +
                std::to_string(t.apronSize.height) + " = " + std::to_string(across) + "x" + std::to_string(down) + " tiles;";
    }
    std::fprintf(stderr, "%s\n", text.c_str());
}

void Context::set_name(VkObjectType type, std::uint64_t handle, const char* name) const noexcept {
    if (!debug_names_ || vkSetDebugUtilsObjectNameEXT == nullptr) {
        return;
    }
    VkDebugUtilsObjectNameInfoEXT info{VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT};
    info.objectType = type;
    info.objectHandle = handle;
    info.pObjectName = name;
    vkSetDebugUtilsObjectNameEXT(device_, &info);
}

}  // namespace galaxy::render::vk

namespace galaxy::render::gpu {

TextureRef texture_ref(TextureObject* texture) {
    return texture != nullptr ? texture->shared_from_this() : TextureRef{};
}

Resource* raw(const BufferRef& buffer) noexcept {
    return buffer != nullptr ? buffer->buffer : VK_NULL_HANDLE;
}

// Room past a buffer's end for a binding's fixed range at the last offset: the largest range a binding takes
// (vk::kMaterialConstantRange).
constexpr std::size_t kBindingRoom = vk::kMaterialConstantRange;

// Upload memory from this size has memory of its own (P-343). The rings make their buffers again at every grow and
// quiet shrink, and a ring's chunk lives one frame slot: placed in VMA's 16 MB blocks (resources under half a block
// share one), a 6 MB matrix ring freed left its block held by a small long-lived page placed beside it meanwhile, so
// the next grow made a new block. Over a 60-minute Vulkan soak the host blocks went 12 -> 27 MB at the same places of
// each lap, the device-local mapped ones 28 -> 34 MB. Smaller ones (the material slot and instance pages, the 1 MB
// rings) stay in the blocks: a page of its own each would cost the driver's allocation count, not memory.
constexpr std::size_t kOwnMemoryFrom = std::size_t{2} << 20u;

bool device_removed(Device*) noexcept {
    return false;
}

UploadMemory create_upload_memory(Device*, std::size_t bytes, const char* name, UploadPlace place, UploadUse) {
    vk::Context& context = vk::Context::get();
    if (!context.ready() || bytes == 0u) {
        return {};
    }
    const bool local = place == UploadPlace::GpuLocal && context.device_mapped_memory();
    // One buffer serves any ring: vertices, indices, constants (uniform) and rows (storage). A binding's whole range must
    // lie in its buffer at any offset an allocation can have, hence the room past the end.
    // With ray tracing's features on the device, an acceleration structure is built from the vertices and indices where
    // they lie: the usage flags only; no memory or object is made for it here.
    const VkBufferUsageFlags traced = context.rt_caps().enabled ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                                                                      VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR
                                                                : VkBufferUsageFlags{0u};
    std::shared_ptr<vk::Buffer> buffer = context.create_buffer(
        bytes + kBindingRoom,
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | traced,
        name, local ? vk::BufferPlace::DeviceMapped : vk::BufferPlace::Host, bytes >= kOwnMemoryFrom);
    if (!buffer) {
        return {};
    }
    UploadMemory out;
    out.local = local;
    out.writable = true;  // a storage buffer: a compute pass writes it (the compose pass's rows)
    out.cpu = buffer->mapped;
    out.gpu = buffer->address;
    out.buffer = std::move(buffer);
    return out;
}

TextureRef create_render_texture(Device*, std::uint32_t width, std::uint32_t height) {
    return vk::Context::get().create_texture(
        width, height, 1u, vk::kSceneColorFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        true, "display picture copy");
}

}  // namespace galaxy::render::gpu
