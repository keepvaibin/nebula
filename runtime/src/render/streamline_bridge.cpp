// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// NVIDIA Streamline at run time: DLSS super resolution, DLSS Frame Generation and Reflex (streamline_bridge.h).
#include "galaxy/render/streamline_bridge.h"

#include "galaxy/render/temporal_upscaler.h"
#include "galaxy/render/render_config.h"
#include "galaxy/input/input_sample_hook.h"
#include "galaxy/math/latency_policy.h"
#include "galaxy/render/rt/rt_denoiser_dlssd.h"
#include "galaxy/render/vendor_latency.h"
#include "galaxy/render_api.h"
#include "galaxy/platform_paths.h"
#include "galaxy/windows_paths.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>

#if defined(GALAXY_WITH_STREAMLINE)
#include <sl.h>
#include <sl_consts.h>
#include <sl_dlss.h>
#include <sl_dlss_g.h>
#include <sl_pcl.h>
#include <sl_reflex.h>
#include <sl_security.h>
#include "locked_file.h"
#include "streamline_common.h"
#include "streamline_frame_generation.h"
#include "streamline_plugins.h"
#include "streamline_teardown.h"
#endif

namespace galaxy::render {
namespace streamline {

std::wstring default_directory() {
    const std::filesystem::path data = galaxy::nebula_data_directory();
    if (data.empty()) {
        return std::wstring{};
    }
    return (data / L"vendor" / L"streamline-2.14.1").wstring();
}

}  // namespace streamline

#if defined(GALAXY_WITH_STREAMLINE)

namespace {

// The interposer's exports, resolved once (Nebula does not link Streamline).
struct Api {
    PFun_slInit* init{};
    PFun_slShutdown* shutdown{};
    PFun_slIsFeatureSupported* is_feature_supported{};
    PFun_slSetD3DDevice* set_d3d_device{};
    PFun_slUpgradeInterface* upgrade_interface{};
    PFun_slGetNativeInterface* get_native_interface{};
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
    bool dlssd_loaded = false;  // its plugins installed and loaded
    bool dlssg_loaded = false;      // requested at startup and its plugins installed
    bool latency_loaded = false;    // Reflex and PCL installed: low latency and the markers, with or without generation
};
Api g_api;
streamline_common::FrameGeneration g_generation;
std::wstring g_directory;
// Streamline's proxies live until it shuts down: a released device proxy
// clears Streamline's device, and its command queue proxy points at it.
Microsoft::WRL::ComPtr<ID3D12Device> g_device_proxy;
Microsoft::WRL::ComPtr<IDXGIFactory4> g_factory_proxy;
// slInit or slSetD3DDevice failed, or sl.common.dll came to another address (CommonPlace): a later start can crash or never
// return. Streamline stays off until the program ends (DLSS is missing; the game plays on).
bool g_given_up = false;

// A2.1: Reflex as one vendor of the low latency pacer (galaxy/math/latency_policy.h): the player's mode (Off, On, Boost;
// frame generation raises Off to On) set through slReflexSetOptions whenever it changes, the sleep and the stage markers
// through the shared frame generation (its frame token), and the controller input sample (PCL's marker that took the
// place of the deprecated eInputSample) when the host reads the pads. The pacer runs on the renderer's thread and the
// input read on the game's: one lock keeps the frame token they share whole.
struct ReflexBackend {
    PFun_slReflexSetOptions* set_options{};
    PFun_slPCLSetMarker* set_marker{};
};
ReflexBackend g_reflex;
galaxy::math::LatencyPacer g_latency;
std::mutex g_latency_lock;
streamline_common::PluginDoor g_door;  // the plugin functions the settings ask (dlss_min_render_width)

[[nodiscard]] sl::ReflexMode reflex_mode_of(galaxy::math::LatencyMode mode) noexcept {
    switch (mode) {
    case galaxy::math::LatencyMode::On: return sl::ReflexMode::eLowLatency;
    case galaxy::math::LatencyMode::Boost: return sl::ReflexMode::eLowLatencyWithBoost;
    case galaxy::math::LatencyMode::Off: break;
    }
    return sl::ReflexMode::eOff;
}

bool reflex_set_mode(void* self, galaxy::math::LatencyMode mode) {
    auto* backend = static_cast<ReflexBackend*>(self);
    sl::ReflexOptions options{};
    options.mode = reflex_mode_of(mode);
    // Boost keeps the GPU's clocks up when the CPU bounds the frame; the markers let Reflex time the sleep from them.
    options.useMarkersToOptimize = true;
    const sl::Result result = backend->set_options(options);
    if (result != sl::Result::eOk) {
        std::cerr << "[streamline] Reflex mode: " << streamline_common::result_name(result) << '\n';
        return false;
    }
    std::cerr << "[streamline] Reflex " << (mode == galaxy::math::LatencyMode::Off ? "off" : mode == galaxy::math::LatencyMode::On ? "on" : "on + boost")
              << '\n';
    return true;
}

void reflex_sleep_frame(void*, std::uint64_t) { g_generation.sleep(); }

void reflex_mark(void* self, std::uint64_t, galaxy::math::LatencyStage stage) {
    using galaxy::math::LatencyStage;
    switch (stage) {
    case LatencyStage::SimulationStart: g_generation.marker(streamline::Marker::kSimulationStart); return;
    case LatencyStage::SimulationEnd: g_generation.marker(streamline::Marker::kSimulationEnd); return;
    case LatencyStage::RenderSubmitStart: g_generation.marker(streamline::Marker::kRenderSubmitStart); return;
    case LatencyStage::RenderSubmitEnd: g_generation.marker(streamline::Marker::kRenderSubmitEnd); return;
    case LatencyStage::PresentStart: g_generation.marker(streamline::Marker::kPresentStart); return;
    case LatencyStage::PresentEnd: g_generation.marker(streamline::Marker::kPresentEnd); return;
    case LatencyStage::InputSample: break;
    }
    auto* backend = static_cast<ReflexBackend*>(self);
    if (sl::FrameToken* const frame = g_generation.token(); frame != nullptr) {
        (void)backend->set_marker(sl::PCLMarker::eControllerInputSample, *frame);
    }
}

void reflex_input_sampled() noexcept {
    const std::lock_guard<std::mutex> lock(g_latency_lock);
    g_latency.input_sampled();
}

// The low latency mode a frame runs: the player's choice (the Graphics page's Reflex row), with frame generation's
// need on top (latency_mode).
[[nodiscard]] galaxy::math::LatencyMode chosen_latency_mode() noexcept {
    switch (get_render_config().chosen.reflex) {
    case ReflexMode::On: return galaxy::math::LatencyMode::On;
    case ReflexMode::Boost: return galaxy::math::LatencyMode::Boost;
    case ReflexMode::Off: break;
    }
    return galaxy::math::LatencyMode::Off;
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

using streamline_common::result_name;

}  // namespace

namespace streamline {

bool startup(const std::wstring& directory, bool frame_generation) noexcept {
    if (g_given_up) {
        return false;
    }
    if (g_api.initialized) {
        return true;
    }
    if (directory.empty()) {
        return false;
    }
    try {
        g_directory = directory;
        const std::wstring interposer = galaxy::windows::library_path(g_directory + L"\\sl.interposer.dll");  // any length
        if (GetFileAttributesW(interposer.c_str()) == INVALID_FILE_ATTRIBUTES) {
            std::cerr << "[streamline] not installed\n";
            return false;
        }
        HMODULE module = nullptr;
        {
            // Held from the check to the load: the file checked is the file loaded.
            const LockedFile held(interposer.c_str());
            if (!held.held()) {
                std::cerr << "[streamline] sl.interposer.dll could not be opened: not loaded\n";
                return false;
            }
            // Streamline's own check: an Authenticode signature chaining to a
            // trusted root, by Streamline's signing key.
            const auto verify_from = std::chrono::steady_clock::now();
            const bool signed_by_nvidia = sl::security::verifyEmbeddedSignature(interposer.c_str());
            boot_part("streamline signature", verify_from);
            if (!signed_by_nvidia) {
                std::cerr << "[streamline] sl.interposer.dll is not signed by NVIDIA: not loaded\n";
                return false;
            }
            const auto load_from = std::chrono::steady_clock::now();
            module = LoadLibraryExW(interposer.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
            boot_part("streamline load", load_from);
        }
        if (module == nullptr) {
            std::cerr << "[streamline] sl.interposer.dll did not load\n";
            return false;
        }
        Api api{};
        if (!resolve(module, "slInit", api.init) || !resolve(module, "slShutdown", api.shutdown) ||
            !resolve(module, "slIsFeatureSupported", api.is_feature_supported) ||
            !resolve(module, "slSetD3DDevice", api.set_d3d_device) ||
            !resolve(module, "slUpgradeInterface", api.upgrade_interface) ||
            !resolve(module, "slGetNativeInterface", api.get_native_interface) ||
            !resolve(module, "slGetFeatureFunction", api.get_feature_function) ||
            !resolve(module, "slGetNewFrameToken", api.get_new_frame_token) ||
            !resolve(module, "slSetConstants", api.set_constants) ||
            !resolve(module, "slSetTagForFrame", api.set_tag_for_frame) ||
            !resolve(module, "slEvaluateFeature", api.evaluate_feature) ||
            !resolve(module, "slFreeResources", api.free_resources)) {
            FreeLibrary(module);  // nothing was initialised: the interposer is not kept loaded
            return false;
        }
        sl::Preferences preferences{};
        preferences.showConsole = false;
        preferences.logLevel = sl::LogLevel::eDefault;
        static const wchar_t* paths[1]{};
        paths[0] = g_directory.c_str();
        preferences.pathsToPlugins = paths;
        preferences.numPathsToPlugins = 1u;
        preferences.pathToLogsAndData = nullptr;
        preferences.logMessageCallback = &log_message;
        // Manual hooking; no over-the-air updates: the installed, signed
        // plugins are the ones that run.
        preferences.flags = sl::PreferenceFlags::eDisableCLStateTracking |
                            sl::PreferenceFlags::eUseManualHooking |
                            sl::PreferenceFlags::eUseFrameBasedResourceTagging;
        const auto installed = [&](const wchar_t* name) {
            return GetFileAttributesW((g_directory + L"\\" + name).c_str()) != INVALID_FILE_ATTRIBUTES;
        };
        // The plugins this start loads (streamline_plugins.h): Frame Generation only when the game starts with it
        // chosen (its proxy costs every frame, generating or not); Reflex and PCL (low latency and the markers) and DLSS
        // Ray Reconstruction (the tracer's outside denoiser, 22.20) whenever installed (Ray Reconstruction runs only
        // while the tracer does and the player has chosen DLSS).
        streamline_plugins::Installed found;
        found.dlss = true;
        found.dlss_g = installed(L"sl.dlss_g.dll") && installed(L"nvngx_dlssg.dll");
        found.reflex = installed(L"sl.reflex.dll");
        found.pcl = installed(L"sl.pcl.dll");
        found.dlss_rr = installed(L"sl.dlss_d.dll") && installed(L"nvngx_dlssd.dll");
        const streamline_plugins::Load load = streamline_plugins::plugins_to_load(streamline_plugins::Api::D3D12,
                                                                                         frame_generation ? 1u : 0u, found);
        if (frame_generation && !load.dlss_g) {
            std::cerr << "[streamline] DLSS Frame Generation is not installed\n";
        }
        const bool dlssg = load.dlss_g;
        const bool dlssd = load.dlss_rr;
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
        preferences.renderAPI = sl::RenderAPI::eD3D12;
        streamline_common::common_place.give();
        const auto init_from = std::chrono::steady_clock::now();
        const sl::Result result = api.init(preferences, sl::kSDKVersion);
        boot_part("slInit", init_from);
        if (result != sl::Result::eOk) {
            g_given_up = true;  // not initialized: there is nothing to shut down
            std::cerr << "[streamline] slInit: " << result_name(result) << "; it stays off until the next start of the game\n";
            return false;
        }
        if (!streamline_common::common_place.same()) {
            g_given_up = true;
            std::cerr << "[streamline] its library came to another address than at the last start: it stays off until the next start of the game\n";
            (void)api.shutdown();
            return false;
        }
        api.initialized = true;
        api.dlssg_loaded = dlssg;
        api.latency_loaded = load.reflex && load.pcl;
        api.dlssd_loaded = dlssd;
        g_api = api;
        g_generation.is_feature_supported = api.is_feature_supported;
        g_generation.get_feature_function = api.get_feature_function;
        g_generation.get_new_frame_token = api.get_new_frame_token;
        g_generation.set_tag_for_frame = api.set_tag_for_frame;
        return true;
    } catch (...) {
        return false;
    }
}

bool active() noexcept { return g_api.initialized; }

bool attach_device(ID3D12Device* device, const LUID& adapter) noexcept {
    if (!g_api.initialized || device == nullptr) {
        return false;
    }
    const auto set_from = std::chrono::steady_clock::now();
    sl::Result result = g_api.set_d3d_device(device);
    boot_part("slSetD3DDevice", set_from);
    if (result != sl::Result::eOk) {
        g_given_up = true;
        std::cerr << "[streamline] slSetD3DDevice: " << result_name(result) << "; it stays off until the next start of the game\n";
        shutdown();
        return false;
    }
    boot_step("streamline: device set");
    LUID luid = adapter;
    sl::AdapterInfo info{};
    info.deviceLUID = reinterpret_cast<std::uint8_t*>(&luid);
    info.deviceLUIDSizeInBytes = sizeof(LUID);
    result = g_api.is_feature_supported(sl::kFeatureDLSS, info);
    if (result != sl::Result::eOk) {
        std::cerr << "[streamline] DLSS unavailable: " << result_name(result) << '\n';
        return false;
    }
    void* optimal = nullptr;
    void* options = nullptr;
    if (g_api.get_feature_function(sl::kFeatureDLSS, "slDLSSGetOptimalSettings", optimal) != sl::Result::eOk ||
        g_api.get_feature_function(sl::kFeatureDLSS, "slDLSSSetOptions", options) != sl::Result::eOk ||
        optimal == nullptr || options == nullptr) {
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
        result = g_api.is_feature_supported(sl::kFeatureDLSS_RR, info);
        if (result == sl::Result::eOk &&
            g_api.get_feature_function(sl::kFeatureDLSS_RR, "slDLSSDSetOptions", rr_options) == sl::Result::eOk &&
            rr_options != nullptr) {
            g_api.dlssd_set_options = reinterpret_cast<PFun_slDLSSDSetOptions*>(rr_options);
            g_api.dlssd = true;
            std::cerr << "[streamline] DLSS Ray Reconstruction ready\n";
        } else {
            std::cerr << "[streamline] DLSS Ray Reconstruction unavailable: " << result_name(result) << '\n';
        }
    }
    boot_step("streamline: dlss");
    if (g_api.latency_loaded) {
        g_generation.attach_latency(info);
        void* set_options = nullptr;
        void* set_marker = nullptr;
        if (g_generation.latency() &&
            g_api.get_feature_function(sl::kFeatureReflex, "slReflexSetOptions", set_options) == sl::Result::eOk &&
            g_api.get_feature_function(sl::kFeaturePCL, "slPCLSetMarker", set_marker) == sl::Result::eOk && set_options != nullptr &&
            set_marker != nullptr) {
            g_reflex.set_options = reinterpret_cast<PFun_slReflexSetOptions*>(set_options);
            g_reflex.set_marker = reinterpret_cast<PFun_slPCLSetMarker*>(set_marker);
            const std::lock_guard<std::mutex> lock(g_latency_lock);
            g_latency.bind(galaxy::math::latency_vendor(galaxy::math::kPciNvidia, true, false, false),
                           galaxy::math::LatencyBackend{&g_reflex, &reflex_set_mode, &reflex_sleep_frame, &reflex_mark});
            galaxy::input::install_input_sampled(&reflex_input_sampled);
        }
    }
    if (g_api.dlssg_loaded) {
        g_generation.attach(info);
        boot_step("streamline: frame generation");
    }
    return true;
}

bool dlss_supported() noexcept { return g_api.initialized && g_api.dlss; }

bool dlss_rr_supported() noexcept { return g_api.initialized && g_api.dlss && g_api.dlssd; }

bool frame_generation_supported() noexcept { return g_api.initialized && g_generation.supported(); }

unsigned frame_generation_max() noexcept { return g_generation.max(); }

bool frame_generation_dynamic() noexcept { return g_generation.dynamic(); }

unsigned frame_index() noexcept { return g_generation.frame_index(); }

void marker(Marker m) noexcept {
    const std::lock_guard<std::mutex> lock(g_latency_lock);
    // AMD's or Intel's low latency drives this adapter (Reflex is NVIDIA's alone): its pacer marks the frame.
    if (!g_latency.bound() && galaxy::render::vendor_latency::marker(static_cast<unsigned>(m))) {
        return;
    }
    if (!g_latency.bound() || !g_latency.open()) {
        g_generation.marker(m);  // no pacer, or a frame it did not open: as before (the frame index moves on at the end)
        return;
    }
    if (m == Marker::kSimulationStart) {
        return;  // the pacer marks it right after its sleep (reflex_sleep)
    }
    using galaxy::math::LatencyStage;
    constexpr LatencyStage kStages[] = {LatencyStage::SimulationStart, LatencyStage::SimulationEnd, LatencyStage::RenderSubmitStart,
                                        LatencyStage::RenderSubmitEnd, LatencyStage::PresentStart, LatencyStage::PresentEnd};
    g_latency.stage(kStages[static_cast<unsigned>(m)]);
}

// Reflex drives this adapter (its plugins loaded and its functions found): the Graphics page offers its modes.
bool latency_ready() noexcept {
    const std::lock_guard<std::mutex> lock(g_latency_lock);
    return g_api.initialized && g_latency.bound();
}

// The frame's start: the player's mode applied when it changed, the sleep under it, the simulation's start.
void reflex_sleep() noexcept {
    // Never under the lock: the game's thread takes it to mark its input read.
    const bool generating = frame_generation_running();
    const bool may_sleep = galaxy::render::vendor_latency::may_sleep(generating);
    if (galaxy::math::begin_frame_apart(g_latency_lock, g_latency, chosen_latency_mode(), generating, may_sleep)) {
        return;
    }
    if (galaxy::render::vendor_latency::sleep(generating)) {
        return;  // AMD's or Intel's low latency slept and marked the start
    }
    if (may_sleep) {
        g_generation.sleep();
    }
}

bool tag_frame_generation(const FrameGenerationInputs& in) noexcept {
    if (!frame_generation_supported() || in.list == nullptr || in.depth == nullptr || in.motion == nullptr) {
        return false;
    }
    sl::FrameToken* const token = g_generation.token();
    if (token == nullptr) {
        return false;
    }
    sl::Resource depth(sl::ResourceType::eTex2d, in.depth, in.common ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_DEPTH_WRITE);
    sl::Resource motion(sl::ResourceType::eTex2d, in.motion, in.common ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_RENDER_TARGET);
    sl::Extent render{};
    render.width = in.render_width;
    render.height = in.render_height;
    // The scene's targets are cleared and reused before the present: Streamline copies them now.
    const sl::ResourceTag tags[] = {
        sl::ResourceTag(&depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eOnlyValidNow, &render),
        sl::ResourceTag(&motion, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eOnlyValidNow, &render)};
    const sl::ViewportHandle viewport{0u};
    if (g_api.set_tag_for_frame(*token, viewport, tags, 2u, in.list) != sl::Result::eOk) {
        static bool reported = false;
        if (!reported) {
            reported = true;
            std::cerr << "[dlss-g] tagging failed\n";
        }
        return false;
    }
    g_generation.note_tagged();
    return true;
}

void tag_backbuffer_region(ID3D12GraphicsCommandList* list, unsigned left, unsigned top, unsigned width,
                           unsigned height) noexcept {
    if (!frame_generation_supported() || !g_generation.tagged() || width == 0u || height == 0u) {
        return;
    }
    sl::FrameToken* const token = g_generation.token();
    if (token == nullptr) {
        return;
    }
    sl::Extent region{};
    region.left = left;
    region.top = top;
    region.width = width;
    region.height = height;
    const sl::ResourceTag tag(nullptr, sl::kBufferTypeBackbuffer, sl::ResourceLifecycle{}, &region);
    (void)g_api.set_tag_for_frame(*token, sl::ViewportHandle{0u}, &tag, 1u, list);
}

void tag_hudless(ID3D12GraphicsCommandList* list, ID3D12Resource* hudless, unsigned width,
                 unsigned height, bool common) noexcept {
    if (!frame_generation_supported() || !g_generation.tagged()) {
        return;
    }
    sl::FrameToken* const token = g_generation.token();
    if (token == nullptr) {
        return;
    }
    sl::Resource resource(sl::ResourceType::eTex2d, hudless, common ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_RENDER_TARGET);
    sl::Extent extent{};
    extent.width = width;
    extent.height = height;
    const sl::ResourceTag tag(hudless != nullptr ? &resource : nullptr, sl::kBufferTypeHUDLessColor,
                              sl::ResourceLifecycle::eValidUntilPresent, hudless != nullptr ? &extent : nullptr);
    (void)g_api.set_tag_for_frame(*token, sl::ViewportHandle{0u}, &tag, 1u, list);
}

void set_frame_generation(unsigned generated, bool dynamic, float target_fps) noexcept {
    g_generation.set(generated, dynamic, target_fps);
}

unsigned frames_presented() noexcept { return g_generation.presented(); }

// The proxies stand in for the game's queue and swap chain whenever Streamline started (streamline_plugins.h
// interposes_swap_chain): manual hooking needs the common plugin's presentCommon each frame, which runs in the proxy
// swap chain's Present. Without it (DLSS or Ray Reconstruction alone took the game's own) each evaluation logged
// "presentCommon() was not observed" and Streamline's per-frame bookkeeping and collection never ran (A-003).
Microsoft::WRL::ComPtr<ID3D12Device> queue_device(ID3D12Device* device) noexcept {
    if (!g_api.initialized || device == nullptr) {
        return device;
    }
    if (!g_device_proxy) {
        // The proxy holds its own reference to the device; ours stays as is.
        void* proxy = device;
        if (g_api.upgrade_interface(&proxy) != sl::Result::eOk || proxy == nullptr || proxy == device) {
            return device;
        }
        g_device_proxy.Attach(static_cast<ID3D12Device*>(proxy));
    }
    return g_device_proxy;
}

ID3D12CommandQueue* native_queue(ID3D12CommandQueue* queue) noexcept {
    void* native = nullptr;
    if (g_api.initialized && queue != nullptr && g_api.get_native_interface(queue, &native) == sl::Result::eOk && native != nullptr) {
        return static_cast<ID3D12CommandQueue*>(native);
    }
    return queue;
}

Microsoft::WRL::ComPtr<IDXGIFactory4> swap_chain_factory(IDXGIFactory4* factory) noexcept {
    if (!g_api.initialized || factory == nullptr) {
        return factory;
    }
    if (!g_factory_proxy) {
        void* proxy = factory;
        if (g_api.upgrade_interface(&proxy) != sl::Result::eOk || proxy == nullptr || proxy == factory) {
            return factory;
        }
        g_factory_proxy.Attach(static_cast<IDXGIFactory4*>(proxy));
    }
    return g_factory_proxy;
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
        std::cerr << "[streamline] slShutdown: " << result_name(result) << '\n';
    }
    // The interposer stays loaded: proxies released after this still run its code.
    g_factory_proxy.Reset();
    g_device_proxy.Reset();
    g_api.initialized = false;
    g_api.dlss_get_optimal_settings = nullptr;
    g_api.dlss_set_options = nullptr;
    g_api.dlssd_set_options = nullptr;
}

}  // namespace streamline

namespace {

using streamline_common::dlss_mode;

class DlssUpscaler final : public TemporalUpscaler, public rt::Denoiser {
public:
    DlssUpscaler(unsigned quality, bool ray_reconstruction, bool wide, unsigned smallest_width = 0u)
        : mode_(dlss_mode(quality)), rr_(ray_reconstruction), wide_(wide), smallest_width_(smallest_width) {}

