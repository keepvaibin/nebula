// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// streamline_vk.h.
#include "galaxy/render/vk/streamline_vk.h"
#include "galaxy/windows_later.h"
#include "galaxy/windows_paths.h"

#include "galaxy/render/render_config.h"
#include "galaxy/render/streamline_bridge.h"
#include "galaxy/render/rt/rt_denoiser_dlssd.h"
#include "galaxy/render/vk/vk_context.h"
#include "galaxy/input/input_sample_hook.h"
#include "galaxy/math/latency_policy.h"
#include "../streamline_common.h"
#include "../streamline_frame_generation.h"
#include "../streamline_teardown.h"
#include "../streamline_plugins.h"

#include <atomic>
#include <dxgi1_4.h>

#include <sl.h>
#include <sl_consts.h>
#include <sl_dlss.h>
#include <sl_helpers_vk.h>
#include <sl_security.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <iostream>
#include <mutex>
#include <string>
#include <type_traits>
#include <wrl/client.h>

namespace galaxy::render {

namespace {

struct Api {
    PFun_slInit* init{};
    PFun_slShutdown* shutdown{};
    PFun_slIsFeatureSupported* is_feature_supported{};
    PFun_slGetFeatureRequirements* get_feature_requirements{};
    PFun_slSetVulkanInfo* set_vulkan_info{};
    PFun_slGetFeatureFunction* get_feature_function{};
    PFun_slGetNewFrameToken* get_new_frame_token{};
    PFun_slSetConstants* set_constants{};
    PFun_slSetTagForFrame* set_tag_for_frame{};
    PFun_slEvaluateFeature* evaluate_feature{};
    PFun_slFreeResources* free_resources{};
    PFun_slDLSSGetOptimalSettings* dlss_get_optimal_settings{};
    PFun_slDLSSSetOptions* dlss_set_options{};
    PFun_slDLSSDSetOptions* dlssd_set_options{};
    bool initialized = false;
    bool dlss = false;
    bool dlssd = false;         // DLSS Ray Reconstruction runs on the adapter
    bool dlssd_loaded = false;  // its plugins installed, loaded and asking nothing this device set-up cannot give
};
Api g_api;
vk::streamline_vk::Needs g_needs;
std::wstring g_directory;
streamline_common::FrameGeneration g_generation;
HMODULE g_interposer = nullptr;
bool g_presents_hooked = false;
// slInit or slSetVulkanInfo failed, or sl.common.dll came to another address (CommonPlace): a later start can crash or never return.
// Streamline stays off until the program ends (DLSS is missing; the game plays on).
bool g_given_up = false;
bool g_fail_next_attach = false;  // fail_next_attach's
// DLSS evaluations since the last present, and the most between two presents (Streamline's common plugin reports
// "presentCommon() was not observed" past 60 evaluations without a present: its bookkeeping then waits).
std::atomic<unsigned> g_evaluations_since_present{0u};
std::atomic<unsigned> g_evaluations_between_presents{0u};
void note_evaluation() noexcept {
    const unsigned now = g_evaluations_since_present.fetch_add(1u, std::memory_order_relaxed) + 1u;
    unsigned most = g_evaluations_between_presents.load(std::memory_order_relaxed);
    while (now > most && !g_evaluations_between_presents.compare_exchange_weak(most, now, std::memory_order_relaxed)) {
    }
    if (now == 61u) {
        std::cerr << "[dlss] 61 evaluations since the last present (presents through Streamline: "
                  << (g_presents_hooked ? "yes" : "no") << ")\n";
    }
}

// A2.1: Reflex on Vulkan as one vendor of the low latency pacer (galaxy/math/latency_policy.h), as on Direct3D 12
// (streamline_bridge.cpp): the player's mode through slReflexSetOptions when it changes, the sleep and the markers
// through the shared frame generation, PCL's controller input sample when the host reads the pads.
struct ReflexBackend {
    PFun_slReflexSetOptions* set_options{};
    PFun_slPCLSetMarker* set_marker{};
};
ReflexBackend g_reflex;
galaxy::math::LatencyPacer g_latency;
std::mutex g_latency_lock;
streamline_common::PluginDoor g_door;  // the plugin functions the settings ask (dlss_min_render_width)

bool reflex_set_mode(void* self, galaxy::math::LatencyMode mode) {
    sl::ReflexOptions options{};
    options.mode = mode == galaxy::math::LatencyMode::Boost ? sl::ReflexMode::eLowLatencyWithBoost
                   : mode == galaxy::math::LatencyMode::On  ? sl::ReflexMode::eLowLatency
                                                            : sl::ReflexMode::eOff;
    options.useMarkersToOptimize = true;
    const sl::Result result = static_cast<ReflexBackend*>(self)->set_options(options);
    if (result != sl::Result::eOk) {
        std::cerr << "[streamline] Reflex mode: " << static_cast<int>(result) << '\n';
        return false;
    }
    return true;
}

void reflex_sleep_frame(void*, std::uint64_t) { g_generation.sleep(); }

void reflex_mark(void* self, std::uint64_t, galaxy::math::LatencyStage stage) {
    if (stage != galaxy::math::LatencyStage::InputSample) {
        g_generation.marker(static_cast<streamline::Marker>(static_cast<unsigned>(stage)));
        return;
    }
    if (sl::FrameToken* const frame = g_generation.token(); frame != nullptr) {
        (void)static_cast<ReflexBackend*>(self)->set_marker(sl::PCLMarker::eControllerInputSample, *frame);
    }
}

void reflex_input_sampled() noexcept {
    const std::lock_guard<std::mutex> lock(g_latency_lock);
    g_latency.input_sampled();
}

galaxy::math::LatencyMode chosen_latency_mode() noexcept {
    const ReflexMode chosen = get_render_config().chosen.reflex;
    return chosen == ReflexMode::Boost ? galaxy::math::LatencyMode::Boost
           : chosen == ReflexMode::On  ? galaxy::math::LatencyMode::On
                                       : galaxy::math::LatencyMode::Off;
}

// A stage of the presented frame: through the pacer inside a frame it opened, else as before.
void latency_stage(streamline::Marker m) noexcept {
    const std::lock_guard<std::mutex> lock(g_latency_lock);
    // AMD's Anti-Lag 2 drives this adapter (Reflex is NVIDIA's alone): its pacer marks the frame.
    if (!g_latency.bound() && galaxy::render::vendor_latency::marker(static_cast<unsigned>(m))) {
        return;
    }
    if (!g_latency.bound() || !g_latency.open()) {
        g_generation.marker(m);
        return;
    }
    g_latency.stage(static_cast<galaxy::math::LatencyStage>(static_cast<unsigned>(m)));
}

// Each name once, in the order they came.
void add_names(std::vector<const char*>& names, const char* const* more, std::uint32_t count) {
    for (std::uint32_t i = 0u; i < count; ++i) {
        if (std::none_of(names.begin(), names.end(), [&](const char* have) { return std::strcmp(have, more[i]) == 0; })) {
            names.push_back(more[i]);
        }
    }
}

template <typename Function>
bool resolve(HMODULE module, const char* name, Function*& out) {
    out = reinterpret_cast<Function*>(GetProcAddress(module, name));
    if (out == nullptr) {
        std::cerr << "[streamline] sl.interposer.dll lacks " << name << '\n';
    }
    return out != nullptr;
}

void log_message(sl::LogType type, const char* message) {
    if (type != sl::LogType::eInfo && message != nullptr) {
        std::cerr << "[streamline] " << message;
        const std::size_t length = std::strlen(message);
        if (length == 0u || message[length - 1u] != '\n') std::cerr << '\n';
    }
}

// An NVIDIA RTX adapter, read before any Vulkan object exists: the library is loaded only for those.
bool rtx_adapter_present() {
    HMODULE module = ::galaxy::win::load_system_library(L"dxgi.dll");
    if (module == nullptr) {
        return false;
    }
    using Create = HRESULT(WINAPI*)(REFIID, void**);
    const auto create = reinterpret_cast<Create>(GetProcAddress(module, "CreateDXGIFactory1"));
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (create == nullptr || FAILED(create(IID_PPV_ARGS(&factory)))) {
        return false;
    }
    for (UINT index = 0u;; ++index) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(index, &adapter) == DXGI_ERROR_NOT_FOUND) {
            return false;
        }
        DXGI_ADAPTER_DESC1 description{};
        if (SUCCEEDED(adapter->GetDesc1(&description)) && description.VendorId == 0x10DEu &&
            std::wcsstr(description.Description, L"RTX") != nullptr) {
            return true;
        }
    }
}

}  // namespace

