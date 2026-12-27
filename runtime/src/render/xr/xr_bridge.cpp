// svc.xr's host side (xr_bridge.h): an OpenXR application without a loader library.

#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS  // getenv, strcpy into the fixed names of OpenXR
#endif
#include "galaxy/render/xr_bridge.h"

#include "nebula_game_api.h"

#if (defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))) && !defined(NEBULA_GPU_METAL)
#define NEBULA_XR_BRIDGE 1
#endif

#if defined(NEBULA_XR_BRIDGE)

#include "galaxy/path_text.h"
#include "galaxy/strict_json.h"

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
#else
#include <dlfcn.h>
#endif
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>
#define XR_USE_GRAPHICS_API_VULKAN
#define XR_NO_PROTOTYPES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace galaxy::xr {
    namespace {
        void note(const char* text, long long value = 0) {
            std::fprintf(stderr, "[xr] %s (%lld)\n", text, value);
            std::fflush(stderr);
        }

        // ---- Finding the runtime ----

        std::string environment(const char* name) {
#if defined(_WIN32)
            wchar_t wide[64];
            std::size_t n = 0;
            for (; name[n] != '\0' && n + 1u < 64u; ++n) {
                wide[n] = static_cast<wchar_t>(name[n]);
            }
            wide[n] = L'\0';
            wchar_t value[2048];
            const DWORD length = GetEnvironmentVariableW(wide, value, 2048);
            if (length == 0u || length >= 2048u) {
                return {};
            }
            return galaxy::path_text(std::filesystem::path(std::wstring(value, length)));
#else
            const char* value = std::getenv(name);
            return value != nullptr ? value : "";
#endif
        }

        std::filesystem::path from_utf8(const std::string& text) {
            return std::filesystem::path(std::u8string(text.begin(), text.end()));
        }

        std::filesystem::path program_folder() {
#if defined(_WIN32)
            wchar_t path[2048];
            const DWORD length = GetModuleFileNameW(nullptr, path, 2048);
            return std::filesystem::path(std::wstring(path, length)).parent_path();
#else
            std::error_code error;
            return std::filesystem::read_symlink("/proc/self/exe", error).parent_path();
#endif
        }

        // The runtime's library; empty: none. `manifest` is a registered runtime's manifest.
        std::filesystem::path library_of(const std::filesystem::path& manifest) {
            std::ifstream file(manifest, std::ios::binary);
            if (!file) {
                return {};
            }
            std::string text;
            char buffer[4096];
            while (file.read(buffer, sizeof(buffer)) || file.gcount() > 0) {
                text.append(buffer, static_cast<std::size_t>(file.gcount()));
                if (text.size() > (1u << 20)) {
                    return {};
                }
            }
            if (text.rfind("\xEF\xBB\xBF", 0) == 0) {
                text.erase(0, 3);
            }
            galaxy::json::Value root;
            if (!galaxy::json::parse(text, root)) {
                return {};
            }
            const galaxy::json::Value* runtime = root.find("runtime");
            const galaxy::json::Value* library = runtime != nullptr ? runtime->find("library_path") : nullptr;
            if (library == nullptr || library->type != galaxy::json::Value::String || library->text.empty()) {
                return {};
            }
            std::filesystem::path path = from_utf8(library->text);
            // A bare name is the system's search; anything with a folder in it is the manifest's folder's.
            if (path.is_relative() && path.has_parent_path()) {
                path = manifest.parent_path() / path;
            }
            return path;
        }

        std::filesystem::path active_manifest() {
            const std::string given = environment("XR_RUNTIME_JSON");
            if (!given.empty()) {
                return from_utf8(given);
            }
#if defined(_WIN32)
            wchar_t value[2048];
            DWORD bytes = sizeof(value);
            if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\OpenXR\\1", L"ActiveRuntime", RRF_RT_REG_SZ, nullptr,
                             value, &bytes) != ERROR_SUCCESS) {
                return {};
            }
            return std::filesystem::path(value);
#else
            const std::string config = environment("XDG_CONFIG_HOME");
            const std::string home = environment("HOME");
            std::vector<std::filesystem::path> places;
            if (!config.empty()) {
                places.push_back(from_utf8(config) / "openxr/1/active_runtime.json");
            } else if (!home.empty()) {
                places.push_back(from_utf8(home) / ".config/openxr/1/active_runtime.json");
            }
            places.push_back("/etc/xdg/openxr/1/active_runtime.json");
            std::error_code error;
            for (const auto& place : places) {
                if (std::filesystem::exists(place, error)) {
                    return place;
                }
            }
            return {};
#endif
        }

        std::string test_runtime;  // set once, before anything asks

        std::filesystem::path runtime_library() {
            // A test's own runtime, given in the process (set_test_runtime), never by the player's environment.
            const std::string& test = test_runtime;
            if (test == "harness") {
#if defined(_WIN32)
                return program_folder() / "nebula_test_extension.dll";
#else
                return program_folder() / "libnebula_test_extension.so";
#endif
            }
            if (!test.empty()) {
                return library_of(from_utf8(test));
            }
            // A test run never reaches the player's own runtime.
            if (!environment("LUMA_HARNESS_PLAN").empty()) {
                return {};
            }
            const std::filesystem::path manifest = active_manifest();
            return manifest.empty() ? std::filesystem::path() : library_of(manifest);
        }

        // ---- The runtime's functions ----

