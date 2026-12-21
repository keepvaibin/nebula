// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// vendor_latency.h on Direct3D 12: AMD Anti-Lag 2 through the AMD driver's own extension interface, Intel XeLL through
// libxell.dll. Neither is linked.
//
// Anti-Lag 2: the driver's amdxc64.dll (loaded into every process that makes a Direct3D 12 device on an AMD adapter)
// makes an IAmdExtAntiLagApi for the device (AmdExtD3DCreateInterface); UpdateAntiLagState with a state sets it, with
// none waits for the frame's best start. The interface and its two records are the Anti-Lag 2.0 SDK's (FidelityFX SDK
// 1.1.4 sdk/libs/antilag2/ffx_antilag2_dx12.h, MIT): the driver's ABI, declared here as the SDK declares it.
//
// XeLL: libxell.dll from the XeSS folder (xess_library.h), its signature checked: a context on the device, its sleep mode,
// its sleep and its markers (XeSS SDK 3.0.2 inc/xell/xell.h, xell_d3d12.h; the C ABI declared here).
#include "galaxy/render/vendor_latency.h"

#include "galaxy/render/xess_library.h"
#include "galaxy/windows_api.h"

#include <d3d12.h>
#include <unknwn.h>

#include <cstdint>
#include <iostream>

namespace galaxy::render::vendor_latency {

namespace {

using galaxy::math::LatencyMode;
using galaxy::math::LatencyStage;
using galaxy::math::LatencyVendor;

// ---- AMD Anti-Lag 2.

MIDL_INTERFACE("44085fbe-e839-40c5-bf38-0ebc5ab4d0a6")
IAmdExtAntiLagApi : public IUnknown {
public:
    virtual HRESULT UpdateAntiLagState(VOID* pData) = 0;
};

// Version 1: the mode (1 on, 2 off) and a frame rate cap (0: none).
struct AntiLagData1 {
    unsigned int size;
    unsigned int version;
    unsigned int mode;
    const char* control;
    unsigned int control_length;
    unsigned int max_fps;
};
static_assert(sizeof(AntiLagData1) == 32, "the driver's record");
// Version 2: the frame generation signals (bit 5: the frame's rendering is submitted; bit 2 with bit 3: the frame about to
// be presented is generated or not).
struct AntiLagData2 {
    unsigned int size;
    unsigned int version;
    unsigned int flags;
    unsigned __int64 frame;
    unsigned __int64 reserved[19];
};
static_assert(sizeof(AntiLagData2) == 176, "the driver's record");
constexpr unsigned int kAntiLagFrameType = 1u << 2u, kAntiLagEndOfFrame = 1u << 5u;

struct AntiLag {
    IAmdExtAntiLagApi* api = nullptr;
    bool on = false;
};
AntiLag g_anti_lag;

bool anti_lag_state(IAmdExtAntiLagApi* api, bool on) {
    AntiLagData1 data{sizeof(AntiLagData1), 1u, on ? 1u : 2u, nullptr, 0u, 0u};
    return api->UpdateAntiLagState(&data) == S_OK;
}

bool anti_lag_set_mode(void* self, LatencyMode mode) {
    auto* a = static_cast<AntiLag*>(self);
    const bool on = mode != LatencyMode::Off;  // Boost runs as On: Anti-Lag 2 has none
    if (!anti_lag_state(a->api, on)) {
        std::cerr << "[latency] AMD Anti-Lag 2 refused the mode\n";
        return false;
    }
    a->on = on;
    std::cerr << "[latency] AMD Anti-Lag 2 " << (on ? "on" : "off") << '\n';
    return true;
}

void anti_lag_sleep(void* self, std::uint64_t) {
    (void)static_cast<AntiLag*>(self)->api->UpdateAntiLagState(nullptr);  // waits while on (S_OK or S_FALSE)
}

void anti_lag_mark(void* self, std::uint64_t, LatencyStage stage) {
    auto* a = static_cast<AntiLag*>(self);
    AntiLagData2 data{};
    data.size = sizeof(data);
    data.version = 2u;
    if (stage == LatencyStage::RenderSubmitEnd) {
        data.flags = kAntiLagEndOfFrame;
    } else if (stage == LatencyStage::PresentStart) {
        data.flags = kAntiLagFrameType;  // the game's own frame, never a generated one
    } else {
        return;
    }
    (void)a->api->UpdateAntiLagState(&data);
}

bool attach_anti_lag(ID3D12Device* device) {
    const HMODULE driver = GetModuleHandleW(L"amdxc64.dll");
    if (driver == nullptr) {
        std::cerr << "[latency] AMD Anti-Lag 2: the AMD driver's amdxc64.dll is not loaded\n";
        return false;
    }
    using Create = HRESULT(__cdecl*)(IUnknown* outer, REFIID riid, void** out);
    const auto create = reinterpret_cast<Create>(reinterpret_cast<void*>(GetProcAddress(driver, "AmdExtD3DCreateInterface")));
    IAmdExtAntiLagApi* api = nullptr;
    if (create == nullptr || create(device, __uuidof(IAmdExtAntiLagApi), reinterpret_cast<void**>(&api)) != S_OK || api == nullptr) {
        std::cerr << "[latency] AMD Anti-Lag 2: this driver has none\n";
        return false;
    }
    if (!anti_lag_state(api, false)) {  // off until the pacer sets the player's mode
        api->Release();
        std::cerr << "[latency] AMD Anti-Lag 2: the driver refused it\n";
        return false;
    }
    g_anti_lag = AntiLag{api, false};
    bind(LatencyVendor::AntiLag2, galaxy::math::LatencyBackend{&g_anti_lag, &anti_lag_set_mode, &anti_lag_sleep, &anti_lag_mark});
    std::cerr << "[latency] AMD Anti-Lag 2 ready\n";
    return true;
}

// ---- Intel XeLL.

using XellContext = struct XellContextOpaque*;
using XellResult = int;  // xell_result_t: 0 success
constexpr XellResult kXellSuccess = 0;
#pragma pack(push, 8)
struct XellSleepParams {
    std::uint32_t minimum_interval_us;  // 0: no cap
    std::uint32_t bits;                 // bit 0: low latency; bit 1: boost (not supported by XeLL)
};
#pragma pack(pop)
static_assert(sizeof(XellSleepParams) == 8, "xell_sleep_params_t");
// xell_latency_marker_type_t, in LatencyStage's order (SimulationStart .. PresentEnd, then InputSample).
constexpr int kXellMarker[] = {0, 1, 2, 3, 4, 5, 6};
static_assert(static_cast<unsigned>(LatencyStage::InputSample) == 6u, "the markers' order");

struct Xell {
    XellResult (*create)(ID3D12Device*, XellContext*) = nullptr;
    XellResult (*destroy)(XellContext) = nullptr;
    XellResult (*set_sleep_mode)(XellContext, const XellSleepParams*) = nullptr;
    XellResult (*sleep)(XellContext, std::uint32_t) = nullptr;
    XellResult (*add_marker)(XellContext, std::uint32_t, int) = nullptr;
    XellContext context = nullptr;
};
Xell g_xell;

bool xell_set_mode(void* self, LatencyMode mode) {
    auto* x = static_cast<Xell*>(self);
    const XellSleepParams params{0u, mode != LatencyMode::Off ? 1u : 0u};  // Boost runs as On
    if (x->set_sleep_mode(x->context, &params) != kXellSuccess) {
        std::cerr << "[latency] Intel XeLL refused the mode\n";
        return false;
    }
    std::cerr << "[latency] Intel XeLL " << (mode != LatencyMode::Off ? "on" : "off") << '\n';
    return true;
}

void xell_sleep(void* self, std::uint64_t frame) {
    auto* x = static_cast<Xell*>(self);
    (void)x->sleep(x->context, static_cast<std::uint32_t>(frame));
}

void xell_mark(void* self, std::uint64_t frame, LatencyStage stage) {
    auto* x = static_cast<Xell*>(self);
    (void)x->add_marker(x->context, static_cast<std::uint32_t>(frame), kXellMarker[static_cast<unsigned>(stage)]);
}

template <typename Function>
bool find(HMODULE module, const char* name, Function& out) {
    out = reinterpret_cast<Function>(reinterpret_cast<void*>(GetProcAddress(module, name)));
    return out != nullptr;
}

bool attach_xell(ID3D12Device* device) {
    const HMODULE module = xess_library::xell_module();
    if (module == nullptr) {
        std::cerr << "[latency] Intel XeLL: libxell.dll is not installed (it comes with XeSS)\n";
        return false;
    }
    Xell x;
    if (!find(module, "xellD3D12CreateContext", x.create) || !find(module, "xellDestroyContext", x.destroy) ||
        !find(module, "xellSetSleepMode", x.set_sleep_mode) || !find(module, "xellSleep", x.sleep) ||
        !find(module, "xellAddMarkerData", x.add_marker)) {
        std::cerr << "[latency] Intel XeLL: libxell.dll lacks a function\n";
        return false;
    }
    if (x.create(device, &x.context) != kXellSuccess || x.context == nullptr) {
        std::cerr << "[latency] Intel XeLL: not on this GPU or driver\n";
        return false;
    }
    g_xell = x;
    bind(LatencyVendor::XeLL, galaxy::math::LatencyBackend{&g_xell, &xell_set_mode, &xell_sleep, &xell_mark});
    std::cerr << "[latency] Intel XeLL ready\n";
    return true;
}

}  // namespace

bool attach_d3d12(void* device, std::uint32_t pci_vendor) noexcept {
    detach_d3d12();
    auto* const d3d = static_cast<ID3D12Device*>(device);
    if (d3d == nullptr) return false;
    try {
        switch (galaxy::math::latency_vendor(pci_vendor, false, true, true)) {
        case LatencyVendor::AntiLag2: return attach_anti_lag(d3d);
        case LatencyVendor::XeLL: return attach_xell(d3d);
        case LatencyVendor::Reflex:
        case LatencyVendor::None: break;
        }
    } catch (...) {
        std::cerr << "[latency] the vendor's low latency failed to start\n";
    }
    return false;
}

void detach_d3d12() noexcept {
    unbind();
    if (g_anti_lag.api != nullptr) {
        (void)anti_lag_state(g_anti_lag.api, false);
        g_anti_lag.api->Release();
        g_anti_lag = AntiLag{};
    }
    if (g_xell.context != nullptr) {
        (void)g_xell.destroy(g_xell.context);
        g_xell = Xell{};
    }
}

}  // namespace galaxy::render::vendor_latency