namespace streamline {

bool dlss_supported() noexcept { return g_api.initialized && g_api.dlss; }

bool dlss_rr_supported() noexcept { return g_api.initialized && g_api.dlss && g_api.dlssd; }

bool frame_generation_supported() noexcept { return g_api.initialized && g_generation.supported(); }

unsigned frame_generation_max() noexcept { return g_generation.max(); }

bool frame_generation_dynamic() noexcept { return g_generation.dynamic(); }

unsigned frame_index() noexcept { return g_generation.frame_index(); }

void marker(Marker m) noexcept { latency_stage(m); }

bool latency_ready() noexcept {
    const std::lock_guard<std::mutex> lock(g_latency_lock);
    return g_api.initialized && g_latency.bound();
}

void reflex_sleep() noexcept { g_generation.sleep(); }

void set_frame_generation(unsigned generated, bool dynamic, float target_fps) noexcept { g_generation.set(generated, dynamic, target_fps); }

unsigned frames_presented() noexcept { return g_generation.presented(); }

}  // namespace streamline

unsigned dlss_min_render_width(unsigned quality, unsigned output_width, unsigned output_height) noexcept {
    return g_door.ask(0u, [&] {
        if (!streamline::dlss_supported() || g_api.dlss_get_optimal_settings == nullptr || output_width == 0u || output_height == 0u) {
            return 0u;
        }
        sl::DLSSOptions options{};
        options.mode = streamline_common::dlss_mode(quality);
        options.outputWidth = output_width;
        options.outputHeight = output_height;
        sl::DLSSOptimalSettings settings{};
        return g_api.dlss_get_optimal_settings(options, settings) == sl::Result::eOk ? static_cast<unsigned>(settings.renderWidthMin) : 0u;
    });
}