#define XR_FUNCTIONS(X)                                                                                              \
    X(DestroyInstance) X(GetInstanceProperties) X(PollEvent) X(GetSystem) X(EnumerateViewConfigurationViews)         \
    X(CreateSession) X(DestroySession) X(BeginSession) X(EndSession) X(CreateReferenceSpace) X(DestroySpace)         \
    X(CreateActionSet) X(DestroyActionSet) X(CreateAction) X(StringToPath) X(SuggestInteractionProfileBindings)      \
    X(AttachSessionActionSets) X(CreateActionSpace) X(SyncActions) X(GetActionStateBoolean) X(GetActionStateFloat)   \
    X(GetActionStateVector2f) X(GetActionStatePose) X(LocateSpace) X(LocateViews) X(ApplyHapticFeedback)             \
    X(EnumerateSwapchainFormats) X(CreateSwapchain) X(DestroySwapchain) X(EnumerateSwapchainImages)                  \
    X(AcquireSwapchainImage) X(WaitSwapchainImage) X(ReleaseSwapchainImage) X(WaitFrame) X(BeginFrame) X(EndFrame)

        struct Functions {
#define XR_MEMBER(name) PFN_xr##name name = nullptr;
            XR_FUNCTIONS(XR_MEMBER)
#undef XR_MEMBER
        };

        enum Action { kGrip, kStick, kTrigger, kSqueeze, kPrimary, kSecondary, kStickClick, kMenu, kHaptic, kActions };

        struct Chain {
            XrSwapchain handle = XR_NULL_HANDLE;
            std::uint32_t width = 0;
            std::uint32_t height = 0;
            std::vector<void*> images;
            bool held = false;  // an image acquired and waited for, not yet released
        };

        struct Haptic {
            std::uint32_t hand;
            float amplitude;
            float seconds;
        };

        constexpr std::uint32_t kKept = 8;

        struct State {
            // Guarded by `lock`: what both threads touch.
            std::mutex lock;
            bool stopping = false;
            bool failed = false;
            NebulaXrSample latest{};
            std::vector<Haptic> haptics;
            // The instance's: made by start (game thread) while no session stands, destroyed by the render thread.
#if defined(_WIN32)
            HMODULE library = nullptr;
#else
            void* library = nullptr;
#endif
            XrInstance instance = XR_NULL_HANDLE;
            XrSystemId system = XR_NULL_SYSTEM_ID;
            PFN_xrGetInstanceProcAddr get = nullptr;
            Functions fn;
            bool has_d3d12 = false;
            bool has_d3d11 = false;
            bool has_vulkan = false;
            // The render thread's.
            XrSession session = XR_NULL_HANDLE;
            XrSessionState session_state = XR_SESSION_STATE_UNKNOWN;
            bool running = false;
            XrSpace local = XR_NULL_HANDLE;
            XrSpace view = XR_NULL_HANDLE;
            XrSpace grip[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
            XrActionSet set = XR_NULL_HANDLE;
            XrAction actions[kActions] = {};
            XrPath hands[2] = {};
            std::int64_t format = 0;
            Chain chains[2];
            bool frame_begun = false;
            bool should_render = false;
            XrTime display_time = 0;
            std::uint32_t serial = 0;
            NebulaXrSample kept[kKept]{};  // by serial % kKept: what each drawn picture was drawn from
            std::uint32_t drawn[2] = {0, 0};  // the serial of the picture in each eye's image this frame
            bool copied[2] = {false, false};
            void (*finish)(void*) = nullptr;  // Graphics::finish of the session's renderer
            void* renderer = nullptr;
        };

        State state;
        std::atomic<bool> live{false};  // an instance stands

        // What the renderer and the host said, whatever runtime stands.
        struct Device {
            std::mutex lock;
            bool made = false;
            Graphics graphics;
            std::vector<std::string> vk_extensions;
            bool expected = false;
            bool asked = false;  // the runtime's Vulkan extensions were read
            std::vector<std::string> wanted_instance;
            std::vector<std::string> wanted_device;
            const char* said = nullptr;  // the notice's row
            std::chrono::steady_clock::time_point said_at{};
        };

        Device held;

        bool failure(const char* what, XrResult result) {
            if (XR_SUCCEEDED(result)) {
                return false;
            }
            note(what, result);
            return true;
        }

        void lose(const char* why, long long value = 0) {
            note(why, value);
            std::lock_guard<std::mutex> guard(state.lock);
            state.failed = true;
        }

        void close_library() {
            if (state.library != nullptr) {
#if defined(_WIN32)
                FreeLibrary(state.library);
#else
                dlclose(state.library);
#endif
                state.library = nullptr;
            }
            state.get = nullptr;
        }

        // Before images of the runtime go: the frames that drew into them are through. Render thread.
        void finish_frames() {
            if (state.finish == nullptr) {
                return;
            }
            try {
                state.finish(state.renderer);
            } catch (const std::exception& error) {
                note(error.what());  // the device is lost: nothing runs on it any more
            }
        }

        // The session and all that hangs on it. Render thread.
        void destroy_session() {
            if (state.session == XR_NULL_HANDLE) {
                return;
            }
            finish_frames();
            for (Chain& chain : state.chains) {
                if (chain.handle != XR_NULL_HANDLE) {
                    state.fn.DestroySwapchain(chain.handle);
                }
                chain = Chain{};
            }
            for (XrSpace* space : {&state.local, &state.view, &state.grip[0], &state.grip[1]}) {
                if (*space != XR_NULL_HANDLE) {
                    state.fn.DestroySpace(*space);
                    *space = XR_NULL_HANDLE;
                }
            }
            state.fn.DestroySession(state.session);
            state.session = XR_NULL_HANDLE;
            state.session_state = XR_SESSION_STATE_UNKNOWN;
            state.running = false;
            state.frame_begun = false;
            state.finish = nullptr;
            state.renderer = nullptr;
        }

        void destroy_instance() {
            destroy_session();
            if (state.set != XR_NULL_HANDLE) {
                state.fn.DestroyActionSet(state.set);
                state.set = XR_NULL_HANDLE;
            }
            if (state.instance != XR_NULL_HANDLE) {
                state.fn.DestroyInstance(state.instance);
                state.instance = XR_NULL_HANDLE;
                note("instance destroyed");
            }
            close_library();
            live.store(false, std::memory_order_release);
        }

        XrPath path(const char* text) {
            XrPath out = XR_NULL_PATH;
            state.fn.StringToPath(state.instance, text, &out);
            return out;
        }

        bool make_actions() {
            XrActionSetCreateInfo set_info{XR_TYPE_ACTION_SET_CREATE_INFO};
            std::strcpy(set_info.actionSetName, "nebula");
            std::strcpy(set_info.localizedActionSetName, "Nebula");
            if (failure("xrCreateActionSet", state.fn.CreateActionSet(state.instance, &set_info, &state.set))) {
                return false;
            }
            state.hands[0] = path("/user/hand/left");
            state.hands[1] = path("/user/hand/right");
            struct Made {
                const char* name;
                XrActionType type;
            };
            const Made made[kActions] = {
                {"grip", XR_ACTION_TYPE_POSE_INPUT},           {"stick", XR_ACTION_TYPE_VECTOR2F_INPUT},
                {"trigger", XR_ACTION_TYPE_FLOAT_INPUT},       {"squeeze", XR_ACTION_TYPE_FLOAT_INPUT},
                {"primary", XR_ACTION_TYPE_BOOLEAN_INPUT},     {"secondary", XR_ACTION_TYPE_BOOLEAN_INPUT},
                {"stick_click", XR_ACTION_TYPE_BOOLEAN_INPUT}, {"menu", XR_ACTION_TYPE_BOOLEAN_INPUT},
                {"haptic", XR_ACTION_TYPE_VIBRATION_OUTPUT},
            };
            for (int i = 0; i < kActions; ++i) {
                XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
                std::strcpy(info.actionName, made[i].name);
                std::strcpy(info.localizedActionName, made[i].name);
                info.actionType = made[i].type;
                info.countSubactionPaths = 2u;
                info.subactionPaths = state.hands;
                if (failure("xrCreateAction", state.fn.CreateAction(state.set, &info, &state.actions[i]))) {
                    return false;
                }
            }
            struct Bound {
                Action action;
                int hand;  // -1: both
                const char* input;
            };
            const auto suggest = [](const char* profile, const std::vector<Bound>& bound) {
                std::vector<XrActionSuggestedBinding> bindings;
                for (const Bound& one : bound) {
                    for (int hand = 0; hand < 2; ++hand) {
                        if (one.hand >= 0 && one.hand != hand) {
                            continue;
                        }
                        const std::string full = std::string(hand == 0 ? "/user/hand/left" : "/user/hand/right") + one.input;
                        bindings.push_back({state.actions[one.action], path(full.c_str())});
                    }
                }
                XrInteractionProfileSuggestedBinding suggested{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
                suggested.interactionProfile = path(profile);
                suggested.countSuggestedBindings = static_cast<std::uint32_t>(bindings.size());
                suggested.suggestedBindings = bindings.data();
                // A profile the runtime does not know is left out; the others still bind.
                (void)failure(profile, state.fn.SuggestInteractionProfileBindings(state.instance, &suggested));
            };
            suggest("/interaction_profiles/khr/simple_controller",
                    {{kGrip, -1, "/input/grip/pose"}, {kPrimary, -1, "/input/select/click"}, {kMenu, -1, "/input/menu/click"},
                     {kHaptic, -1, "/output/haptic"}});
            suggest("/interaction_profiles/oculus/touch_controller",
                    {{kGrip, -1, "/input/grip/pose"}, {kStick, -1, "/input/thumbstick"}, {kTrigger, -1, "/input/trigger/value"},
                     {kSqueeze, -1, "/input/squeeze/value"}, {kStickClick, -1, "/input/thumbstick/click"},
                     {kPrimary, 0, "/input/x/click"}, {kPrimary, 1, "/input/a/click"}, {kSecondary, 0, "/input/y/click"},
                     {kSecondary, 1, "/input/b/click"}, {kMenu, 0, "/input/menu/click"}, {kHaptic, -1, "/output/haptic"}});
            suggest("/interaction_profiles/valve/index_controller",
                    {{kGrip, -1, "/input/grip/pose"}, {kStick, -1, "/input/thumbstick"}, {kTrigger, -1, "/input/trigger/value"},
                     {kSqueeze, -1, "/input/squeeze/value"}, {kStickClick, -1, "/input/thumbstick/click"},
                     {kPrimary, -1, "/input/a/click"}, {kSecondary, -1, "/input/b/click"}, {kHaptic, -1, "/output/haptic"}});
            return true;
        }

        template <typename T>
        bool load(const char* name, T& out) {
            PFN_xrVoidFunction found = nullptr;
            if (XR_FAILED(state.get(state.instance, name, &found)) || found == nullptr) {
                note(name);
                return false;
            }
            out = reinterpret_cast<T>(found);
            return true;
        }

        bool make_instance() {
            const std::filesystem::path library = runtime_library();
            if (library.empty()) {
                return false;
            }
#if defined(_WIN32)
            state.library = LoadLibraryExW(library.c_str(), nullptr, library.is_absolute() ? LOAD_WITH_ALTERED_SEARCH_PATH : 0u);
            const auto negotiate = state.library == nullptr
                ? nullptr
                : reinterpret_cast<PFN_xrNegotiateLoaderRuntimeInterface>(
                      reinterpret_cast<void*>(GetProcAddress(state.library, "xrNegotiateLoaderRuntimeInterface")));
#else
            state.library = dlopen(library.c_str(), RTLD_NOW | RTLD_LOCAL);
            const auto negotiate = state.library == nullptr
                ? nullptr
                : reinterpret_cast<PFN_xrNegotiateLoaderRuntimeInterface>(dlsym(state.library, "xrNegotiateLoaderRuntimeInterface"));
#endif
            if (negotiate == nullptr) {
                note("no runtime library");
                return false;
            }
            XrNegotiateLoaderInfo loader{};
            loader.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
            loader.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
            loader.structSize = sizeof(loader);
            loader.minInterfaceVersion = 1u;
            loader.maxInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
            loader.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
            loader.maxApiVersion = XR_MAKE_VERSION(1, 0x3ff, 0xfff);
            XrNegotiateRuntimeRequest request{};
            request.structType = XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST;
            request.structVersion = XR_RUNTIME_INFO_STRUCT_VERSION;
            request.structSize = sizeof(request);
            if (failure("negotiate", negotiate(&loader, &request)) || request.getInstanceProcAddr == nullptr) {
                return false;
            }
            state.get = request.getInstanceProcAddr;
            PFN_xrEnumerateInstanceExtensionProperties enumerate = nullptr;
            PFN_xrCreateInstance create = nullptr;
            state.instance = XR_NULL_HANDLE;
            if (!load("xrEnumerateInstanceExtensionProperties", enumerate) || !load("xrCreateInstance", create)) {
                return false;
            }
            std::uint32_t count = 0;
            if (failure("extensions", enumerate(nullptr, 0u, &count, nullptr)) || count > 4096u) {
                return false;
            }
            std::vector<XrExtensionProperties> offered(count, {XR_TYPE_EXTENSION_PROPERTIES});
            if (failure("extensions", enumerate(nullptr, count, &count, offered.data()))) {
                return false;
            }
            std::vector<const char*> wanted;
            state.has_d3d12 = state.has_d3d11 = state.has_vulkan = false;
            for (const XrExtensionProperties& one : offered) {
#if defined(_WIN32)
                if (std::strcmp(one.extensionName, XR_KHR_D3D12_ENABLE_EXTENSION_NAME) == 0) {
                    state.has_d3d12 = true;
                    wanted.push_back(XR_KHR_D3D12_ENABLE_EXTENSION_NAME);
                } else if (std::strcmp(one.extensionName, XR_KHR_D3D11_ENABLE_EXTENSION_NAME) == 0) {
                    state.has_d3d11 = true;
                    wanted.push_back(XR_KHR_D3D11_ENABLE_EXTENSION_NAME);
                } else
#endif
                if (std::strcmp(one.extensionName, XR_KHR_VULKAN_ENABLE_EXTENSION_NAME) == 0) {
                    state.has_vulkan = true;
                    wanted.push_back(XR_KHR_VULKAN_ENABLE_EXTENSION_NAME);
                }
            }
            XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
            std::strcpy(info.applicationInfo.applicationName, "Nebula");
            std::strcpy(info.applicationInfo.engineName, "Nebula");
            info.applicationInfo.applicationVersion = 1u;
            info.applicationInfo.engineVersion = 1u;
            info.applicationInfo.apiVersion = XR_API_VERSION_1_0;
            info.enabledExtensionCount = static_cast<std::uint32_t>(wanted.size());
            info.enabledExtensionNames = wanted.data();
            XrInstance instance = XR_NULL_HANDLE;
            if (failure("xrCreateInstance", create(&info, &instance))) {
                return false;
            }
            state.instance = instance;
            bool all = true;
#define XR_LOAD(name) all = load("xr" #name, state.fn.name) && all;
            XR_FUNCTIONS(XR_LOAD)
#undef XR_LOAD
            if (!all) {
                return false;
            }
            XrInstanceProperties properties{XR_TYPE_INSTANCE_PROPERTIES};
            if (XR_SUCCEEDED(state.fn.GetInstanceProperties(state.instance, &properties))) {
                std::fprintf(stderr, "[xr] runtime: %s\n", properties.runtimeName);
            }
            XrSystemGetInfo system{XR_TYPE_SYSTEM_GET_INFO};
            system.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
            if (failure("xrGetSystem (no headset?)", state.fn.GetSystem(state.instance, &system, &state.system))) {
                return false;
            }
            return make_actions();
        }

        // ---- What the runtime asks of the device ----

        template <typename T>
        bool extension(const char* name, T& out) {
            return load(name, out);
        }

        // A runtime's list of extensions, given as one string with spaces between the names.
        bool names_of(const char* function, std::vector<std::string>& out) {
            PFN_xrGetVulkanInstanceExtensionsKHR get_names = nullptr;  // both functions have this shape
            std::uint32_t count = 0;
            if (!extension(function, get_names) || failure(function, get_names(state.instance, state.system, 0u, &count, nullptr)) ||
                count > (1u << 16)) {
                return false;
            }
            std::string text(count, '\0');
            if (count != 0u && failure(function, get_names(state.instance, state.system, count, &count, text.data()))) {
                return false;
            }
            out.clear();
            std::size_t at = 0;
            text.resize(std::strlen(text.c_str()));
            while (at < text.size()) {
                const std::size_t end = std::min(text.find(' ', at), text.size());
                if (end != at) {
                    out.push_back(text.substr(at, end - at));
                }
                at = end + 1u;
            }
            return true;
        }

        // Null: the device serves this runtime; else the notice's row, the log saying what in plain words.
        const char* unfit(const Graphics& graphics, const std::vector<std::string>& enabled) {
#if defined(_WIN32)
            if (graphics.api == Api::D3D12 || graphics.api == Api::D3D11) {
                const bool twelve = graphics.api == Api::D3D12;
                LUID wanted{};
                D3D_FEATURE_LEVEL least = D3D_FEATURE_LEVEL_11_0;
                LUID luid{};
                D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
                if (twelve) {
                    PFN_xrGetD3D12GraphicsRequirementsKHR requirements = nullptr;
                    XrGraphicsRequirementsD3D12KHR needs{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR};
                    if (!state.has_d3d12 || !extension("xrGetD3D12GraphicsRequirementsKHR", requirements) ||
                        failure("requirements", requirements(state.instance, state.system, &needs))) {
                        std::fprintf(stderr, "[xr] the headset's runtime does not take Direct3D 12\n");
                        return "Xr.NoFeature";
                    }
                    wanted = needs.adapterLuid;
                    least = needs.minFeatureLevel;
                    auto* one = static_cast<ID3D12Device*>(graphics.device);
                    luid = one->GetAdapterLuid();
                    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_11_1,
                                                        D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_12_1};
                    D3D12_FEATURE_DATA_FEATURE_LEVELS query{4u, levels, D3D_FEATURE_LEVEL_11_0};
                    if (SUCCEEDED(one->CheckFeatureSupport(D3D12_FEATURE_FEATURE_LEVELS, &query, sizeof(query)))) {
                        level = query.MaxSupportedFeatureLevel;
                    }
                } else {
                    PFN_xrGetD3D11GraphicsRequirementsKHR requirements = nullptr;
                    XrGraphicsRequirementsD3D11KHR needs{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
                    if (!state.has_d3d11 || !extension("xrGetD3D11GraphicsRequirementsKHR", requirements) ||
                        failure("requirements", requirements(state.instance, state.system, &needs))) {
                        std::fprintf(stderr, "[xr] the headset's runtime does not take Direct3D 11\n");
                        return "Xr.NoFeature";
                    }
                    wanted = needs.adapterLuid;
                    least = needs.minFeatureLevel;
                    auto* one = static_cast<ID3D11Device*>(graphics.device);
                    level = one->GetFeatureLevel();
                    IDXGIDevice* dxgi = nullptr;
                    IDXGIAdapter* adapter = nullptr;
                    DXGI_ADAPTER_DESC card{};
                    if (SUCCEEDED(one->QueryInterface(IID_PPV_ARGS(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&adapter))) {
                        (void)adapter->GetDesc(&card);
                    }
                    if (adapter != nullptr) adapter->Release();
                    if (dxgi != nullptr) dxgi->Release();
                    luid = card.AdapterLuid;
                }
                const LUID none{};
                if (std::memcmp(&wanted, &none, sizeof(LUID)) != 0 && std::memcmp(&wanted, &luid, sizeof(LUID)) != 0) {
                    std::fprintf(stderr, "[xr] the headset is on another graphics card than Nebula draws with\n");
                    return "Xr.OtherCard";
                }
                if (level < least) {
                    std::fprintf(stderr, "[xr] the headset's runtime needs Direct3D feature level %x, this card has %x\n",
                                 static_cast<unsigned>(least), static_cast<unsigned>(level));
                    return "Xr.NoFeature";
                }
                return nullptr;
            }
#endif
            if (graphics.api != Api::Vulkan) {
                return "Xr.NoFeature";
            }
            PFN_xrGetVulkanGraphicsRequirementsKHR requirements = nullptr;
            PFN_xrGetVulkanGraphicsDeviceKHR device_of = nullptr;
            XrGraphicsRequirementsVulkanKHR needs{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR};
            std::vector<std::string> instance_names;
            std::vector<std::string> device_names;
            if (!state.has_vulkan || !extension("xrGetVulkanGraphicsRequirementsKHR", requirements) ||
                !extension("xrGetVulkanGraphicsDeviceKHR", device_of) ||
                failure("requirements", requirements(state.instance, state.system, &needs)) ||
                !names_of("xrGetVulkanInstanceExtensionsKHR", instance_names) ||
                !names_of("xrGetVulkanDeviceExtensionsKHR", device_names)) {
                std::fprintf(stderr, "[xr] the headset's runtime does not take Vulkan\n");
                return "Xr.NoFeature";
            }
            VkPhysicalDevice wanted = VK_NULL_HANDLE;
            if (failure("device", device_of(state.instance, state.system, static_cast<VkInstance>(graphics.vk_instance), &wanted)) ||
                wanted != static_cast<VkPhysicalDevice>(graphics.vk_physical_device)) {
                std::fprintf(stderr, "[xr] the headset is on another graphics card than Nebula draws with\n");
                return "Xr.OtherCard";
            }
            instance_names.insert(instance_names.end(), device_names.begin(), device_names.end());
            for (const std::string& name : instance_names) {
                if (std::find(enabled.begin(), enabled.end(), name) == enabled.end()) {
                    bool expected = false;
                    {
                        std::lock_guard<std::mutex> guard(held.lock);
                        expected = held.asked;
                    }
                    std::fprintf(stderr, "[xr] the headset's runtime wants the Vulkan extension %s, which %s\n",
                                 name.c_str(),
                                 expected ? "this graphics device does not have" : "a restart with the mod on would ask for");
                    return expected ? "Xr.NoFeature" : "Xr.Restart";
                }
            }
            return nullptr;
        }

        // ---- The session (render thread) ----

        bool binding_and_session(const Graphics& graphics) {
            XrSessionCreateInfo info{XR_TYPE_SESSION_CREATE_INFO};
            info.systemId = state.system;
#if defined(_WIN32)
            XrGraphicsBindingD3D12KHR d3d12{XR_TYPE_GRAPHICS_BINDING_D3D12_KHR};
            XrGraphicsBindingD3D11KHR d3d11{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
#endif
            XrGraphicsBindingVulkanKHR vulkan{XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR};
            switch (graphics.api) {
#if defined(_WIN32)
            case Api::D3D12: {
                PFN_xrGetD3D12GraphicsRequirementsKHR requirements = nullptr;
                XrGraphicsRequirementsD3D12KHR needs{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR};
                if (!state.has_d3d12 || !extension("xrGetD3D12GraphicsRequirementsKHR", requirements) ||
                    failure("requirements", requirements(state.instance, state.system, &needs))) {
                    return false;
                }
                auto* device = static_cast<ID3D12Device*>(graphics.device);
                const LUID luid = device->GetAdapterLuid();
                if (std::memcmp(&luid, &needs.adapterLuid, sizeof(LUID)) != 0) {
                    note("the headset is on another graphics card");
                    return false;
                }
                d3d12.device = device;
                d3d12.queue = static_cast<ID3D12CommandQueue*>(graphics.queue);
                info.next = &d3d12;
                break;
            }
            case Api::D3D11: {
                PFN_xrGetD3D11GraphicsRequirementsKHR requirements = nullptr;
                XrGraphicsRequirementsD3D11KHR needs{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
                if (!state.has_d3d11 || !extension("xrGetD3D11GraphicsRequirementsKHR", requirements) ||
                    failure("requirements", requirements(state.instance, state.system, &needs))) {
                    return false;
                }
                d3d11.device = static_cast<ID3D11Device*>(graphics.device);
                IDXGIDevice* dxgi = nullptr;
                IDXGIAdapter* adapter = nullptr;
                DXGI_ADAPTER_DESC card{};
                if (SUCCEEDED(d3d11.device->QueryInterface(IID_PPV_ARGS(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&adapter))) {
                    (void)adapter->GetDesc(&card);
                }
                if (adapter != nullptr) adapter->Release();
                if (dxgi != nullptr) dxgi->Release();
                const LUID none{};
                if (std::memcmp(&needs.adapterLuid, &none, sizeof(LUID)) != 0 &&
                    std::memcmp(&needs.adapterLuid, &card.AdapterLuid, sizeof(LUID)) != 0) {
                    note("the headset is on another graphics card");
                    return false;
                }
                info.next = &d3d11;
                break;
            }
#endif
            case Api::Vulkan: {
                PFN_xrGetVulkanGraphicsRequirementsKHR requirements = nullptr;
                PFN_xrGetVulkanGraphicsDeviceKHR device_of = nullptr;
                XrGraphicsRequirementsVulkanKHR needs{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR};
                if (!state.has_vulkan || !extension("xrGetVulkanGraphicsRequirementsKHR", requirements) ||
                    !extension("xrGetVulkanGraphicsDeviceKHR", device_of) ||
                    failure("requirements", requirements(state.instance, state.system, &needs))) {
                    return false;
                }
                VkPhysicalDevice wanted = VK_NULL_HANDLE;
                if (failure("device", device_of(state.instance, state.system, static_cast<VkInstance>(graphics.vk_instance), &wanted)) ||
                    wanted != static_cast<VkPhysicalDevice>(graphics.vk_physical_device)) {
                    note("the headset is on another graphics card");
                    return false;
                }
                vulkan.instance = static_cast<VkInstance>(graphics.vk_instance);
                vulkan.physicalDevice = static_cast<VkPhysicalDevice>(graphics.vk_physical_device);
                vulkan.device = static_cast<VkDevice>(graphics.vk_device);
                vulkan.queueFamilyIndex = graphics.vk_queue_family;
                vulkan.queueIndex = graphics.vk_queue_index;
                info.next = &vulkan;
                break;
            }
            default:
                return false;
            }
            return !failure("xrCreateSession", state.fn.CreateSession(state.instance, &info, &state.session));
        }

        bool make_session(const Graphics& graphics) {
            if (!binding_and_session(graphics)) {
                return false;
            }
            state.finish = graphics.finish;
            state.renderer = graphics.renderer;
            XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
            attach.countActionSets = 1u;
            attach.actionSets = &state.set;
            if (failure("xrAttachSessionActionSets", state.fn.AttachSessionActionSets(state.session, &attach))) {
                return false;
            }
            XrReferenceSpaceCreateInfo space{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
            space.poseInReferenceSpace.orientation.w = 1.0f;
            space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
            if (failure("local space", state.fn.CreateReferenceSpace(state.session, &space, &state.local))) {
                return false;
            }
            space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
            if (failure("view space", state.fn.CreateReferenceSpace(state.session, &space, &state.view))) {
                return false;
            }
            for (int hand = 0; hand < 2; ++hand) {
                XrActionSpaceCreateInfo grip{XR_TYPE_ACTION_SPACE_CREATE_INFO};
                grip.action = state.actions[kGrip];
                grip.subactionPath = state.hands[hand];
                grip.poseInActionSpace.orientation.w = 1.0f;
                if (failure("hand space", state.fn.CreateActionSpace(state.session, &grip, &state.grip[hand]))) {
                    return false;
                }
            }
            std::uint32_t count = 0;
            if (failure("formats", state.fn.EnumerateSwapchainFormats(state.session, 0u, &count, nullptr)) || count > 256u) {
                return false;
            }
            std::vector<std::int64_t> formats(count);
            if (failure("formats", state.fn.EnumerateSwapchainFormats(state.session, count, &count, formats.data()))) {
                return false;
            }
            // The eye pictures are RGBA8 with sRGB-encoded colour: an sRGB image reads them so.
            std::int64_t first = 0;
            std::int64_t second = 0;
            if (graphics.api == Api::Vulkan) {
                first = VK_FORMAT_R8G8B8A8_SRGB;
                second = VK_FORMAT_R8G8B8A8_UNORM;
            } else {
#if defined(_WIN32)
                first = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
                second = DXGI_FORMAT_R8G8B8A8_UNORM;
#endif
            }
            state.format = 0;
            for (const std::int64_t format : formats) {
                if (format == first) {
                    state.format = first;
                    break;
                }
                if (format == second) {
                    state.format = second;
                }
            }
            if (state.format == 0) {
                note("the runtime takes no RGBA8 picture");
                return false;
            }
            return true;
        }

        bool make_chain(const Graphics& graphics, Chain& chain, std::uint32_t width, std::uint32_t height) {
            if (chain.handle != XR_NULL_HANDLE) {
                finish_frames();
                state.fn.DestroySwapchain(chain.handle);
                chain = Chain{};
            }
            XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
            info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
            info.format = state.format;
            info.sampleCount = 1u;
            info.width = width;
            info.height = height;
            info.faceCount = 1u;
            info.arraySize = 1u;
            info.mipCount = 1u;
            if (failure("xrCreateSwapchain", state.fn.CreateSwapchain(state.session, &info, &chain.handle))) {
                return false;
            }
            std::uint32_t count = 0;
            if (failure("images", state.fn.EnumerateSwapchainImages(chain.handle, 0u, &count, nullptr)) || count == 0u ||
                count > 16u) {
                return false;
            }
            chain.images.assign(count, nullptr);
            XrResult result = XR_ERROR_GRAPHICS_DEVICE_INVALID;
            if (graphics.api == Api::Vulkan) {
                std::vector<XrSwapchainImageVulkanKHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR});
                result = state.fn.EnumerateSwapchainImages(chain.handle, count, &count,
                                                           reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
                for (std::uint32_t i = 0; i < count && XR_SUCCEEDED(result); ++i) {
                    chain.images[i] = (void*)images[i].image;
                }
            }
#if defined(_WIN32)
            else if (graphics.api == Api::D3D12) {
                std::vector<XrSwapchainImageD3D12KHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR});
                result = state.fn.EnumerateSwapchainImages(chain.handle, count, &count,
                                                           reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
                for (std::uint32_t i = 0; i < count && XR_SUCCEEDED(result); ++i) {
                    chain.images[i] = images[i].texture;
                }
            } else {
                std::vector<XrSwapchainImageD3D11KHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
                result = state.fn.EnumerateSwapchainImages(chain.handle, count, &count,
                                                           reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
                for (std::uint32_t i = 0; i < count && XR_SUCCEEDED(result); ++i) {
                    chain.images[i] = images[i].texture;
                }
            }
#endif
            if (failure("images", result)) {
                return false;
            }
            chain.width = width;
            chain.height = height;
            return true;
        }

        void events() {
            for (int i = 0; i < 64 && state.instance != XR_NULL_HANDLE; ++i) {
                XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
                const XrResult result = state.fn.PollEvent(state.instance, &event);
                if (result != XR_SUCCESS) {
                    if (XR_FAILED(result)) {
                        lose("xrPollEvent", result);
                    }
                    return;
                }
                if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
                    lose("the runtime is going away");
                } else if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                    const auto& change = reinterpret_cast<const XrEventDataSessionStateChanged&>(event);
                    if (change.session != state.session) {
                        continue;
                    }
                    state.session_state = change.state;
                    note("session state", change.state);
                    if (change.state == XR_SESSION_STATE_READY) {
                        XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};
                        begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                        state.running = !failure("xrBeginSession", state.fn.BeginSession(state.session, &begin));
                    } else if (change.state == XR_SESSION_STATE_STOPPING) {
                        state.fn.EndSession(state.session);
                        state.running = false;
                        state.frame_begun = false;
                    } else if (change.state == XR_SESSION_STATE_EXITING || change.state == XR_SESSION_STATE_LOSS_PENDING) {
                        state.running = false;
                        lose("the runtime ended the session", change.state);
                    }
                }
            }
        }

        void put(float* position, float* orientation, const XrPosef& pose) {
            position[0] = pose.position.x;
            position[1] = pose.position.y;
            position[2] = pose.position.z;
            orientation[0] = pose.orientation.x;
            orientation[1] = pose.orientation.y;
            orientation[2] = pose.orientation.z;
            orientation[3] = pose.orientation.w;
        }

        bool boolean(Action action, int hand) {
            XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO};
            get.action = state.actions[action];
            get.subactionPath = state.hands[hand];
            XrActionStateBoolean value{XR_TYPE_ACTION_STATE_BOOLEAN};
            return XR_SUCCEEDED(state.fn.GetActionStateBoolean(state.session, &get, &value)) && value.isActive &&
                value.currentState;
        }

        float number(Action action, int hand) {
            XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO};
            get.action = state.actions[action];
            get.subactionPath = state.hands[hand];
            XrActionStateFloat value{XR_TYPE_ACTION_STATE_FLOAT};
            return XR_SUCCEEDED(state.fn.GetActionStateFloat(state.session, &get, &value)) && value.isActive
                ? value.currentState
                : 0.0f;
        }

        // The head, eyes and hands for the time the next pictures are shown, as the newest sample.
        void locate(XrTime time) {
            NebulaXrSample sample{};
            XrViewLocateInfo where{XR_TYPE_VIEW_LOCATE_INFO};
            where.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            where.displayTime = time;
            where.space = state.local;
            XrViewState found{XR_TYPE_VIEW_STATE};
            XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
            std::uint32_t count = 0;
            if (XR_FAILED(state.fn.LocateViews(state.session, &where, &found, 2u, &count, views)) || count != 2u ||
                (found.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) == 0u) {
                return;
            }
            XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
            if (XR_FAILED(state.fn.LocateSpace(state.view, state.local, time, &head)) ||
                (head.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) == 0u) {
                return;
            }
            put(sample.head_position, sample.head_orientation, head.pose);
            for (int eye = 0; eye < 2; ++eye) {
                put(sample.eyes[eye].position, sample.eyes[eye].orientation, views[eye].pose);
                sample.eyes[eye].fov[0] = -views[eye].fov.angleLeft;
                sample.eyes[eye].fov[1] = views[eye].fov.angleRight;
                sample.eyes[eye].fov[2] = views[eye].fov.angleUp;
                sample.eyes[eye].fov[3] = -views[eye].fov.angleDown;
            }
            XrActiveActionSet active{state.set, XR_NULL_PATH};
            XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
            sync.countActiveActionSets = 1u;
            sync.activeActionSets = &active;
            // XR_SESSION_NOT_FOCUSED leaves every action inactive: hands at rest.
            (void)state.fn.SyncActions(state.session, &sync);
            for (int hand = 0; hand < 2; ++hand) {
                NebulaXrHand& out = sample.hands[hand];
                XrSpaceLocation at{XR_TYPE_SPACE_LOCATION};
                XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO};
                get.action = state.actions[kGrip];
                get.subactionPath = state.hands[hand];
                XrActionStatePose posed{XR_TYPE_ACTION_STATE_POSE};
                if (XR_FAILED(state.fn.GetActionStatePose(state.session, &get, &posed)) || !posed.isActive ||
                    XR_FAILED(state.fn.LocateSpace(state.grip[hand], state.local, time, &at)) ||
                    (at.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) == 0u) {
                    continue;
                }
                out.tracked = 1u;
                put(out.position, out.orientation, at.pose);
                XrActionStateGetInfo stick{XR_TYPE_ACTION_STATE_GET_INFO};
                stick.action = state.actions[kStick];
                stick.subactionPath = state.hands[hand];
                XrActionStateVector2f value{XR_TYPE_ACTION_STATE_VECTOR2F};
                if (XR_SUCCEEDED(state.fn.GetActionStateVector2f(state.session, &stick, &value)) && value.isActive) {
                    out.stick[0] = value.currentState.x;
                    out.stick[1] = value.currentState.y;
                }
                out.trigger = number(kTrigger, hand);
                out.grip = number(kSqueeze, hand);
                out.buttons = (boolean(kPrimary, hand) ? 1u : 0u) | (boolean(kSecondary, hand) ? 2u : 0u) |
                    (boolean(kStickClick, hand) ? 4u : 0u) | (boolean(kMenu, hand) ? 8u : 0u);
            }
            sample.ready = 1u;
            sample.serial = ++state.serial;
            state.kept[sample.serial % kKept] = sample;
            std::lock_guard<std::mutex> guard(state.lock);
            state.latest = sample;
        }

        void begin_frame() {
            XrFrameWaitInfo wait{XR_TYPE_FRAME_WAIT_INFO};
            XrFrameState frame{XR_TYPE_FRAME_STATE};
            if (failure("xrWaitFrame", state.fn.WaitFrame(state.session, &wait, &frame))) {
                lose("xrWaitFrame");
                return;
            }
            XrFrameBeginInfo begin{XR_TYPE_FRAME_BEGIN_INFO};
            if (failure("xrBeginFrame", state.fn.BeginFrame(state.session, &begin))) {
                lose("xrBeginFrame");
                return;
            }
            state.frame_begun = true;
            state.should_render = frame.shouldRender == XR_TRUE;
            state.display_time = frame.predictedDisplayTime;
            state.copied[0] = state.copied[1] = false;
            // The next game frame's pictures are shown a period later.
            locate(frame.predictedDisplayTime + frame.predictedDisplayPeriod);
        }

        void end_frame() {
            if (!state.frame_begun) {
                return;
            }
            for (Chain& chain : state.chains) {
                if (chain.held) {
                    XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                    (void)failure("release", state.fn.ReleaseSwapchainImage(chain.handle, &release));
                    chain.held = false;
                }
            }
            XrCompositionLayerProjectionView views[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
                                                         {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
            bool both = state.copied[0] && state.copied[1];
            for (int eye = 0; eye < 2 && both; ++eye) {
                const NebulaXrSample& from = state.kept[state.drawn[eye] % kKept];
                if (from.serial != state.drawn[eye] || from.ready == 0u) {
                    both = false;
                    break;
                }
                const NebulaXrEye& one = from.eyes[eye];
                views[eye].pose.position = {one.position[0], one.position[1], one.position[2]};
                views[eye].pose.orientation = {one.orientation[0], one.orientation[1], one.orientation[2], one.orientation[3]};
                views[eye].fov = {-one.fov[0], one.fov[1], one.fov[2], -one.fov[3]};
                views[eye].subImage.swapchain = state.chains[eye].handle;
                views[eye].subImage.imageRect.extent = {static_cast<std::int32_t>(state.chains[eye].width),
                                                        static_cast<std::int32_t>(state.chains[eye].height)};
            }
            XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
            layer.space = state.local;
            layer.viewCount = 2u;
            layer.views = views;
            const XrCompositionLayerBaseHeader* layers[1] = {reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer)};
            XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
            end.displayTime = state.display_time;
            end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            end.layerCount = both && state.should_render ? 1u : 0u;
            end.layers = end.layerCount != 0u ? layers : nullptr;
            state.frame_begun = false;
            if (failure("xrEndFrame", state.fn.EndFrame(state.session, &end))) {
                lose("xrEndFrame");
            }
        }

        void pulses() {
            std::vector<Haptic> wanted;
            {
                std::lock_guard<std::mutex> guard(state.lock);
                wanted.swap(state.haptics);
            }
            for (const Haptic& one : wanted) {
                XrHapticActionInfo info{XR_TYPE_HAPTIC_ACTION_INFO};
                info.action = state.actions[kHaptic];
                info.subactionPath = state.hands[one.hand & 1u];
                XrHapticVibration vibration{XR_TYPE_HAPTIC_VIBRATION};
                vibration.amplitude = one.amplitude;
                vibration.duration = static_cast<XrDuration>(one.seconds * 1.0e9);
                vibration.frequency = XR_FREQUENCY_UNSPECIFIED;
                (void)failure("haptic", state.fn.ApplyHapticFeedback(state.session, &info,
                                                                     reinterpret_cast<const XrHapticBaseHeader*>(&vibration)));
            }
        }
    }  // namespace

    void set_test_runtime(const std::string& manifest) {
        test_runtime = manifest;
    }

    void expect() {
        std::lock_guard<std::mutex> guard(held.lock);
        held.expected = true;
    }

    bool vulkan_extensions(std::vector<std::string>& instance, std::vector<std::string>& wanted) {
        {
            std::lock_guard<std::mutex> guard(held.lock);
            if (!held.expected || live.load(std::memory_order_acquire)) {
                return false;
            }
            if (held.asked) {
                instance = held.wanted_instance;
                wanted = held.wanted_device;
                return true;
            }
        }
        // Before any device and any session: the runtime is loaded, asked and let go.
        const bool read = make_instance() && state.has_vulkan &&
                          names_of("xrGetVulkanInstanceExtensionsKHR", instance) &&
                          names_of("xrGetVulkanDeviceExtensionsKHR", wanted);
        destroy_instance();
        if (read) {
            std::lock_guard<std::mutex> guard(held.lock);
            held.asked = true;
            held.wanted_instance = instance;
            held.wanted_device = wanted;
        }
        return read;
    }

    void set_device(const Graphics& graphics, std::vector<std::string> vk_extensions) {
        std::lock_guard<std::mutex> guard(held.lock);
        held.made = true;
        held.graphics = graphics;
        held.vk_extensions = std::move(vk_extensions);
    }

    std::string notice() {
        std::lock_guard<std::mutex> guard(held.lock);
        if (held.said == nullptr || std::chrono::steady_clock::now() - held.said_at > std::chrono::seconds(8)) {
            return {};
        }
        return held.said;
    }

    bool present() {
        if (live.load(std::memory_order_acquire)) {
            return true;
        }
        const std::filesystem::path library = runtime_library();
        std::error_code error;
        return !library.empty() && (!library.has_parent_path() || std::filesystem::exists(library, error));
    }

    std::int32_t start() {
        {
            std::lock_guard<std::mutex> guard(state.lock);
            if (live.load(std::memory_order_acquire)) {
                if (state.failed) {
                    return -1;  // the render thread has yet to take the failed one down
                }
                state.stopping = false;
                return 0;
            }
            state.stopping = false;
            state.failed = false;
            state.latest = NebulaXrSample{};
            state.haptics.clear();
        }
        if (!make_instance()) {
            destroy_instance();
            return -1;
        }
        Graphics graphics;
        std::vector<std::string> enabled;
        bool made = false;
        {
            std::lock_guard<std::mutex> guard(held.lock);
            made = held.made;
            graphics = held.graphics;
            enabled = held.vk_extensions;
        }
        const char* const fault = made ? unfit(graphics, enabled) : "Xr.NoFeature";
        if (fault != nullptr) {
            {
                std::lock_guard<std::mutex> guard(held.lock);
                held.said = fault;
                held.said_at = std::chrono::steady_clock::now();
            }
            destroy_instance();
            return -1;
        }
        live.store(true, std::memory_order_release);
        return 0;
    }

    void stop() {
        std::lock_guard<std::mutex> guard(state.lock);
        state.stopping = true;
    }

    bool sample(NebulaXrSample& out) {
        std::lock_guard<std::mutex> guard(state.lock);
        out = state.latest;
        return live.load(std::memory_order_acquire) && !state.failed;
    }

    void haptic(std::uint32_t hand, float amplitude, float seconds) {
        std::lock_guard<std::mutex> guard(state.lock);
        if (state.haptics.size() < 16u) {
            state.haptics.push_back({hand, amplitude, seconds});
        }
    }

    void* eye_image(const Graphics& graphics, std::uint32_t eye, std::uint32_t serial, std::uint32_t width,
                    std::uint32_t height) {
        if (!live.load(std::memory_order_acquire) || eye > 1u || width == 0u || height == 0u) {
            return nullptr;
        }
        {
            std::lock_guard<std::mutex> guard(state.lock);
            if (state.stopping || state.failed) {
                return nullptr;
            }
        }
        if (state.session == XR_NULL_HANDLE && !make_session(graphics)) {
            destroy_session();
            lose("no session");
            return nullptr;
        }
        events();
        if (!state.running) {
            return nullptr;
        }
        if (eye == 0u) {
            end_frame();  // a frame left open by a picture without its second eye
            begin_frame();
            pulses();
        }
        if (!state.frame_begun || !state.should_render) {
            return nullptr;
        }
        Chain& chain = state.chains[eye];
        if ((chain.handle == XR_NULL_HANDLE || chain.width != width || chain.height != height) &&
            !make_chain(graphics, chain, width, height)) {
            lose("no swapchain");
            return nullptr;
        }
        std::uint32_t index = 0;
        XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        if (chain.held || failure("acquire", state.fn.AcquireSwapchainImage(chain.handle, &acquire, &index)) ||
            index >= chain.images.size()) {
            return nullptr;
        }
        XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wait.timeout = 1000000000;  // a second: a runtime that never frees an image must not stop the renderer
        const XrResult waited = state.fn.WaitSwapchainImage(chain.handle, &wait);
        if (waited != XR_SUCCESS) {
            lose("xrWaitSwapchainImage", waited);
            return nullptr;
        }
        chain.held = true;
        state.drawn[eye] = serial;
        state.copied[eye] = serial != 0u;
        return chain.images[index];
    }

    void frame_done() {
        if (!live.load(std::memory_order_acquire)) {
            return;
        }
        end_frame();
        events();
        bool stopping = false;
        {
            std::lock_guard<std::mutex> guard(state.lock);
            stopping = state.stopping;
        }
        if (stopping) {
            destroy_instance();
        }
    }

    void release_graphics() {
        {
            std::lock_guard<std::mutex> guard(held.lock);
            held.made = false;
        }
        if (live.load(std::memory_order_acquire)) {
            destroy_session();
            lose("the renderer's device goes");
        }
    }
}  // namespace galaxy::xr

#else  // no OpenXR here

namespace galaxy::xr {
    void set_test_runtime(const std::string&) {}
    void expect() {}
    bool vulkan_extensions(std::vector<std::string>&, std::vector<std::string>&) { return false; }
    void set_device(const Graphics&, std::vector<std::string>) {}
    std::string notice() { return {}; }
    bool present() { return false; }
    std::int32_t start() { return -1; }
    void stop() {}
    bool sample(NebulaXrSample& out) {
        out = NebulaXrSample{};
        return false;
    }
    void haptic(std::uint32_t, float, float) {}
    void* eye_image(const Graphics&, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) { return nullptr; }
    void frame_done() {}
    void release_graphics() {}
}  // namespace galaxy::xr

#endif