    ~DlssUpscaler() override {
        // What it did, as a count (a run's receipt: every evaluation recorded, or how many Streamline refused).
        std::cerr << "[dlss] " << (rr_ ? "DLSS with Ray Reconstruction" : "DLSS") << " (Direct3D 12) ends: " << recorded_count_
                  << " evaluations recorded, " << refused_count_ << " refused\n";
        // Destroyed by the renderer's retire ring once the last frame that evaluated it has passed its fence; its own
        // viewport leaves the context that replaced it untouched.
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
        if (!streamline::dlss_supported() || in.list == nullptr || in.color == nullptr ||
            in.depth == nullptr || in.motion == nullptr || in.output == nullptr) {
            return false;
        }
        // A second evaluation before the present (an interpolated generated frame, a second scene) takes a new frame
        // token: Streamline rejects different common constants under one token and fails the evaluation.
        static std::uint32_t evaluated = 0xFFFFFFFFu;
        if (streamline::frame_index() == evaluated) {
            g_generation.next_frame_index();
        }
        sl::FrameToken* token = nullptr;
        const std::uint32_t index = streamline::frame_index();
        evaluated = index;
        if (g_api.get_new_frame_token(token, &index) != sl::Result::eOk || token == nullptr) {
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
        const D3D12_RESOURCE_STATES target = in.common ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_RENDER_TARGET;
        sl::Resource color(sl::ResourceType::eTex2d, in.color, target);
        sl::Resource depth(sl::ResourceType::eTex2d, in.depth, in.common ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_DEPTH_WRITE);
        sl::Resource motion(sl::ResourceType::eTex2d, in.motion, target);
        sl::Resource output(sl::ResourceType::eTex2d, in.output, target);
        sl::Extent render{};
        render.width = in.render_width;
        render.height = in.render_height;
        sl::Extent upscaled{};
        upscaled.width = in.output_width;
        upscaled.height = in.output_height;
        // Evaluated right below, on the same list, with nothing written between: no copy of them is needed.
        const sl::ResourceTag tags[] = {
            sl::ResourceTag(&color, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &render),
            sl::ResourceTag(&output, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &upscaled),
            sl::ResourceTag(&depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilEvaluate, &render),
            sl::ResourceTag(&motion, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilEvaluate, &render)};
        if (g_api.set_tag_for_frame(*token, viewport_, tags, 4u, in.list) != sl::Result::eOk) {
            return failed("tags");
        }
        const sl::BaseStructure* inputs[] = {&viewport_};
        const sl::Result result = g_api.evaluate_feature(sl::kFeatureDLSS, *token, inputs, 1u, in.list);
        if (result != sl::Result::eOk) {
            return failed(result_name(result));
        }
        ++recorded_count_;
        return true;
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
    bool own_barriers() const noexcept override { return true; }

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
                std::cerr << "[dlss] ray reconstruction: " << in.render_width << 'x' << in.render_height << " -> " << in.output_width
                          << 'x' << in.output_height << ", jitter " << in.jitter_x << ' ' << in.jitter_y << ", motion in render pixels"
                          << " (current to previous, unjittered), depth reversed, reset " << (in.reset ? 1 : 0) << '\n';
            }
        }
        // As evaluate: the common state on the enhanced path (the renderer handed the guides over too).
        const D3D12_RESOURCE_STATES kRead = in.common ? D3D12_RESOURCE_STATE_COMMON
                                                      : D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        const D3D12_RESOURCE_STATES target = in.common ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_RENDER_TARGET;
        // The scene as light and the image its answer goes to (rt_light_boundary.hlsl), not the scene's own targets.
        sl::Resource color(sl::ResourceType::eTex2d, guides.light, kRead);
        sl::Resource depth(sl::ResourceType::eTex2d, in.depth, in.common ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_DEPTH_WRITE);
        sl::Resource motion(sl::ResourceType::eTex2d, in.motion, target);
        sl::Resource output(sl::ResourceType::eTex2d, guides.light_out,
                            in.common ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        sl::Resource diffuse(sl::ResourceType::eTex2d, guides.diffuse_albedo, kRead);
        sl::Resource specular(sl::ResourceType::eTex2d, guides.specular_albedo, kRead);
        sl::Resource normal(sl::ResourceType::eTex2d, guides.normal_roughness, kRead);
        sl::Resource hit(sl::ResourceType::eTex2d, guides.hit_distance, kRead);
        sl::Resource diffuse_hit(sl::ResourceType::eTex2d, guides.diffuse_hit_distance, kRead);
        sl::Resource specular_motion(sl::ResourceType::eTex2d, guides.specular_motion, kRead);
        // The reactive mask as the bias toward this frame's colour: what moves with no motion to give (rt_reactive.hlsl).
        sl::Resource bias(sl::ResourceType::eTex2d, in.reactive, target);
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
            sl::ResourceTag(&specular_motion, sl::kBufferTypeSpecularMotionVectors, sl::ResourceLifecycle::eValidUntilEvaluate, &render),
            sl::ResourceTag(&bias, sl::kBufferTypeBiasCurrentColorHint, sl::ResourceLifecycle::eValidUntilEvaluate, &render)};
        const std::uint32_t tag_count = in.reactive != nullptr ? 11u : 10u;
        if (g_api.set_tag_for_frame(token, viewport_, tags, tag_count, in.list) != sl::Result::eOk) {
            return failed("ray reconstruction tags");
        }
        const sl::BaseStructure* inputs[] = {&viewport_};
        const sl::Result result = g_api.evaluate_feature(sl::kFeatureDLSS_RR, token, inputs, 1u, in.list);
        if (result != sl::Result::eOk) {
            return failed(result_name(result));
        }
        ++recorded_count_;
        return true;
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
};

}  // namespace

std::unique_ptr<TemporalUpscaler> create_dlss_upscaler(unsigned render_width, unsigned render_height,
                                                       unsigned output_width, unsigned output_height,
                                                       unsigned quality, bool ray_reconstruction, bool wide) {
    if (!streamline::dlss_supported() || render_width == 0u || render_height == 0u ||
        output_width == 0u || output_height == 0u) {
        return nullptr;
    }
    ray_reconstruction = ray_reconstruction && streamline::dlss_rr_supported();
    // A mode evaluates only render widths inside its range (ultra performance accepts one size), and
    // the render scales are whole scene target scales: the requested mode, else the next higher-quality one
    // whose range holds the render width (NGX fails every evaluate outside it).
    unsigned mode = quality == 5u ? 1u : std::min(quality, 4u);  // no ultra quality mode: quality
    if (g_api.dlss_get_optimal_settings != nullptr) {
        for (unsigned candidate = mode + 1u; candidate-- > 0u;) {
            sl::DLSSOptions options{};
            options.mode = dlss_mode(candidate);
            options.outputWidth = output_width;
            options.outputHeight = output_height;
            sl::DLSSOptimalSettings settings{};
            if (g_api.dlss_get_optimal_settings(options, settings) != sl::Result::eOk ||
                render_width < settings.renderWidthMin || render_width > settings.renderWidthMax) {
                continue;
            }
            std::cerr << "[dlss] " << render_width << 'x' << render_height << " -> " << output_width << 'x'
                      << output_height << " mode " << candidate << " of requested " << quality << " (range "
                      << settings.renderWidthMin << 'x' << settings.renderHeightMin << " .. "
                      << settings.renderWidthMax << 'x' << settings.renderHeightMax << ")\n";
            return std::make_unique<DlssUpscaler>(candidate, ray_reconstruction, wide, settings.renderWidthMin);
        }
        std::cerr << "[dlss] " << render_width << 'x' << render_height << " -> " << output_width << 'x'
                  << output_height << ": outside every mode's range\n";
    }
    return std::make_unique<DlssUpscaler>(mode, ray_reconstruction, wide);
}

unsigned dlss_min_render_width(unsigned quality, unsigned output_width, unsigned output_height) noexcept {
    return g_door.ask(0u, [&] {
        if (!streamline::dlss_supported() || g_api.dlss_get_optimal_settings == nullptr || output_width == 0u || output_height == 0u) {
            return 0u;
        }
        sl::DLSSOptions options{};
        options.mode = dlss_mode(quality);
        options.outputWidth = output_width;
        options.outputHeight = output_height;
        sl::DLSSOptimalSettings settings{};
        return g_api.dlss_get_optimal_settings(options, settings) == sl::Result::eOk ? static_cast<unsigned>(settings.renderWidthMin) : 0u;
    });
}

#else  // !GALAXY_WITH_STREAMLINE

namespace streamline {
bool startup(const std::wstring&, bool) noexcept { return false; }
#if !defined(GALAXY_STREAMLINE_VK)
bool frame_generation_supported() noexcept { return false; }
unsigned frame_generation_max() noexcept { return 0u; }
unsigned frame_index() noexcept { return 0u; }
// Without Streamline: AMD's or Intel's low latency where it drives the adapter (vendor_latency.h), else nothing.
void marker(Marker m) noexcept { (void)galaxy::render::vendor_latency::marker(static_cast<unsigned>(m)); }
void reflex_sleep() noexcept { (void)galaxy::render::vendor_latency::sleep(frame_generation_running()); }
bool latency_ready() noexcept { return false; }
#endif
bool tag_frame_generation(const FrameGenerationInputs&) noexcept { return false; }
void tag_hudless(ID3D12GraphicsCommandList*, ID3D12Resource*, unsigned, unsigned, bool) noexcept {}
void tag_backbuffer_region(ID3D12GraphicsCommandList*, unsigned, unsigned, unsigned, unsigned) noexcept {}
#if !defined(GALAXY_STREAMLINE_VK)
void set_frame_generation(unsigned, bool, float) noexcept {}
bool frame_generation_dynamic() noexcept { return false; }
unsigned frames_presented() noexcept { return 1u; }
#endif
bool active() noexcept { return false; }
bool attach_device(ID3D12Device*, const LUID&) noexcept { return false; }
#if !defined(GALAXY_STREAMLINE_VK)
bool dlss_supported() noexcept { return false; }
#endif
#if !defined(GALAXY_STREAMLINE_VK)
bool dlss_rr_supported() noexcept { return false; }  // streamline_vk.cpp's with Vulkan
#endif
ID3D12CommandQueue* native_queue(ID3D12CommandQueue* queue) noexcept { return queue; }
Microsoft::WRL::ComPtr<ID3D12Device> queue_device(ID3D12Device* device) noexcept { return device; }
Microsoft::WRL::ComPtr<IDXGIFactory4> swap_chain_factory(IDXGIFactory4* factory) noexcept { return factory; }
void shutdown() noexcept {}
}  // namespace streamline

std::unique_ptr<TemporalUpscaler> create_dlss_upscaler(unsigned, unsigned, unsigned, unsigned, unsigned, bool, bool) {
    return nullptr;
}

#if !defined(GALAXY_STREAMLINE_VK)
unsigned dlss_min_render_width(unsigned, unsigned, unsigned) noexcept { return 0u; }
#endif

#endif

}  // namespace galaxy::render