namespace vk::streamline_vk {

bool start() noexcept {
    if (g_given_up) {
        return false;
    }
    if (g_api.initialized) {
        return true;
    }
    try {
        g_directory = streamline::default_directory();
        const std::wstring interposer = galaxy::windows::library_path(g_directory + L"\\sl.interposer.dll");  // any length
        if (g_directory.empty() || GetFileAttributesW(interposer.c_str()) == INVALID_FILE_ATTRIBUTES || !rtx_adapter_present()) {
            return false;
        }
        if (!sl::security::verifyEmbeddedSignature(interposer.c_str())) {
            std::cerr << "[streamline] sl.interposer.dll is not signed by NVIDIA: not loaded\n";
            return false;
        }
        HMODULE module = LoadLibraryExW(interposer.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (module == nullptr) {
            std::cerr << "[streamline] sl.interposer.dll did not load\n";
            return false;
        }
        Api api{};
        if (!resolve(module, "slInit", api.init) || !resolve(module, "slShutdown", api.shutdown) ||
            !resolve(module, "slIsFeatureSupported", api.is_feature_supported) ||
            !resolve(module, "slGetFeatureRequirements", api.get_feature_requirements) ||
            !resolve(module, "slSetVulkanInfo", api.set_vulkan_info) ||
            !resolve(module, "slGetFeatureFunction", api.get_feature_function) ||
            !resolve(module, "slGetNewFrameToken", api.get_new_frame_token) ||
            !resolve(module, "slSetConstants", api.set_constants) ||
            !resolve(module, "slSetTagForFrame", api.set_tag_for_frame) ||
            !resolve(module, "slEvaluateFeature", api.evaluate_feature) ||
            !resolve(module, "slFreeResources", api.free_resources)) {
            return false;
        }
        sl::Preferences preferences{};
        preferences.showConsole = false;
        preferences.logLevel = sl::LogLevel::eDefault;
        static const wchar_t* paths[1]{};
        paths[0] = g_directory.c_str();
        preferences.pathsToPlugins = paths;
        preferences.numPathsToPlugins = 1u;
        preferences.logMessageCallback = &log_message;
        preferences.flags = sl::PreferenceFlags::eDisableCLStateTracking | sl::PreferenceFlags::eUseManualHooking |
                            sl::PreferenceFlags::eUseFrameBasedResourceTagging;
        const auto installed = [&](const wchar_t* name) {
            return GetFileAttributesW((g_directory + L"\\" + name).c_str()) != INVALID_FILE_ATTRIBUTES;
        };
        // The plugins this start loads (streamline_plugins.h): Frame Generation, with the Reflex and PCL it requires,
        // only when the game starts with it chosen (its device extensions, queues and markers cost whether it generates
        // or not); DLSS Ray Reconstruction (the tracer's outside denoiser, 22.20) whenever it is installed.
        streamline_plugins::Installed found;
        found.dlss = true;
        found.dlss_g = installed(L"sl.dlss_g.dll") && installed(L"nvngx_dlssg.dll");
        found.reflex = installed(L"sl.reflex.dll");
        found.pcl = installed(L"sl.pcl.dll");
        found.dlss_rr = installed(L"sl.dlss_d.dll") && installed(L"nvngx_dlssd.dll");
        const streamline_plugins::Load load = streamline_plugins::plugins_to_load(streamline_plugins::Api::Vulkan,
                                                                                         get_render_config().frame_generation, found);
        const bool generation = load.dlss_g;
        const bool rr = load.dlss_rr;
        static sl::Feature features[5]{};
        std::uint32_t feature_count = 0u;
        features[feature_count++] = sl::kFeatureDLSS;
        if (load.dlss_g) {
            features[feature_count++] = sl::kFeatureDLSS_G;
        }
        if (load.reflex) {
            features[feature_count++] = sl::kFeatureReflex;
        }
        if (load.pcl) {
            features[feature_count++] = sl::kFeaturePCL;
        }
        if (load.dlss_rr) {
            features[feature_count++] = sl::kFeatureDLSS_RR;
        }
        preferences.featuresToLoad = features;
        preferences.numFeaturesToLoad = feature_count;
        preferences.engine = sl::EngineType::eCustom;
        preferences.engineVersion = "Nebula";
        preferences.projectId = "7c3e2b1a-5d4f-4e8a-9b6c-1f2e3d4c5b6a";
        preferences.renderAPI = sl::RenderAPI::eVulkan;
        streamline_common::common_place.give();
        sl::Result result = api.init(preferences, sl::kSDKVersion);
        if (result != sl::Result::eOk) {
            g_given_up = true;
            std::cerr << "[streamline] slInit: " << static_cast<int>(result) << "; it stays off until the next start of the game\n";
            return false;
        }
        if (!streamline_common::common_place.same()) {
            g_given_up = true;
            std::cerr << "[streamline] its library came to another address than at the last start: it stays off until the next start of the game\n";
            (void)api.shutdown();
            return false;
        }
        sl::FeatureRequirements requirements{};
        result = api.get_feature_requirements(sl::kFeatureDLSS, requirements);
        if (result != sl::Result::eOk) {
            std::cerr << "[streamline] slGetFeatureRequirements: " << static_cast<int>(result) << '\n';
            (void)api.shutdown();
            return false;
        }
        if (requirements.vkNumFeatures13 != 0u) {
            std::cerr << "[streamline] it asks for Vulkan 1.3 features\n";
            (void)api.shutdown();
            return false;
        }
        g_needs = Needs{};
        g_needs.instance_extensions.assign(requirements.vkInstanceExtensions, requirements.vkInstanceExtensions + requirements.vkNumInstanceExtensions);
        g_needs.device_extensions.assign(requirements.vkDeviceExtensions, requirements.vkDeviceExtensions + requirements.vkNumDeviceExtensions);
        g_needs.features12 = sl::getVkPhysicalDeviceVulkan12Features(requirements.vkNumFeatures12, requirements.vkFeatures12);
        g_needs.graphics_queues = requirements.vkNumGraphicsQueuesRequired;
        g_needs.compute_queues = requirements.vkNumComputeQueuesRequired;
        if (generation) {
            sl::FeatureRequirements own{};
            sl::FeatureRequirements reflex{};
            if (api.get_feature_requirements(sl::kFeatureDLSS_G, own) == sl::Result::eOk &&
                api.get_feature_requirements(sl::kFeatureReflex, reflex) == sl::Result::eOk &&
                (static_cast<std::uint32_t>(own.flags) & static_cast<std::uint32_t>(sl::FeatureRequirementFlags::eVulkanSupported)) != 0u) {
                g_needs.frame_generation = true;
                add_names(g_needs.instance_extensions, own.vkInstanceExtensions, own.vkNumInstanceExtensions);
                add_names(g_needs.generation_extensions, own.vkDeviceExtensions, own.vkNumDeviceExtensions);
                add_names(g_needs.generation_extensions, reflex.vkDeviceExtensions, reflex.vkNumDeviceExtensions);
                g_needs.generation_graphics_queues = own.vkNumGraphicsQueuesRequired;
                g_needs.generation_compute_queues = own.vkNumComputeQueuesRequired;
            }
        }
        if (load.reflex && load.pcl && !g_needs.frame_generation) {
            // Reflex alone (A2.1): its extensions join DLSS's on the device DLSS makes; 1.3 features it may not ask.
            sl::FeatureRequirements reflex{};
            if (api.get_feature_requirements(sl::kFeatureReflex, reflex) == sl::Result::eOk && reflex.vkNumFeatures13 == 0u &&
                (static_cast<std::uint32_t>(reflex.flags) & static_cast<std::uint32_t>(sl::FeatureRequirementFlags::eVulkanSupported)) != 0u) {
                g_needs.latency = true;
                add_names(g_needs.instance_extensions, reflex.vkInstanceExtensions, reflex.vkNumInstanceExtensions);
                add_names(g_needs.device_extensions, reflex.vkDeviceExtensions, reflex.vkNumDeviceExtensions);
            } else {
                std::cerr << "[streamline] Reflex: not on Vulkan here\n";
            }
        }
        if (rr) {
            // Its extensions and features join DLSS's; Vulkan 1.3 features it may not ask (the device is made for 1.2's).
            sl::FeatureRequirements own{};
            if (api.get_feature_requirements(sl::kFeatureDLSS_RR, own) == sl::Result::eOk && own.vkNumFeatures13 == 0u &&
                (static_cast<std::uint32_t>(own.flags) & static_cast<std::uint32_t>(sl::FeatureRequirementFlags::eVulkanSupported)) != 0u) {
                add_names(g_needs.instance_extensions, own.vkInstanceExtensions, own.vkNumInstanceExtensions);
                add_names(g_needs.device_extensions, own.vkDeviceExtensions, own.vkNumDeviceExtensions);
                // Its Vulkan 1.2 features join DLSS's (every field the structure holds: VkBool32s after its type and pointer).
                const VkPhysicalDeviceVulkan12Features more =
                    sl::getVkPhysicalDeviceVulkan12Features(own.vkNumFeatures12, own.vkFeatures12);
                constexpr std::size_t kHeader = offsetof(VkPhysicalDeviceVulkan12Features, samplerMirrorClampToEdge);
                auto* into = reinterpret_cast<VkBool32*>(reinterpret_cast<char*>(&g_needs.features12) + kHeader);
                const auto* from = reinterpret_cast<const VkBool32*>(reinterpret_cast<const char*>(&more) + kHeader);
                for (std::size_t i = 0u; i < (sizeof(more) - kHeader) / sizeof(VkBool32); ++i) {
                    into[i] = (into[i] == VK_TRUE || from[i] == VK_TRUE) ? VK_TRUE : VK_FALSE;
                }
                api.dlssd_loaded = true;
            } else {
                std::cerr << "[streamline] DLSS Ray Reconstruction: not on Vulkan here\n";
            }
        }
        // VK_EXT_buffer_device_address is the old name of what Vulkan 1.2 made core (the device takes the core feature;
        // a device may not enable both): the core feature stands for it.
        auto& names = g_needs.device_extensions;
        const auto old_address = std::remove_if(names.begin(), names.end(), [](const char* name) {
            return std::strcmp(name, "VK_EXT_buffer_device_address") == 0;
        });
        if (old_address != names.end()) {
            names.erase(old_address, names.end());
            g_needs.features12.bufferDeviceAddress = VK_TRUE;
        }
        api.initialized = true;
        g_api = api;
        g_interposer = module;
        g_generation.is_feature_supported = api.is_feature_supported;
        g_generation.get_feature_function = api.get_feature_function;
        g_generation.get_new_frame_token = api.get_new_frame_token;
        g_generation.set_tag_for_frame = api.set_tag_for_frame;
        return true;
    } catch (...) {
        return false;
    }
}

const Needs& needs() noexcept { return g_needs; }

bool device_meets_needs(VkPhysicalDevice physical) noexcept {
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical, &properties);
    if (properties.apiVersion < VK_API_VERSION_1_2) {
        return false;
    }
    VkPhysicalDeviceVulkan12Features have{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    features.pNext = &have;
    vkGetPhysicalDeviceFeatures2(physical, &features);
    // Every field the structure holds: VkBool32s after its type and pointer.
    constexpr std::size_t kHeader = offsetof(VkPhysicalDeviceVulkan12Features, samplerMirrorClampToEdge);
    const auto* wanted = reinterpret_cast<const VkBool32*>(reinterpret_cast<const char*>(&g_needs.features12) + kHeader);
    const auto* given = reinterpret_cast<const VkBool32*>(reinterpret_cast<const char*>(&have) + kHeader);
    for (std::size_t i = 0u; i < (sizeof(have) - kHeader) / sizeof(VkBool32); ++i) {
        if (wanted[i] == VK_TRUE && given[i] != VK_TRUE) {
            return false;
        }
    }
    std::uint32_t count = 0u;
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> extensions(count);
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, extensions.data());
    for (const char* name : g_needs.device_extensions) {
        if (std::none_of(extensions.begin(), extensions.end(),
                         [name](const VkExtensionProperties& e) { return std::strcmp(e.extensionName, name) == 0; })) {
            return false;
        }
    }
    return true;
}

bool device_meets_generation_needs(VkPhysicalDevice physical, std::uint32_t& optical_flow_family) noexcept {
    optical_flow_family = UINT32_MAX;
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical, &properties);
    if (!g_needs.frame_generation || properties.apiVersion < VK_API_VERSION_1_3) {
        return false;
    }
    VkPhysicalDeviceOpticalFlowFeaturesNV optical{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPTICAL_FLOW_FEATURES_NV};
    VkPhysicalDeviceVulkan13Features have{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    have.pNext = &optical;
    VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    features.pNext = &have;
    vkGetPhysicalDeviceFeatures2(physical, &features);
    if (have.synchronization2 != VK_TRUE) {
        return false;
    }
    std::uint32_t count = 0u;
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> extensions(count);
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, extensions.data());
    for (const char* name : g_needs.generation_extensions) {
        if (std::none_of(extensions.begin(), extensions.end(),
                         [name](const VkExtensionProperties& e) { return std::strcmp(e.extensionName, name) == 0; })) {
            std::cerr << "[streamline] frame generation needs " << name << '\n';
            return false;
        }
    }
    if (optical.opticalFlow == VK_TRUE) {
        std::uint32_t families = 0u;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, nullptr);
        std::vector<VkQueueFamilyProperties> props(families);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, props.data());
        constexpr VkQueueFlags kOther = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
        for (std::uint32_t i = 0u; i < families; ++i) {
            if ((props[i].queueFlags & VK_QUEUE_OPTICAL_FLOW_BIT_NV) != 0u && (props[i].queueFlags & kOther) == 0u) {
                optical_flow_family = i;
                break;
            }
        }
    }
    return true;
}

bool attach(VkInstance instance, VkPhysicalDevice physical, VkDevice device, std::uint32_t queue_family,
            std::uint32_t first_extra_queue, bool frame_generation, std::uint32_t optical_flow_family) noexcept {
    if (!g_api.initialized) {
        return false;
    }
    sl::VulkanInfo info{};
    info.device = device;
    info.instance = instance;
    info.physicalDevice = physical;
    info.graphicsQueueFamily = queue_family;
    info.graphicsQueueIndex = first_extra_queue;
    info.computeQueueFamily = queue_family;
    info.computeQueueIndex = first_extra_queue + (frame_generation ? g_needs.generation_graphics_queues : g_needs.graphics_queues);
    if (frame_generation && optical_flow_family != UINT32_MAX) {
        info.opticalFlowQueueFamily = optical_flow_family;
        info.opticalFlowQueueIndex = 0u;
        info.useNativeOpticalFlowMode = true;
    }
    sl::Result result = std::exchange(g_fail_next_attach, false) ? sl::Result::eErrorExceptionHandler : g_api.set_vulkan_info(info);
    if (result != sl::Result::eOk) {
        g_given_up = true;
        std::cerr << "[streamline] slSetVulkanInfo: " << static_cast<int>(result) << "; it stays off until the next start of the game\n";
        shutdown();
        return false;
    }
    sl::AdapterInfo adapter{};
    adapter.vkPhysicalDevice = physical;
    result = g_api.is_feature_supported(sl::kFeatureDLSS, adapter);
    if (result != sl::Result::eOk) {
        std::cerr << "[streamline] DLSS unavailable: " << static_cast<int>(result) << '\n';
        return false;
    }
    void* optimal = nullptr;
    void* options = nullptr;
    if (g_api.get_feature_function(sl::kFeatureDLSS, "slDLSSGetOptimalSettings", optimal) != sl::Result::eOk ||
        g_api.get_feature_function(sl::kFeatureDLSS, "slDLSSSetOptions", options) != sl::Result::eOk || optimal == nullptr ||
        options == nullptr) {
        std::cerr << "[streamline] DLSS plugin functions missing\n";
        return false;
    }
    g_api.dlss_get_optimal_settings = reinterpret_cast<PFun_slDLSSGetOptimalSettings*>(optimal);
    g_api.dlss_set_options = reinterpret_cast<PFun_slDLSSSetOptions*>(options);
    g_api.dlss = true;
    g_door.open();
    std::cerr << "[streamline] DLSS ready\n";
    if (g_api.dlssd_loaded) {
        void* rr_options = nullptr;
        result = g_api.is_feature_supported(sl::kFeatureDLSS_RR, adapter);
        if (result == sl::Result::eOk &&
            g_api.get_feature_function(sl::kFeatureDLSS_RR, "slDLSSDSetOptions", rr_options) == sl::Result::eOk &&
            rr_options != nullptr) {
            g_api.dlssd_set_options = reinterpret_cast<PFun_slDLSSDSetOptions*>(rr_options);
            g_api.dlssd = true;
            std::cerr << "[streamline] DLSS Ray Reconstruction ready\n";
        } else {
            std::cerr << "[streamline] DLSS Ray Reconstruction unavailable: " << static_cast<int>(result) << '\n';
        }
    }
    const bool latency = frame_generation || g_needs.latency;
    if (latency) {
        // Reflex and the markers first: Frame Generation requires them; without it they run alone (A2.1).
        g_generation.attach_latency(adapter);
        void* set_options = nullptr;
        void* set_marker = nullptr;
        if (g_generation.latency() &&
            g_api.get_feature_function(sl::kFeatureReflex, "slReflexSetOptions", set_options) == sl::Result::eOk &&
            g_api.get_feature_function(sl::kFeaturePCL, "slPCLSetMarker", set_marker) == sl::Result::eOk && set_options != nullptr &&
            set_marker != nullptr) {
            g_reflex.set_options = reinterpret_cast<PFun_slReflexSetOptions*>(set_options);
            g_reflex.set_marker = reinterpret_cast<PFun_slPCLSetMarker*>(set_marker);
            const std::lock_guard<std::mutex> lock(g_latency_lock);
            g_latency.bind(galaxy::math::LatencyVendor::Reflex,
                           galaxy::math::LatencyBackend{&g_reflex, &reflex_set_mode, &reflex_sleep_frame, &reflex_mark});
            galaxy::input::install_input_sampled(&reflex_input_sampled);
        }
    }
    if (frame_generation) {
        g_generation.attach(adapter);
    }
    // Every present passes through Streamline from here on (manual hooking), as its surface does (vk_context.cpp):
    // the common plugin's presentCommon runs in its vkQueuePresentKHR each frame, which DLSS and Ray Reconstruction
    // alone need as well (A-003: without it Streamline's per-frame bookkeeping and collection never ran).
    const auto proxy = reinterpret_cast<PFN_vkGetDeviceProcAddr>(GetProcAddress(g_interposer, "vkGetDeviceProcAddr"));
    g_presents_hooked = proxy != nullptr;
    if (proxy != nullptr) {
        const auto hook = [&](auto& function, const char* name) {
            if (const PFN_vkVoidFunction found = proxy(device, name); found != nullptr) {
                function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(found);
            }
        };
        hook(vkCreateSwapchainKHR, "vkCreateSwapchainKHR");
        hook(vkDestroySwapchainKHR, "vkDestroySwapchainKHR");
        hook(vkGetSwapchainImagesKHR, "vkGetSwapchainImagesKHR");
        hook(vkAcquireNextImageKHR, "vkAcquireNextImageKHR");
        hook(vkQueuePresentKHR, "vkQueuePresentKHR");
        hook(vkDeviceWaitIdle, "vkDeviceWaitIdle");
    }
    return true;
}

void fail_next_attach() noexcept { g_fail_next_attach = true; }

void hook_surface_calls(VkInstance instance) noexcept {
    if (g_interposer == nullptr) {
        return;
    }
    const auto proxy = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(g_interposer, "vkGetInstanceProcAddr"));
    if (proxy == nullptr) {
        return;
    }
    if (const PFN_vkVoidFunction create = proxy(instance, "vkCreateWin32SurfaceKHR"); create != nullptr) {
        vkCreateWin32SurfaceKHR = reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(create);
    }
    if (const PFN_vkVoidFunction destroy = proxy(instance, "vkDestroySurfaceKHR"); destroy != nullptr) {
        vkDestroySurfaceKHR = reinterpret_cast<PFN_vkDestroySurfaceKHR>(destroy);
    }
}

void shutdown() noexcept {
    if (!g_api.initialized) {
        return;
    }
    // The game's thread marks its input read and the settings ask for a width meanwhile: both shut out first
    // (streamline_teardown.h).
    g_api.dlss = false;
    g_api.dlssd = false;
    const sl::Result result = streamline_common::take_down(
        g_latency_lock, g_latency, g_door,
        [] {
            g_reflex = ReflexBackend{};
            g_generation.shutdown();
        },
        [] {
            streamline_common::common_place.note();
            const sl::Result ended = g_api.shutdown();
            streamline_common::common_place.keep();
            return ended;
        });
    if (result != sl::Result::eOk) {
        std::cerr << "[streamline] slShutdown: " << static_cast<int>(result) << '\n';
    }
    g_api.initialized = false;
    g_api.dlss_get_optimal_settings = nullptr;
    g_presents_hooked = false;
}

namespace {

sl::Resource resource(const TemporalImage& image, VkImageLayout layout) {
    sl::Resource out(sl::ResourceType::eTex2d, image.image, nullptr, image.view, static_cast<std::uint32_t>(layout));
    out.width = image.width;
    out.height = image.height;
    out.nativeFormat = static_cast<std::uint32_t>(image.format);
    out.mipLevels = 1u;
    out.arrayLayers = 1u;
    out.flags = 0u;
    out.usage = image.usage;
    return out;
}

// One of the tracer's images (Backend::image_to_sample: a vk::Texture in the shader-read layout) as Streamline takes it.
sl::Resource traced(void* texture, VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
    const auto& t = *static_cast<const vk::Texture*>(texture);
    return resource(TemporalImage{t.image, t.view, VK_IMAGE_ASPECT_COLOR_BIT, t.format, t.width, t.height, t.usage},
                    layout);
}

class DlssUpscaler final : public TemporalUpscaler, public rt::Denoiser {
public:
    DlssUpscaler(unsigned quality, bool ray_reconstruction, bool wide, unsigned smallest_width = 0u)
        : mode_(streamline_common::dlss_mode(quality)), rr_(ray_reconstruction), wide_(wide), smallest_width_(smallest_width) {}

    ~DlssUpscaler() override {
        // Destroyed by the renderer's retire ring once the last frame that evaluated it has passed its fence; its own
        // viewport leaves the context that replaced it untouched.
        // What it did, as a count (a run's receipt: every evaluation recorded, or how many Streamline refused).
        std::cerr << "[dlss] " << (rr_ ? "DLSS with Ray Reconstruction" : "DLSS") << " (Vulkan) ends: " << recorded_count_
                  << " evaluations recorded, " << refused_count_ << " refused, at most "
                  << g_evaluations_between_presents.load(std::memory_order_relaxed) << " between two presents\n";
        if (g_api.dlss && g_api.free_resources != nullptr) {
            (void)g_api.free_resources(sl::kFeatureDLSS, viewport_);
            if (rr_) {
                (void)g_api.free_resources(sl::kFeatureDLSS_RR, viewport_);  // and DLSS alone, for frames without guides
            }
        }
    }

    // rt::Denoiser: DLSS Ray Reconstruction takes every signal raw and the guides of each frame.
    [[nodiscard]] std::uint32_t raw_signals() const noexcept override { return rr_ ? rt::kSignalAll : 0u; }
    void guides(const rt::DenoiseGuides& guides) noexcept override { guides_ = guides; }
    rt::DenoiseGuides pending_guides() const noexcept override { return guides_; }
    [[nodiscard]] rt::Denoiser* denoiser() noexcept override { return rr_ ? this : nullptr; }

    bool evaluate(const TemporalUpscaleInputs& in) override {
        if (!streamline::dlss_supported() || in.commands == VK_NULL_HANDLE) {
            return false;
        }
        // A second evaluation before the present (an interpolated generated frame, a second scene) takes a new frame
        // token: Streamline rejects different constants under one.
        if (evaluated_ && g_generation.frame_index() == evaluated_index_) {
            g_generation.next_frame_index();
        }
        evaluated_ = true;
        evaluated_index_ = g_generation.frame_index();
        sl::FrameToken* const token = g_generation.token();
        if (token == nullptr) {
            return failed("frame token");
        }
        sl::Constants constants{};
        streamline_common::fill_constants(constants, in, camera_);
        // Ray Reconstruction where the tracer left this frame's guides; a frame without them (the title, a menu: the
        // tracer did not run) takes DLSS alone.
        if (rr_ && std::exchange(guides_.valid, false)) {
            const bool given = guides_.light != nullptr && guides_.light_out != nullptr;
            const bool drew = given ? evaluate_rr(in, *token, constants) : failed("ray reconstruction light");
            if (refusals_.last(drew)) {
                g_api.dlssd = false;
                std::cerr << "[dlss] ray reconstruction refused frame after frame: it is left out until the next start\n";
            }
            if (given) {
                return drew;
            }
        }
        if (g_api.set_constants(constants, *token, viewport_) != sl::Result::eOk) {
            return failed("constants");
        }
        // Frame generation reads the camera from its own viewport (0): the same constants, under the same token.
        if (streamline::frame_generation_supported()) {
            (void)g_api.set_constants(constants, *token, sl::ViewportHandle{0u});
        }
        if (options_.outputWidth != in.output_width || options_.outputHeight != in.output_height) {
            options_.mode = mode_;
            options_.outputWidth = in.output_width;
            options_.outputHeight = in.output_height;
            // The scene target is display values, past white with HDR output: exposed already, so DLSS works out no exposure
            // of its own, which a flash or a lamp coming into view would pump.
            options_.colorBuffersHDR = wide_ ? sl::Boolean::eTrue : sl::Boolean::eFalse;
            options_.useAutoExposure = sl::Boolean::eFalse;
            streamline_common::dlss_models(options_);
            if (g_api.dlss_set_options(viewport_, options_) != sl::Result::eOk) {
                options_.outputWidth = 0u;
                return failed("options");
            }
        }
        temporal_barriers(in, false);
        sl::Resource color = resource(in.color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        sl::Resource depth = resource(in.depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        sl::Resource motion = resource(in.motion, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        sl::Resource output = resource(in.output, VK_IMAGE_LAYOUT_GENERAL);
        sl::Extent render{};
        render.width = in.render_width;
        render.height = in.render_height;
        sl::Extent upscaled{};
        upscaled.width = in.output_width;
        upscaled.height = in.output_height;
        const sl::ResourceTag tags[] = {
            sl::ResourceTag(&color, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &render),
            sl::ResourceTag(&output, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &upscaled),
            sl::ResourceTag(&depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilEvaluate, &render),
            sl::ResourceTag(&motion, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilEvaluate, &render)};
        bool recorded = g_api.set_tag_for_frame(*token, viewport_, tags, 4u, in.commands) == sl::Result::eOk;
        if (!recorded) {
            failed("tags");
        } else {
            const sl::BaseStructure* inputs[] = {&viewport_};
            const sl::Result result = g_api.evaluate_feature(sl::kFeatureDLSS, *token, inputs, 1u, in.commands);
            recorded = result == sl::Result::eOk;
            if (!recorded) {
                failed("evaluate");
            } else {
                ++recorded_count_;
                note_evaluation();
            }
        }
        temporal_barriers(in, true);
        return recorded;
    }

    unsigned jitter_phase_count(unsigned render_width, unsigned output_width) const override {
        return streamline_common::jitter_phases(render_width, output_width, rr_);
    }

    // The mode's range (NGX evaluates no width under it).
    unsigned smallest_render_width() const noexcept override { return smallest_width_; }

    void jitter_offset(unsigned index, unsigned phase_count, float& x, float& y) const override {
        streamline_common::jitter(index, phase_count, x, y);
    }

    const char* name() const noexcept override { return rr_ ? "DLSS Ray Reconstruction" : "DLSS"; }

private:
    // DLSS Ray Reconstruction: the composited picture of this frame's raw signals with the tracer's guides
    // (rt_rr_guides.hlsl), denoised and upscaled in one.
    bool evaluate_rr(const TemporalUpscaleInputs& in, sl::FrameToken& token, sl::Constants& constants) {
        const rt::DenoiseGuides guides = guides_;
        if (!streamline::dlss_rr_supported()) {
            return failed("ray reconstruction not supported");
        }
        if (g_api.set_constants(constants, token, viewport_) != sl::Result::eOk) {
            return failed("ray reconstruction constants");
        }
        // Frame generation reads the camera from its own viewport (0), with Ray Reconstruction as with DLSS alone: the
        // same constants under the same token (A-019: by the early return to this path it never had them).
        if (streamline::frame_generation_supported()) {
            (void)g_api.set_constants(constants, token, sl::ViewportHandle{0u});
        }
        if (rr_options_.outputWidth != in.output_width || rr_options_.outputHeight != in.output_height ||
            std::memcmp(rr_view_, guides.world_to_view, sizeof(rr_view_)) != 0) {
            // One place fills them for both renderers: ePresetF on every mode, linear HDR colour, packed normals (spec 4.1).
            rt::fill_dlssd_options(rr_options_, mode_, in.output_width, in.output_height);
            streamline_common::camera_matrices(guides.world_to_view, rr_options_.worldToCameraView, rr_options_.cameraViewToWorld);
            std::memcpy(rr_view_, guides.world_to_view, sizeof(rr_view_));
            if (g_api.dlssd_set_options(viewport_, rr_options_) != sl::Result::eOk) {
                rr_options_.outputWidth = 0u;
                return failed("ray reconstruction options");
            }
            if (!rr_reported_) {
                rr_reported_ = true;
                std::cerr << "[dlss] ray reconstruction (Vulkan): " << in.render_width << 'x' << in.render_height << " -> "
                          << in.output_width << 'x' << in.output_height << ", jitter " << in.jitter_x << ' ' << in.jitter_y
                          << ", motion in render pixels (current to previous, unjittered), depth reversed, reset "
                          << (in.reset ? 1 : 0) << '\n';
            }
        }
        temporal_barriers(in, false);
        // The scene as light and the image its answer goes to (rt_light_boundary.hlsl), not the scene's own targets.
        sl::Resource color = traced(guides.light);
        sl::Resource depth = resource(in.depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        sl::Resource motion = resource(in.motion, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        sl::Resource output = traced(guides.light_out, VK_IMAGE_LAYOUT_GENERAL);
        sl::Resource diffuse = traced(guides.diffuse_albedo);
        sl::Resource specular = traced(guides.specular_albedo);
        sl::Resource normal = traced(guides.normal_roughness);
        sl::Resource hit = traced(guides.hit_distance);
        sl::Resource diffuse_hit = traced(guides.diffuse_hit_distance);
        sl::Resource specular_motion = traced(guides.specular_motion);
        // The reactive mask as the bias toward this frame's colour (as the Direct3D 12 bridge's).
        const bool biased = in.reactive.image != VK_NULL_HANDLE;
        sl::Resource bias = biased ? resource(in.reactive, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) : sl::Resource{};
        sl::Extent render{};
        render.width = in.render_width;
        render.height = in.render_height;
        sl::Extent upscaled{};
        upscaled.width = in.output_width;
        upscaled.height = in.output_height;
        const sl::ResourceTag tags[] = {
            sl::ResourceTag(&color, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &render),
            sl::ResourceTag(&output, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &upscaled),
            sl::ResourceTag(&depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilEvaluate, &render),
            sl::ResourceTag(&motion, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilEvaluate, &render),
            sl::ResourceTag(&diffuse, sl::kBufferTypeAlbedo, sl::ResourceLifecycle::eValidUntilEvaluate, &render),
            sl::ResourceTag(&specular, sl::kBufferTypeSpecularAlbedo, sl::ResourceLifecycle::eValidUntilEvaluate, &render),
            sl::ResourceTag(&normal, sl::kBufferTypeNormalRoughness, sl::ResourceLifecycle::eValidUntilEvaluate, &render),
            sl::ResourceTag(&hit, sl::kBufferTypeSpecularHitDistance, sl::ResourceLifecycle::eValidUntilEvaluate, &render),
            sl::ResourceTag(&diffuse_hit, sl::kBufferTypeDiffuseHitDistance, sl::ResourceLifecycle::eValidUntilEvaluate, &render),
            sl::ResourceTag(&specular_motion, sl::kBufferTypeSpecularMotionVectors, sl::ResourceLifecycle::eValidUntilEvaluate,
                            &render),
            sl::ResourceTag(&bias, sl::kBufferTypeBiasCurrentColorHint, sl::ResourceLifecycle::eValidUntilEvaluate, &render)};
        const std::uint32_t tag_count = biased ? 11u : 10u;
        if (!formats_told_) {
            // Streamline refuses an image with no format (isFormatSupported, each evaluation): named once, by buffer type.
            formats_told_ = true;
            for (std::uint32_t i = 0u; i < tag_count; ++i) {
                if (tags[i].resource != nullptr && tags[i].resource->nativeFormat == static_cast<std::uint32_t>(VK_FORMAT_UNDEFINED)) {
                    std::cerr << "[dlss] ray reconstruction (Vulkan): buffer type " << static_cast<unsigned>(tags[i].type)
                              << " has no format\n";
                }
            }
        }
        bool recorded = g_api.set_tag_for_frame(token, viewport_, tags, tag_count, in.commands) == sl::Result::eOk;
        if (!recorded) {
            failed("ray reconstruction tags");
        } else {
            const sl::BaseStructure* inputs[] = {&viewport_};
            recorded = g_api.evaluate_feature(sl::kFeatureDLSS_RR, token, inputs, 1u, in.commands) == sl::Result::eOk;
            if (!recorded) {
                failed("ray reconstruction evaluate");
            } else {
                ++recorded_count_;
                note_evaluation();
            }
        }
        temporal_barriers(in, true);
        return recorded;
    }

    // Each different failure once (the reasons are literals).
    bool failed(const char* what) {
        ++refused_count_;
        for (const char*& seen : reported_) {
            if (seen == what) {
                break;
            }
            if (seen == nullptr) {
                seen = what;
                std::cerr << "[dlss] evaluate failed: " << what << '\n';
                break;
            }
        }
        return false;
    }

    sl::ViewportHandle viewport_{streamline_common::next_dlss_viewport()};
    std::uint64_t recorded_count_ = 0u, refused_count_ = 0u;  // evaluations Streamline recorded, and refusals at any step
    sl::DLSSMode mode_;
    sl::DLSSOptions options_{};
    streamline_common::CameraHistory camera_;
    const char* reported_[16] = {};
    bool rr_ = false;
    bool wide_ = false;  // the colour holds light past white (colorBuffersHDR)
    unsigned smallest_width_ = 0u;
    rt::DenoiseGuides guides_{};
    rt::DenoiserRefusals refusals_;
    sl::DLSSDOptions rr_options_{};
    float rr_view_[12] = {};
    bool rr_reported_ = false;
    bool formats_told_ = false;
    bool evaluated_ = false;
    std::uint32_t evaluated_index_ = 0u;
};

}  // namespace

void open_frame(bool amd_generation) noexcept {
    const RenderConfig cfg = get_render_config();
    set_frame_generation_running(amd_generation || (streamline::frame_generation_supported() && cfg.frame_generation == 1u &&
                                                    cfg.upscaler == 3u && streamline::dlss_supported()));
    // The player's Reflex mode, generating or not (A2.1): the pacer sets it, sleeps under it and marks the start.
    // The sleep is never under the lock: the game's thread takes it to mark its input read.
    const bool generating = frame_generation_running();
    if (galaxy::math::begin_frame_apart(g_latency_lock, g_latency, chosen_latency_mode(), generating,
                                        galaxy::render::vendor_latency::may_sleep(generating))) {
        return;
    }
    if (galaxy::render::vendor_latency::sleep(generating)) {
        return;  // AMD's Anti-Lag 2 slept and marked the start
    }
    g_generation.marker(streamline::Marker::kSimulationStart);
}

bool presents_through_streamline() noexcept { return g_presents_hooked; }

void mark_submit_start() noexcept {
    latency_stage(streamline::Marker::kSimulationEnd);
    latency_stage(streamline::Marker::kRenderSubmitStart);
}

void mark_submit_end() noexcept { latency_stage(streamline::Marker::kRenderSubmitEnd); }

void mark_present_start() noexcept { latency_stage(streamline::Marker::kPresentStart); }

void mark_present_end() noexcept {
    g_evaluations_since_present.store(0u, std::memory_order_relaxed);
    latency_stage(streamline::Marker::kPresentEnd);
}

bool generation_vsync() noexcept { return g_generation.vsync(); }

void generation_off() noexcept { g_generation.set(0u, false, 0.0f); }

void set_generation(unsigned generated, bool dynamic, float target_fps) noexcept { g_generation.set(generated, dynamic, target_fps); }

void tag_generation_inputs(VkCommandBuffer commands, const TemporalImage& depth, const TemporalImage& motion, unsigned render_width,
                           unsigned render_height, VkImageLayout depth_layout, VkImageLayout motion_layout) noexcept {
    sl::FrameToken* const token = g_generation.supported() ? g_generation.token() : nullptr;
    if (token == nullptr) {
        return;
    }
    sl::Resource depth_resource = resource(depth, depth_layout);
    sl::Resource motion_resource = resource(motion, motion_layout);
    sl::Extent render{};
    render.width = render_width;
    render.height = render_height;
    // The scene's targets are cleared and reused before the present: Streamline copies them now.
    const sl::ResourceTag tags[] = {
        sl::ResourceTag(&depth_resource, sl::kBufferTypeDepth, sl::ResourceLifecycle::eOnlyValidNow, &render),
        sl::ResourceTag(&motion_resource, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eOnlyValidNow, &render)};
    if (g_api.set_tag_for_frame(*token, sl::ViewportHandle{0u}, tags, 2u, commands) == sl::Result::eOk) {
        g_generation.note_tagged();
    } else {
        static bool reported = false;
        if (!reported) {
            reported = true;
            std::cerr << "[dlss-g] tagging failed\n";
        }
    }
}

void tag_backbuffer_region(VkCommandBuffer commands, unsigned left, unsigned top, unsigned width, unsigned height) noexcept {
    sl::FrameToken* const token = g_generation.tagged() && width != 0u && height != 0u ? g_generation.token() : nullptr;
    if (token == nullptr) {
        return;
    }
    sl::Extent region{};
    region.left = left;
    region.top = top;
    region.width = width;
    region.height = height;
    const sl::ResourceTag tag(nullptr, sl::kBufferTypeBackbuffer, sl::ResourceLifecycle{}, &region);
    (void)g_api.set_tag_for_frame(*token, sl::ViewportHandle{0u}, &tag, 1u, commands);
}

void tag_hudless(VkCommandBuffer commands, const TemporalImage* picture) noexcept {
    sl::FrameToken* const token = g_generation.tagged() ? g_generation.token() : nullptr;
    if (token == nullptr) {
        return;
    }
    sl::Extent extent{};
    sl::Resource image{};
    if (picture != nullptr) {
        image = resource(*picture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        extent.width = picture->width;
        extent.height = picture->height;
    }
    const sl::ResourceTag tag(picture != nullptr ? &image : nullptr, sl::kBufferTypeHUDLessColor, sl::ResourceLifecycle::eValidUntilPresent,
                              picture != nullptr ? &extent : nullptr);
    (void)g_api.set_tag_for_frame(*token, sl::ViewportHandle{0u}, &tag, 1u, commands);
}

std::unique_ptr<TemporalUpscaler> create_dlss_upscaler(unsigned render_width, unsigned render_height, unsigned output_width,
                                                       unsigned output_height, unsigned quality, bool ray_reconstruction,
                                                       bool wide) {
    if (!streamline::dlss_supported() || render_width == 0u || render_height == 0u || output_width == 0u || output_height == 0u) {
        return nullptr;
    }
    ray_reconstruction = ray_reconstruction && streamline::dlss_rr_supported();
    // A mode evaluates only render widths inside its range: the requested one, else the next higher-quality one that holds
    // this width.
    const unsigned mode = quality == 5u ? 1u : std::min(quality, 4u);  // no ultra quality mode: quality
    for (unsigned candidate = mode + 1u; candidate-- > 0u;) {
        sl::DLSSOptions options{};
        options.mode = streamline_common::dlss_mode(candidate);
        options.outputWidth = output_width;
        options.outputHeight = output_height;
        sl::DLSSOptimalSettings settings{};
        if (g_api.dlss_get_optimal_settings(options, settings) == sl::Result::eOk && render_width >= settings.renderWidthMin &&
            render_width <= settings.renderWidthMax) {
            std::cerr << "[dlss] " << render_width << 'x' << render_height << " -> " << output_width << 'x' << output_height << " mode "
                      << candidate << " of requested " << quality << '\n';
            return std::make_unique<DlssUpscaler>(candidate, ray_reconstruction, wide, settings.renderWidthMin);
        }
    }
    std::cerr << "[dlss] " << render_width << 'x' << render_height << " -> " << output_width << 'x' << output_height
              << ": outside every mode's range\n";
    return std::make_unique<DlssUpscaler>(mode, ray_reconstruction, wide);
}

}  // namespace vk::streamline_vk

}  // namespace galaxy::render
