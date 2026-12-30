// RendererD3D12: device and swap chain, scene targets and copies, presentation.
#include "galaxy/render/xr_bridge.h"
#include "galaxy/render/screenshot.h"
#include "galaxy/render/gpu_wait.h"
#include "galaxy/render/dynamic_resolution_live.h"
#include "galaxy/render/gpu_drains.h"
#include "galaxy/render/display_wait.h"
#include "galaxy/render/present_clock.h"
#include "galaxy/windows_later.h"
#include "galaxy/render/utility_shaders.h"
#include "dxgi_pacing.h"
#include "galaxy/host_extension.h"
#include "galaxy/benchmark.h"
#include "galaxy/crash_report.h"
#include "galaxy/launch_args.h"
#include "galaxy/render/renderer_d3d12.h"
#include "render/core/utility_pipeline_d3d12.h"
#include "galaxy/render/program_table.h"
#include <nebula_frame_list.h>
#include "galaxy/render/host_window_win32.h"
#include "galaxy/crash_notes.h"
#include "galaxy/render/display_modes.h"
#include "galaxy/render/display_rate.h"

#include "galaxy/content_viewport.h"
#include "galaxy/platform_time.h"
#include "galaxy/display_aspect.h"
#include "galaxy/render_api.h"
#include "galaxy/render/galaxy_select.h"
#include "galaxy/render/game_bloom_shape.h"
#include "barriers_d3d12.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/renderer_choice.h"
#include "galaxy/render/device_memory.h"
#if defined(NEBULA_RT_HOST)
#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/rt/rt_shaders.h"
#endif
#include "galaxy/render/streamline_bridge.h"
#include "streamline_plugins.h"
#include "galaxy/render/xess_library.h"
#include "galaxy/render/vendor_latency.h"
#include "galaxy/input/input_sample_hook.h"
#include "galaxy/render/release_worker.h"
#include "galaxy/render/texture_store.h"
#include "galaxy/runtime_settings.h"
#include "galaxy/scope_exit.h"
#include "galaxy/game_paths.h"
#include "galaxy/frame_timeline.h"
#include "galaxy/windows_power.h"
#include "galaxy/render/idle_clock.h"
#include "galaxy/render/resolution_fit.h"
#include "render/core/present_gate.h"
#include "render/core/sampler_renewal.h"

#pragma warning(push, 0)
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <dwmapi.h>
#include <immintrin.h>
#pragma warning(pop)

#include <algorithm>
#include <cwchar>
#include <atomic>
#include <bit>
#include <chrono>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <functional>
#include <future>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <type_traits>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace galaxy::render {

#if defined(GALAXY_WITH_STREAMLINE)
constexpr bool kStreamlineBuilt = true;
#else
constexpr bool kStreamlineBuilt = false;
#endif

bool detail::ConversionRtvSlot::bind(
    ID3D12Device* device, ID3D12Resource* resource,
    D3D12_CPU_DESCRIPTOR_HANDLE descriptor) {
    if (device == nullptr || resource == nullptr || descriptor.ptr == 0u) {
        throw std::runtime_error("conversion RTV slot has no device/resource/descriptor");
    }
    if (resource_.Get() == resource && descriptor_.ptr == descriptor.ptr) {
        return false;
    }
    device->CreateRenderTargetView(resource, nullptr, descriptor);
    resource_ = resource;
    descriptor_ = descriptor;
    return true;
}

namespace {

// How long a GPU fence wait may take before the device is treated as lost.

// Present-blit root signature; lives as long as the RendererD3D12.
static ComPtr<ID3D12RootSignature> s_blit_root_sig;
// scene target-copy conversion blit root signature.
static ComPtr<ID3D12RootSignature> s_conv_root_sig;
static bool s_listing_live_objects = false;

#ifndef GALAXY_WITH_STREAMLINE_BRIDGE
#define GALAXY_WITH_STREAMLINE_BRIDGE 0
#endif
#if GALAXY_WITH_STREAMLINE_BRIDGE != 0 && !defined(GALAXY_STREAMLINE_BRIDGE_READY)
#error "GALAXY_WITH_STREAMLINE_BRIDGE requires the real Streamline bridge to define GALAXY_STREAMLINE_BRIDGE_READY"
#endif

void copy_adapter_description(
    const DXGI_ADAPTER_DESC1& desc,
    std::array<char, 128>& out) {
    out.fill('\0');
    const int written = WideCharToMultiByte(
        CP_UTF8,
        0,
        desc.Description,
        -1,
        out.data(),
        static_cast<int>(out.size()),
        nullptr,
        nullptr);
    if (written <= 0) {
        std::snprintf(out.data(), out.size(), "unknown");
    }
}

bool trace_present_stats_enabled() {
    return ::galaxy::diagnosing(::galaxy::kDiagnosePresentStats);
}

// Installed physical memory in MiB (0 if it cannot be queried). Logged with the
// adapter's figures: on a unified-memory adapter the graphics budget is the OS cap
// of half of system memory.
std::uint64_t host_ram_mb() {
    static const std::uint64_t megabytes = [] {
        MEMORYSTATUSEX status{};
        status.dwLength = sizeof(status);
        if (GlobalMemoryStatusEx(&status) == FALSE) {
            return std::uint64_t{0};
        }
        return static_cast<std::uint64_t>(status.ullTotalPhys) / (1024ull * 1024ull);
    }();
    return megabytes;
}

static void d3d_check(HRESULT hr, const char* label) {
    if (FAILED(hr)) {
        std::ostringstream ss;
        ss << "[RendererD3D12] " << label << " HRESULT=0x"
           << std::hex << std::uppercase
           << std::bit_cast<std::uint32_t>(static_cast<std::int32_t>(hr));
        throw std::runtime_error(ss.str());
    }
}

// Once-a-device removal triage: removal reason, DRED auto
// breadcrumbs (last executed op per command list), page-fault VA, and any
// stored debug-layer messages.
bool g_removal_told = false;  // cleared with each new device (initialize)
static void dump_device_removal(ID3D12Device* dev) {
    if (dev == nullptr) return;
    const HRESULT reason = dev->GetDeviceRemovedReason();
    if (reason == S_OK) return;

    if (g_removal_told) return;
    g_removal_told = true;

    std::cerr << "[Renderer] DEVICE REMOVED reason=0x" << std::hex
              << std::bit_cast<std::uint32_t>(static_cast<std::int32_t>(reason))
              << std::dec << '\n';

    ComPtr<ID3D12DeviceRemovedExtendedData> dred;
    if (SUCCEEDED(dev->QueryInterface(IID_PPV_ARGS(&dred)))) {
        D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT bo{};
        if (SUCCEEDED(dred->GetAutoBreadcrumbsOutput(&bo))) {
            // Every list still in flight; finished ones only up to 4.
            int node_idx = 0;
            int finished = 0;
            for (const D3D12_AUTO_BREADCRUMB_NODE* n = bo.pHeadAutoBreadcrumbNode;
                 n != nullptr && node_idx < 256; n = n->pNext, ++node_idx) {
                const UINT32 last = n->pLastBreadcrumbValue
                    ? *n->pLastBreadcrumbValue : 0u;
                if (last >= n->BreadcrumbCount && ++finished > 4) {
                    continue;
                }
                char name[96] = "(unnamed)";
                if (n->pCommandListDebugNameW != nullptr) {
                    std::snprintf(name, sizeof(name), "%ls", n->pCommandListDebugNameW);
                } else if (n->pCommandListDebugNameA != nullptr) {
                    std::snprintf(name, sizeof(name), "%s", n->pCommandListDebugNameA);
                }
                std::cerr << "[DRED] node " << node_idx << " cmdlist " << name
                          << " executed " << last << "/" << n->BreadcrumbCount
                          << " ops; ops around stop:";
                // A list stopped in flight: its whole history (its markers, op 0, count its passes).
                const bool stopped = last < n->BreadcrumbCount && last != 0u;
                const UINT32 from = stopped ? 0u : (last > 6u) ? last - 6u : 0u;
                const UINT32 to = stopped ? n->BreadcrumbCount
                    : (last + 6u < n->BreadcrumbCount) ? last + 6u : n->BreadcrumbCount;
                for (UINT32 i = from; i < to; ++i) {
                    std::cerr << ' ' << static_cast<unsigned>(n->pCommandHistory[i])
                              << (i + 1u == last ? "<" : "");
                }
                std::cerr << '\n';
            }
        }
        ComPtr<ID3D12DeviceRemovedExtendedData1> dred1;
        D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT1 bo1{};
        if (SUCCEEDED(dred.As(&dred1)) && SUCCEEDED(dred1->GetAutoBreadcrumbsOutput1(&bo1))) {
            int node_idx = 0;
            for (const D3D12_AUTO_BREADCRUMB_NODE1* n = bo1.pHeadAutoBreadcrumbNode;
                 n != nullptr && node_idx < 256; n = n->pNext, ++node_idx) {
                const UINT32 last = n->pLastBreadcrumbValue ? *n->pLastBreadcrumbValue : 0u;
                if (last >= n->BreadcrumbCount || n->BreadcrumbContextsCount == 0u) {
                    continue;
                }
                // The markers before the stop (the last three) and the first after it.
                std::vector<std::wstring> before;
                std::wstring after;
                for (UINT c = 0; c < n->BreadcrumbContextsCount; ++c) {
                    const D3D12_DRED_BREADCRUMB_CONTEXT& context = n->pBreadcrumbContexts[c];
                    const std::wstring value = context.pContextString != nullptr ? context.pContextString : L"";
                    if (context.BreadcrumbIndex <= last) {
                        before.push_back(std::to_wstring(context.BreadcrumbIndex) + L":" + value);
                        if (before.size() > 3u) before.erase(before.begin());
                    } else if (after.empty()) {
                        after = std::to_wstring(context.BreadcrumbIndex) + L":" + value;
                    }
                }
                std::string line;
                for (const std::wstring& item : before) {
                    char buffer[160]{};
                    std::snprintf(buffer, sizeof(buffer), " [%ls]", item.c_str());
                    line += buffer;
                }
                char next[160]{};
                std::snprintf(next, sizeof(next), " next [%ls]", after.c_str());
                std::cerr << "[DRED] node " << node_idx << " stopped at op " << last << " after" << line << next << '\n';
            }
        }
        D3D12_DRED_PAGE_FAULT_OUTPUT pf{};
        if (SUCCEEDED(dred->GetPageFaultAllocationOutput(&pf)) &&
            pf.PageFaultVA != 0) {
            std::cerr << "[DRED] page fault VA=0x" << std::hex
                      << pf.PageFaultVA << std::dec << '\n';
            const auto dump_allocations = [](
                const char* label,
                const D3D12_DRED_ALLOCATION_NODE* head) {
                int index = 0;
                for (const D3D12_DRED_ALLOCATION_NODE* node = head;
                     node != nullptr && index < 16;
                     node = node->pNext, ++index) {
                    const char* name =
                        node->ObjectNameA != nullptr
                            ? node->ObjectNameA
                            : "(unnamed)";
                    std::cerr << "[DRED] " << label << '[' << index
                              << "] type="
                              << static_cast<unsigned>(node->AllocationType)
                              << " name=" << name << '\n';
                }
                if (head == nullptr) {
                    std::cerr << "[DRED] " << label << " none\n";
                } else if (index == 16) {
                    std::cerr << "[DRED] " << label
                              << " truncated after 16 nodes\n";
                }
            };
            dump_allocations("existing", pf.pHeadExistingAllocationNode);
            dump_allocations("recently-freed", pf.pHeadRecentFreedAllocationNode);
        }
    }

    ComPtr<ID3D12InfoQueue> iq;
    if (SUCCEEDED(dev->QueryInterface(IID_PPV_ARGS(&iq)))) {
        // ERROR/CORRUPTION only: warnings (clear-value mismatches) would bury the illegal call.
        const UINT64 count = iq->GetNumStoredMessages();
        int printed = 0;
        for (UINT64 i = 0; i < count && printed < 20; ++i) {
            SIZE_T len = 0;
            iq->GetMessage(i, nullptr, &len);
            if (len == 0) continue;
            std::vector<char> buf(len);
            auto* msg = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
            if (SUCCEEDED(iq->GetMessage(i, msg, &len)) &&
                (msg->Severity == D3D12_MESSAGE_SEVERITY_ERROR ||
                 msg->Severity == D3D12_MESSAGE_SEVERITY_CORRUPTION)) {
                std::cerr << "[D3D12-ERR] " << msg->pDescription << '\n';
                ++printed;
            }
        }
        if (printed == 0) {
            std::cerr << "[D3D12-ERR] no ERROR-severity messages stored ("
                      << count << " total)\n";
        }
    }
}

// The Agility SDK's configuration and debug classes (d3d12.h's values; the Windows SDK's libraries may not define them).
constexpr GUID kClsidSdkConfiguration = {0x7cda6aca, 0xa03e, 0x49c8, {0x94, 0x58, 0x03, 0x34, 0xd2, 0x0e, 0x07, 0xce}};
constexpr GUID kClsidDebug = {0xf2352aeb, 0xdd84, 0x49fe, {0xb9, 0x7b, 0xa9, 0xdc, 0xfd, 0xcc, 0x1b, 0x4f}};
constexpr GUID kClsidRemovedData = {0x4a75bbc4, 0x9ff4, 0x4ad8, {0x9f, 0x18, 0xab, 0xae, 0x84, 0xdc, 0x5f, 0xf2}};

// The Agility SDK's runtime from D3D12\ beside the program (cmake/agility_sdk.cmake: the version of the headers it was
// built with), through a device factory. Null where Windows has no SDK configuration interface or the folder is
// missing or refused: Windows' own runtime then makes the device.
ComPtr<ID3D12DeviceFactory> agility_device_factory() {
    using GetInterface = HRESULT(WINAPI*)(REFCLSID, REFIID, void**);
    HMODULE d3d12 = GetModuleHandleW(L"d3d12.dll");
    if (d3d12 == nullptr) {
        d3d12 = ::galaxy::win::load_system_library(L"d3d12.dll");
    }
    // Looked up, not linked: a Windows without the configuration interface has no D3D12GetInterface.
    const auto get = d3d12 != nullptr ? reinterpret_cast<GetInterface>(reinterpret_cast<void*>(GetProcAddress(d3d12, "D3D12GetInterface")))
                                      : nullptr;
    ComPtr<ID3D12SDKConfiguration1> configuration;
    ComPtr<ID3D12DeviceFactory> factory;
    if (get == nullptr || FAILED(get(kClsidSdkConfiguration, IID_PPV_ARGS(&configuration))) ||
        FAILED(configuration->CreateDeviceFactory(D3D12_SDK_VERSION, ".\\D3D12\\", IID_PPV_ARGS(&factory)))) {
        return nullptr;
    }
    return factory;
}

}  // namespace

void DescriptorRing::reset() noexcept {
    *this = DescriptorRing{};
}

namespace {
// Null SRVs at the shadow heap's end: what a table's unwritten slots are filled with.
constexpr unsigned kNullBlock = 16u;
}  // namespace

bool DescriptorRing::initialize(
    ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type,
    unsigned descriptors_per_frame,
    unsigned frames_in_flight,
    unsigned persistent_descriptors,
    unsigned texture_descriptors,
    unsigned heap_limit) {
    const std::uint64_t ring = static_cast<std::uint64_t>(persistent_descriptors) +
        static_cast<std::uint64_t>(descriptors_per_frame) * frames_in_flight;
    const std::uint64_t total = ring + texture_descriptors;
    if (device == nullptr || frames_in_flight == 0u || ring == 0u || total > heap_limit) {
        return false;
    }
    D3D12_DESCRIPTOR_HEAP_DESC dhd{};
    dhd.Type           = type;
    dhd.NumDescriptors = static_cast<UINT>(total);
    dhd.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    // Publish a complete heap/stride/base tuple only on success. A failed
    // initialization must not pair an old heap with new cursor limits.
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> shadow;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> persistent_shadow;
    if (FAILED(device->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&heap)))) {
        return false;
    }
    dhd.NumDescriptors = static_cast<UINT>(ring - persistent_descriptors + kNullBlock);
    dhd.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    if (FAILED(device->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&shadow)))) {
        return false;
    }
    dhd.NumDescriptors = std::max(persistent_descriptors, 1u);
    if (FAILED(device->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&persistent_shadow)))) {
        return false;
    }
    const auto increment = device->GetDescriptorHandleIncrementSize(type);
    heap_ = std::move(heap);
    shadow_ = std::move(shadow);
    persistent_shadow_ = std::move(persistent_shadow);
    replaced_.clear();
    heap_limit_ = heap_limit;
    frame_slot_ = 0u;
    frame_high_water_ = 0u;
    device_ = device;
    type_ = type;
    increment_ = increment;
    texture_descriptors_ = texture_descriptors;
    persistent_descriptors_ = persistent_descriptors;
    persistent_cursor_ = 0u;
    descriptors_per_frame_ = descriptors_per_frame;
    frames_in_flight_ = frames_in_flight;
    frame_base_ = cursor_ = 0u;
    frame_ready_ = false;
    bound_list_ = nullptr;
    bound_heap_ = nullptr;
    // The null block: typed 2D null views, what any slot a pass leaves unwritten holds.
    D3D12_SHADER_RESOURCE_VIEW_DESC null_view{};
    null_view.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    null_view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    null_view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    null_view.Texture2D.MipLevels = 1u;
    for (unsigned i = 0; i < kNullBlock; ++i) {
        device_->CreateShaderResourceView(nullptr, &null_view, shadow_at(static_cast<unsigned>(ring) + i));
    }
    return true;
}

// A ring index in the CPU shadow: the persistent region's own heap, then the frame segments and the null block.
D3D12_CPU_DESCRIPTOR_HANDLE DescriptorRing::shadow_at(unsigned index) const noexcept {
    const bool persistent = index < persistent_descriptors_;
    auto cpu = (persistent ? persistent_shadow_ : shadow_)->GetCPUDescriptorHandleForHeapStart();
    cpu.ptr += static_cast<SIZE_T>(persistent ? index : index - persistent_descriptors_) * increment_;
    return cpu;
}

D3D12_CPU_DESCRIPTOR_HANDLE DescriptorRing::persistent_cpu(std::uint32_t index) const noexcept {
    return shadow_at(index);
}

D3D12_CPU_DESCRIPTOR_HANDLE DescriptorRing::heap_cpu_at(unsigned index) const noexcept {
    auto cpu = heap_->GetCPUDescriptorHandleForHeapStart();
    cpu.ptr += static_cast<SIZE_T>(texture_descriptors_ + index) * increment_;
    return cpu;
}

D3D12_CPU_DESCRIPTOR_HANDLE DescriptorRing::texture_cpu(std::uint32_t slot) const noexcept {
    auto cpu = heap_->GetCPUDescriptorHandleForHeapStart();
    cpu.ptr += static_cast<SIZE_T>(slot) * increment_;
    return cpu;
}

D3D12_GPU_DESCRIPTOR_HANDLE DescriptorRing::texture_gpu_start() const noexcept {
    return heap_->GetGPUDescriptorHandleForHeapStart();
}

std::uint64_t DescriptorRing::heap_bytes() const noexcept {
    std::uint64_t bytes = heap_ ? std::uint64_t{heap_->GetDesc().NumDescriptors} * increment_ : 0u;
    for (const Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>& replaced : replaced_) {
        if (replaced) {
            bytes += std::uint64_t{replaced->GetDesc().NumDescriptors} * increment_;
        }
    }
    return bytes;
}

D3D12_GPU_DESCRIPTOR_HANDLE DescriptorRing::gpu_at(std::uint32_t index) const noexcept {
    auto gpu = heap_->GetGPUDescriptorHandleForHeapStart();
    gpu.ptr += static_cast<UINT64>(texture_descriptors_ + index) * increment_;
    return gpu;
}

// Slots [index, index + count) of the shadow take the null SRV.
void DescriptorRing::fill_null(unsigned index, unsigned count) {
    const unsigned null_first = ring_descriptors();
    while (count > 0u) {
        const unsigned run = std::min(count, kNullBlock);
        device_->CopyDescriptorsSimple(run, shadow_at(index), shadow_at(null_first), type_);
        index += run;
        count -= run;
    }
}

// Shadow slots [index, index + count) into the same ring slots of the heap.
void DescriptorRing::copy_in(unsigned index, unsigned count) {
    if (count > 0u) {
        device_->CopyDescriptorsSimple(count, heap_cpu_at(index), shadow_at(index), type_);
    }
}

void DescriptorRing::begin_frame(unsigned frame_slot) {
    if (!heap_ || frame_slot >= frames_in_flight_) {
        throw std::runtime_error("DescriptorRing invalid frame slot");
    }
    frame_slot_ = frame_slot;
    frame_base_ = persistent_descriptors_ + frame_slot * descriptors_per_frame_;
    cursor_     = frame_base_;
    flushed_    = frame_base_;
    frame_ready_ = true;
    bound_list_ = nullptr;
}

void DescriptorRing::write_view(D3D12_CPU_DESCRIPTOR_HANDLE at, ID3D12Resource* resource,
                                const D3D12_SHADER_RESOURCE_VIEW_DESC& desc) {
    device_->CreateShaderResourceView(resource, &desc, at);
}

void DescriptorRing::write_view(D3D12_CPU_DESCRIPTOR_HANDLE at, ID3D12Resource* resource,
                                const D3D12_UNORDERED_ACCESS_VIEW_DESC& desc) {
    device_->CreateUnorderedAccessView(resource, nullptr, &desc, at);
}

DescriptorRing::Persistent DescriptorRing::allocate_persistent(unsigned count) {
    if (!heap_) {
        throw std::runtime_error("DescriptorRing persistent descriptors before the heap");
    }
    if (count > persistent_descriptors_ - persistent_cursor_) {
        // Doubled (at least to what is needed): the persistent region never refuses a descriptor below the device's heap limit.
        const std::uint64_t needed = std::uint64_t{persistent_cursor_} + count;
        std::uint64_t grown = std::max<std::uint64_t>(std::uint64_t{persistent_descriptors_} * 2u, 16u);
        while (grown < needed) {
            grown *= 2u;
        }
        const std::uint64_t other = std::uint64_t{texture_descriptors_} + std::uint64_t{descriptors_per_frame_} * frames_in_flight_;
        const std::uint64_t room = heap_limit_ > other ? heap_limit_ - other : 0u;
        if (needed > room) {
            throw std::runtime_error("DescriptorRing persistent descriptors past the shader-visible heap limit");
        }
        grow_persistent(static_cast<unsigned>(std::min(grown, room)));
    }
    Persistent table{shadow_at(persistent_cursor_), persistent_cursor_};
    fill_null(persistent_cursor_, count);
    persistent_cursor_ += count;
    return table;
}

// A larger persistent region: a new heap (the textures, then `persistent` descriptors, then the frame segments) and a new
// persistent shadow holding the old one's descriptors. Commands already recorded read the old heap, which gets this frame's tables
// first and then goes to replaced_; the frame's tables so far (their shadow places do not move) are copied into the new heap
// at their new indices.
void DescriptorRing::grow_persistent(unsigned persistent) {
    D3D12_DESCRIPTOR_HEAP_DESC dhd{};
    dhd.Type           = type_;
    dhd.NumDescriptors = texture_descriptors_ + persistent + descriptors_per_frame_ * frames_in_flight_;
    dhd.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> next;
    if (FAILED(device_->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&next)))) {
        // Nothing was replaced: the old heap stays whole (told once); the descriptor asked for cannot be given.
        static std::atomic<bool> told{false};
        if (!told.exchange(true)) {
            std::cerr << "[gpu] a descriptor heap of " << dhd.NumDescriptors << " descriptors could not be made; the heap keeps its size\n";
        }
        throw std::runtime_error("DescriptorRing persistent descriptors: the device refused a larger heap");
    }
    dhd.NumDescriptors = persistent;
    dhd.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> next_shadow;
    d3d_check(device_->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&next_shadow)), "CreateDescriptorHeap persistent shadow");
    flush();  // what the replaced heap's commands read
    if (persistent_cursor_ != 0u) {
        // CPU-only to CPU-only: the persistent descriptors keep their indices.
        device_->CopyDescriptorsSimple(persistent_cursor_, next_shadow->GetCPUDescriptorHandleForHeapStart(),
                                       persistent_shadow_->GetCPUDescriptorHandleForHeapStart(), type_);
    }
    const unsigned used = frame_ready_ ? cursor_ - frame_base_ : 0u;
    replaced_.push_back(std::move(heap_));
    heap_ = std::move(next);
    persistent_shadow_ = std::move(next_shadow);
    persistent_descriptors_ = persistent;
    if (frame_ready_) {
        frame_base_ = persistent_descriptors_ + frame_slot_ * descriptors_per_frame_;
        cursor_ = frame_base_ + used;
    }
    copy_in(0u, persistent_cursor_);
    flushed_ = frame_base_;  // the new heap has none of the frame's tables yet
    flush();
    bound_list_ = nullptr;
    bound_heap_ = nullptr;
}

void DescriptorRing::commit(const Persistent& table, unsigned count) {
    if (!heap_ || table.index + std::uint64_t{count} > persistent_cursor_) {
        throw std::runtime_error("DescriptorRing commit outside the allocated persistent descriptors");
    }
    copy_in(table.index, count);
}

// Larger frame segments: a new heap (the textures, the persistent region, then `per_frame` descriptors for each frame in flight)
// and a new shadow. Commands already recorded read the old heap, which gets this frame's tables first and then goes to
// replaced_; the tables of this frame so far move to the same places in their new segment, and the persistent descriptors keep
// their indices. A transient table's handle belongs to the heap that was current when it was allocated, as with grow_persistent.
void DescriptorRing::grow_frames(unsigned per_frame) {
    const std::uint64_t total = std::uint64_t{texture_descriptors_} + persistent_descriptors_ + std::uint64_t{per_frame} * frames_in_flight_;
    if (total > heap_limit_) {
        throw std::runtime_error("DescriptorRing frame segment past the shader-visible heap limit");
    }
    D3D12_DESCRIPTOR_HEAP_DESC dhd{};
    dhd.Type           = type_;
    dhd.NumDescriptors = static_cast<UINT>(total);
    dhd.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> next;
    if (FAILED(device_->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&next)))) {
        static std::atomic<bool> told{false};
        if (!told.exchange(true)) {
            std::cerr << "[gpu] a descriptor heap of " << total << " descriptors could not be made; the frame segment keeps its size\n";
        }
        throw std::runtime_error("DescriptorRing frame segment: the device refused a larger heap");
    }
    dhd.NumDescriptors = per_frame * frames_in_flight_ + kNullBlock;
    dhd.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> next_shadow;
    d3d_check(device_->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&next_shadow)), "CreateDescriptorHeap frame shadow");
    // The null block, after the segments.
    D3D12_SHADER_RESOURCE_VIEW_DESC null_view{};
    null_view.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    null_view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    null_view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    null_view.Texture2D.MipLevels = 1u;
    const D3D12_CPU_DESCRIPTOR_HANDLE shadow_start = next_shadow->GetCPUDescriptorHandleForHeapStart();
    for (unsigned i = 0; i < kNullBlock; ++i) {
        D3D12_CPU_DESCRIPTOR_HANDLE at = shadow_start;
        at.ptr += static_cast<SIZE_T>(per_frame * frames_in_flight_ + i) * increment_;
        device_->CreateShaderResourceView(nullptr, &null_view, at);
    }
    const unsigned used = frame_ready_ ? cursor_ - frame_base_ : 0u;
    flush();  // what the replaced heap's commands read
    if (used != 0u) {
        D3D12_CPU_DESCRIPTOR_HANDLE to = shadow_start;
        to.ptr += static_cast<SIZE_T>(frame_slot_) * per_frame * increment_;
        device_->CopyDescriptorsSimple(used, to, shadow_at(frame_base_), type_);
    }
    replaced_.push_back(std::move(heap_));
    heap_ = std::move(next);
    shadow_ = std::move(next_shadow);
    descriptors_per_frame_ = per_frame;
    if (frame_ready_) {
        frame_base_ = persistent_descriptors_ + frame_slot_ * descriptors_per_frame_;
        cursor_ = frame_base_ + used;
    }
    copy_in(0u, persistent_cursor_);
    flushed_ = frame_base_;  // the new heap has none of the frame's tables yet
    flush();
    bound_list_ = nullptr;
    bound_heap_ = nullptr;
    if (replaced_fn_ != nullptr) {
        replaced_fn_(replaced_owner_);
    }
}

DescriptorRing::Table DescriptorRing::allocate(unsigned count) {
    if (!frame_ready_) {
        throw std::runtime_error("DescriptorRing no frame begun");
    }
    if (count > descriptors_per_frame_ - (cursor_ - frame_base_)) {
        // Doubled (at least to what is needed): a frame's tables never refuse a descriptor below the device's heap limit.
        const std::uint64_t needed = std::uint64_t{cursor_ - frame_base_} + count;
        std::uint64_t grown = std::max<std::uint64_t>(std::uint64_t{descriptors_per_frame_} * 2u, 256u);
        while (grown < needed) {
            grown *= 2u;
        }
        const std::uint64_t other = std::uint64_t{texture_descriptors_} + persistent_descriptors_;
        const std::uint64_t room = heap_limit_ > other ? (heap_limit_ - other) / frames_in_flight_ : 0u;
        if (needed > room) {
            throw std::runtime_error("DescriptorRing frame segment exhausted: past the shader-visible heap limit");
        }
        grow_frames(static_cast<unsigned>(std::min(grown, room)));
    }
    frame_high_water_ = std::max(frame_high_water_, cursor_ - frame_base_ + count);
    Table table{shadow_at(cursor_), heap_->GetGPUDescriptorHandleForHeapStart()};
    table.gpu.ptr += static_cast<UINT64>(texture_descriptors_ + cursor_) * increment_;
    fill_null(cursor_, count);
    cursor_ += count;
    return table;
}

// Only what no flush of the frame has copied: commands already sent may be reading the tables before it, which may not
// change while they do.
void DescriptorRing::flush() {
    if (frame_ready_ && cursor_ > flushed_) {
        copy_in(flushed_, cursor_ - flushed_);
        flushed_ = cursor_;
    }
}

Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> DescriptorRing::resize_textures(unsigned texture_descriptors) {
    if (!heap_ || texture_descriptors <= texture_descriptors_) {
        return {};
    }
    const std::uint64_t total = std::uint64_t{texture_descriptors} + ring_descriptors();
    if (total > heap_limit_) {
        throw std::runtime_error("DescriptorRing texture region past the shader-visible heap limit");
    }
    D3D12_DESCRIPTOR_HEAP_DESC dhd{};
    dhd.Type           = type_;
    dhd.NumDescriptors = static_cast<UINT>(total);
    dhd.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> next;
    if (FAILED(device_->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&next)))) {
        // The device refuses a larger heap: the old one stays, and the texture region keeps its size (told once).
        static std::atomic<bool> told{false};
        if (!told.exchange(true)) {
            std::cerr << "[gpu] a descriptor heap of " << total << " descriptors could not be made; the heap keeps its size\n";
        }
        return {};
    }
    // Commands already recorded read the replaced heap: it gets this frame's tables first.
    flush();
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> old = std::move(heap_);
    heap_ = std::move(next);
    texture_descriptors_ = texture_descriptors;
    copy_in(0u, persistent_cursor_);
    flushed_ = frame_base_;  // the new heap has none of the frame's tables yet
    flush();
    bound_list_ = nullptr;
    bound_heap_ = nullptr;
    return old;
}

void DescriptorRing::bind(ID3D12GraphicsCommandList* list) {
    if (list == bound_list_ && heap_.Get() == bound_heap_) {
        return;
    }
    ID3D12DescriptorHeap* heaps[] = {heap_.Get(), sampler_heap_};
    list->SetDescriptorHeaps(sampler_heap_ != nullptr ? 2u : 1u, heaps);
    bound_list_ = list;
    bound_heap_ = heap_.Get();
}

D3D12_GPU_DESCRIPTOR_HANDLE DescriptorRing::wrap_sampler(unsigned past) const noexcept {
    D3D12_GPU_DESCRIPTOR_HANDLE at = sampler_heap_->GetGPUDescriptorHandleForHeapStart();
    at.ptr += UINT64{kWrapSamplerSlot + past} * device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
    return at;
}

// Upload rings are committed UPLOAD-heap resources mapped for the life of the process. Their whole size is in the
// working set from the start (memws.py: every page of them resident on NVIDIA's driver), so they start at what the
// game needs and grow on demand; [gpu-rings] logs the sizes and UploadRing tracks each ring's peak use. On an integrated adapter the memory is system memory;
// DXGI's DedicatedVideoMemory there is a fixed compatibility value, not VRAM (Intel support article
// 000020962: 128 MB), and the graphics share is capped at half of installed RAM. Exhaustion is
// fatal: UploadRing::allocate throws rather than dropping geometry.
namespace {

// The session's adapter, for unified-memory detection. Written once in initialize(),
// before any ring is created and before the render thread starts.
DXGI_ADAPTER_DESC1 g_selected_adapter_desc{};
bool g_selected_adapter_valid = false;

// Whether graphics memory is system memory (integrated graphics), judged by the memory
// figures rather than the vendor: at most 256 MiB dedicated (the compatibility value on
// such parts) with at least 8x that shared, so a low-end discrete part with a small real
// pool is not classed as unified.
[[nodiscard]] bool adapter_is_unified_memory() {
    if (!g_selected_adapter_valid) {
        return false;
    }
    const std::uint64_t dedicated = g_selected_adapter_desc.DedicatedVideoMemory;
    const std::uint64_t shared = g_selected_adapter_desc.SharedSystemMemory;
    constexpr std::uint64_t kNegligibleDedicatedBytes = 256ull * 1024ull * 1024ull;
    return dedicated <= kNegligibleDedicatedBytes &&
        shared >= dedicated * 8ull;
}

}  // namespace

// The upload rings' first buffers. A segmentation gives each frame an equal share and keeps one more share as
// spill, so a frame may take twice its budget; a ring whose frames take over half of it grows at the next frame
// boundary without the scene (at once past the budget).
// The most a frame took over the 102-stop tour (mem_f2): vertex 2.2 MB, index 1.2, constant 1.4, matrix 0.7.
// A frame's segment of the descriptor ring: its tables are the renderer's own passes' (a few hundred descriptors at most, by
// design, not by content: draws read the texture region). It starts at this size and doubles if a frame ever fills it
// (DescriptorRing::grow_frames); frame_high_water() reports use.
static constexpr unsigned    kSrvPerFrame = 1024u;  // the first size of a frame's segment; it doubles when a frame fills it
// The descriptor ring's persistent descriptors, outside the rewound frame segments: the scene target conversion sources
// (the scene target's views, the output scene target's, the MSAA depth's, then the wide scene's).
static constexpr unsigned    kPersistentSrvDescriptors = 4u;  // the first size: the region doubles when it is full
// The texture region of the shader-visible heap (the draws' `Texture2D gTextures[]`): every texture view at its
// TextureStore index, the last slot the null view. It starts with at least kTextureSlotsFirst slots (twice the views made
// so far when that is more) and the heap is replaced by one with twice as many when a view index reaches the null slot, up
// to the device's heap limit less the ring's part (one million descriptors on resource binding tiers 1 and 2; tier 3 names none,
// and a heap the device refuses is told once and the region keeps its size).
static constexpr unsigned    kTextureSlotsFirst = 64u;
// The texture region's room: what the device's heap limit leaves beside the descriptor ring's part.
static unsigned texture_slots_room(const DescriptorRing& ring) noexcept { return ring.heap_limit() - ring.ring_descriptors(); }
// The texture region's room is what the device's heap limit (srv_ring_.heap_limit(): tier 1 and 2 one million, tier 3 more) leaves
// beside the ring's part: RendererD3D12::texture_slots_max().
// Sampler slots a frame may add: the heap starts again between frames when fewer than this are free.
static constexpr unsigned    kSamplerFrameRoom = 512u;

void RendererD3D12::trace_rings() const {
    const auto line = [](const char* name, const UploadRing& ring) {
        std::fprintf(stderr, "[memory] ring %s %.1f MB, a frame took at most %.1f MB\n", name, static_cast<double>(ring.capacity()) / (1024.0 * 1024.0),
                     static_cast<double>(ring.high_water()) / (1024.0 * 1024.0));
    };
    line("vertex", vertex_ring_);
    line("index", index_ring_);
    line("constant", constant_ring_);
    line("matrix", matrix_ring_);
}

void RendererD3D12::wait_for_gpu() {
    if (device_gone_) {
        return;
    }
    gpu_drains::note("d3d12", "wait_for_gpu");
    const std::uint64_t val = ++next_fence_value_;
    const HRESULT signal_hr = queue_->Signal(fence_.Get(), val);
    if (FAILED(signal_hr)) {
        dump_device_removal(device_.Get());
        d3d_check(signal_hr, "Queue Signal");
    }
    wait_for_fence_value(val);
}

bool RendererD3D12::create_scene_targets(const FrameMap& map) {
    // The physical targets scale; game scene target/display picture addresses and dimensions keep the
    // frame's size .
    //
    // Both resources are created before anything is replaced: a failure
    // (out of video memory) leaves the current targets untouched. On success
    // the previous targets go with the GPU drained.
    const std::uint64_t width = map.width;
    const std::uint64_t height = map.height;
    if (width == 0u || height == 0u || width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
        height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
        width > static_cast<std::uint64_t>(
            std::numeric_limits<LONG>::max()) ||
        height > static_cast<std::uint64_t>(
            std::numeric_limits<LONG>::max())) {
        std::cerr << "[Renderer] invalid physical scene target extent\n";
        return false;
    }
    const UINT w = static_cast<UINT>(width);
    const UINT scene_h = static_cast<UINT>(height);

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;

    ComPtr<ID3D12Resource> color;
    {
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension          = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width              = w;
        rd.Height             = scene_h;
        rd.DepthOrArraySize   = 1;
        rd.MipLevels          = 1;
        rd.Format             = light_scene_ ? kSceneHdrColorFormat : scene_color_format();
        rd.SampleDesc.Count   = 1;
        rd.Flags              = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE cv{};
        cv.Format   = rd.Format;
        cv.Color[3] = 1.0f;
        const HRESULT hr = create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd,
            gpu::Use::ColorWrite, &cv, IID_PPV_ARGS(&color));
        if (FAILED(hr)) {
            std::cerr << "[Renderer] scene target color " << w << 'x' << scene_h
                      << " allocation failed hr=0x" << std::hex
                      << static_cast<unsigned long>(hr) << std::dec << '\n';
            return false;
        }
    }
    ComPtr<ID3D12Resource> depth;
    {
        D3D12_RESOURCE_DESC drd{};
        drd.Dimension          = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        drd.Width              = w;
        drd.Height             = scene_h;
        drd.DepthOrArraySize   = 1;
        drd.MipLevels          = 1;
        drd.Format             = kSceneDepthResourceFormat;
        drd.SampleDesc.Count   = 1;
        drd.Flags              = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        D3D12_CLEAR_VALUE dcv{};
        dcv.Format               = kSceneDepthFormat;
        dcv.DepthStencil.Depth   = 1.0f;
        const HRESULT hr = create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &drd,
            gpu::Use::DepthWrite, &dcv, IID_PPV_ARGS(&depth));
        if (FAILED(hr)) {
            std::cerr << "[Renderer] scene target depth " << w << 'x' << scene_h
                      << " allocation failed hr=0x" << std::hex
                      << static_cast<unsigned long>(hr) << std::dec << '\n';
            return false;
        }
    }
    if (!dsv_heap_) {
        D3D12_DESCRIPTOR_HEAP_DESC dhd{};
        dhd.NumDescriptors = 1;
        dhd.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        if (FAILED(device_->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&dsv_heap_)))) {
            return false;
        }
    }

    // Commit. Callers have drained the GPU, so the descriptor slots below can
    // be rewritten (OMSetRenderTargets copied the old views when recorded).
    live_->color = std::move(color);
    live_->depth = std::move(depth);
    live_->hdr = float_scene_ || light_scene_;

    D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
    dsv.Format = kSceneDepthFormat;
    dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    device_->CreateDepthStencilView(
        live_->depth.Get(), &dsv, dsv_heap_->GetCPUDescriptorHandleForHeapStart());

    // scene target RTV at slot kSwapChainBuffers of the backbuffer RTV heap.
    {
        const UINT stride = device_->GetDescriptorHandleIncrementSize(
            D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        D3D12_CPU_DESCRIPTOR_HANDLE h =
            rtv_heap_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(kSwapChainBuffers) * stride;
        device_->CreateRenderTargetView(live_->color.Get(), nullptr, h);
        live_->rtv = h;
    }
    live_->dsv = dsv_heap_->GetCPUDescriptorHandleForHeapStart();
    // MSAA: draws and clears go to the multisampled targets; live_->color and live_->depth hold their resolves.
    if (!create_scene_msaa(live_->msaa, live_->color.Get(), live_->depth.Get(), wanted_msaa_samples(), live_->rtv, live_->dsv)) {
        std::cerr << "[Renderer] MSAA targets unavailable; the scene target draws without MSAA\n";
        live_->msaa.samples = 1u;
        const UINT stride = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        live_->rtv = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
        live_->rtv.ptr += static_cast<SIZE_T>(kSwapChainBuffers) * stride;
    } else if (live_->msaa.samples > 1u) {
        std::cout << "[Renderer] scene target MSAA " << live_->msaa.samples << "x\n";
    }
    return true;
}

unsigned RendererD3D12::wanted_msaa_samples() const {
    const unsigned asked = std::min(get_render_config().msaa_samples, 8u);
    // A temporal upscaler antialiases the scene itself; under ray tracing the tracer reads the scene's single-sample
    // depth and guides, and a multisampled scene left its pictures black (C4).
    if (asked <= 1u || !device_ || temporal_mode() || rt::rt_will_trace()) {
        return 1u;
    }
    return std::min(std::bit_floor(asked), msaa_max_samples());
}

unsigned RendererD3D12::msaa_max_samples() const {
    if (msaa_max_samples_ != 0u || !device_) {
        return std::max(msaa_max_samples_, 1u);
    }
    msaa_max_samples_ = 1u;
    for (unsigned samples = 8u; samples > 1u; samples /= 2u) {
        // Both colour formats (the scene's with HDR output and without), so the count holds when HDR turns on.
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS color{kSceneColorFormat, samples,
                                                            D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE, 0u};
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS wide{kSceneHdrColorFormat, samples,
                                                           D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE, 0u};
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS depth{kSceneDepthFormat, samples,
                                                            D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE, 0u};
        if (SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &color, sizeof(color))) &&
            SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &wide, sizeof(wide))) &&
            SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &depth, sizeof(depth))) &&
            color.NumQualityLevels > 0u && wide.NumQualityLevels > 0u && depth.NumQualityLevels > 0u) {
            msaa_max_samples_ = samples;
            break;
        }
    }
    return msaa_max_samples_;
}

bool RendererD3D12::create_scene_msaa(SceneMsaa& msaa, ID3D12Resource* color, ID3D12Resource* depth, unsigned samples,
                                    D3D12_CPU_DESCRIPTOR_HANDLE& rtv, D3D12_CPU_DESCRIPTOR_HANDLE& dsv) {
    msaa.color.Reset();
    msaa.depth.Reset();
    msaa.samples = 1u;
    msaa.color_dirty = msaa.depth_dirty = false;
    if (samples <= 1u) {
        return true;
    }
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    const DXGI_FORMAT color_format = color->GetDesc().Format;
    rd.Width = depth->GetDesc().Width;
    rd.Height = depth->GetDesc().Height;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = color_format;
    rd.SampleDesc.Count = samples;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE cv{};
    cv.Format = color_format;
    cv.Color[3] = 1.0f;
    if (FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::ColorWrite,
                                                &cv, IID_PPV_ARGS(&msaa.color)))) {
        return false;
    }
    rd.Format = kSceneDepthResourceFormat;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    D3D12_CLEAR_VALUE dcv{};
    dcv.Format = kSceneDepthFormat;
    dcv.DepthStencil.Depth = 1.0f;
    if (FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::DepthWrite,
                                                &dcv, IID_PPV_ARGS(&msaa.depth)))) {
        msaa.color.Reset();
        return false;
    }
    if (!msaa.rtv_heap) {
        D3D12_DESCRIPTOR_HEAP_DESC heap{};
        heap.NumDescriptors = 1;
        heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        d3d_check(device_->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&msaa.rtv_heap)), "MSAA RTV heap");
        heap.NumDescriptors = 2;
        heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        d3d_check(device_->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&msaa.dsv_heap)), "MSAA DSV heap");
    }
    rtv = msaa.rtv_heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_RENDER_TARGET_VIEW_DESC color_view{};
    color_view.Format = color_format;
    color_view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMS;
    device_->CreateRenderTargetView(msaa.color.Get(), &color_view, rtv);
    const UINT dsv_stride = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    dsv = msaa.dsv_heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_DEPTH_STENCIL_VIEW_DESC depth_view{};
    depth_view.Format = kSceneDepthFormat;
    depth_view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DMS;
    device_->CreateDepthStencilView(msaa.depth.Get(), &depth_view, dsv);
    // The single-sample depth, the depth resolve's target.
    D3D12_CPU_DESCRIPTOR_HANDLE resolve_dsv = dsv;
    resolve_dsv.ptr += dsv_stride;
    depth_view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    device_->CreateDepthStencilView(depth, &depth_view, resolve_dsv);
    msaa.samples = samples;
    if (msaa.depth_srv) {
        write_msaa_depth_view(msaa);
    }
    return true;
}

// The multisampled depth's view for the depth resolve (made at the first resolve: the scene target's first targets come before
// the descriptor ring).
void RendererD3D12::write_msaa_depth_view(SceneMsaa& msaa) {
    if (!msaa.depth_srv) {
        msaa.depth_srv = fresh_persistent(1u);
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = kSceneDepthSrvFormat;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    device_->CreateShaderResourceView(msaa.depth.Get(), &view, srv_ring_.persistent_cpu(msaa.depth_srv->index));
    srv_ring_.commit(*msaa.depth_srv, 1u);
}

namespace {

}  // namespace

void RendererD3D12::resolve_scene(bool depth, bool color_wanted) {
    SceneMsaa& msaa = live_->msaa;
    const bool color = color_wanted && msaa.color_dirty;
    depth = depth && msaa.depth_dirty;
    if (msaa.samples <= 1u || (!color && !depth)) {
        return;
    }
    const GpuPassScope pass{*this, GpuPass::Resolve};
    record_scene_resolve(command_list_.Get(), color, depth);
    msaa.color_dirty = msaa.color_dirty && !color;
    if (depth) {
        // The scene target's own targets and the state again, as the next draw expects them.
        command_list_->SetGraphicsRootSignature(root_signature_.Get());
        command_list_->OMSetRenderTargets(1, &live_->rtv, FALSE, &live_->dsv);
        bound_rt_aux_ = 0u;
        invalidate_draw_bindings();
        msaa.depth_dirty = false;
    }
}

void RendererD3D12::resolve_scene_on(ID3D12GraphicsCommandList* list, bool color, bool depth) {
    if (list == command_list_.Get()) {
        resolve_scene(depth);
        return;
    }
    color = color && live_->msaa.color_dirty;
    depth = depth && live_->msaa.depth_dirty;
    if (color || depth) {
        record_scene_resolve(list, color, depth);
    }
}

void RendererD3D12::record_scene_resolve(ID3D12GraphicsCommandList* list, bool color, bool depth) {
    SceneMsaa& msaa = live_->msaa;
    if (msaa.samples <= 1u) {
        return;
    }
    if (color) {
        BarriersD3D12 uses{list};
        uses.texture(msaa.color.Get(), gpu::Use::ColorWrite, gpu::Use::ResolveSource);
        uses.texture(live_->color.Get(), gpu::Use::ColorWrite, gpu::Use::ResolveDest);
        uses.issue();
        list->ResolveSubresource(live_->color.Get(), 0u, msaa.color.Get(), 0u, live_->color->GetDesc().Format);
        uses.undo();
    }
    if (depth) {
        make_depth_resolve_pipeline();
        if (!msaa.depth_srv) {
            write_msaa_depth_view(msaa);
        }
        BarriersD3D12 uses{list};
        uses.texture(msaa.depth.Get(), gpu::Use::DepthWrite, gpu::Use::PixelRead);
        uses.issue();
        D3D12_CPU_DESCRIPTOR_HANDLE resolve_dsv = msaa.dsv_heap->GetCPUDescriptorHandleForHeapStart();
        resolve_dsv.ptr += device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
        const D3D12_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(live_->map.width),
                                      static_cast<float>(live_->map.height), 0.0f, 1.0f};
        const D3D12_RECT scissor{0, 0, static_cast<LONG>(live_->map.width),
                                 static_cast<LONG>(live_->map.height)};
        list->SetGraphicsRootSignature(s_blit_root_sig.Get());
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &scissor);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->OMSetRenderTargets(0, nullptr, FALSE, &resolve_dsv);
        list->SetPipelineState(depth_resolve_pso_.Get());
        srv_ring_.bind(list);
        list->SetGraphicsRootDescriptorTable(0, srv_ring_.gpu_at(msaa.depth_srv->index));
        list->DrawInstanced(3, 1, 0, 0);
        uses.undo();
    }
}

HRESULT create_draw_root_signature(
    ID3D12Device* device,
    ID3D12RootSignature** root_signature) noexcept {
    if (device == nullptr || root_signature == nullptr) {
        return E_INVALIDARG;
    }
    *root_signature = nullptr;

    // b0 view, b1 vertex material, b2 pixel material, b3 the draw's words; every texture (t0 space1) and sampler (s0
    // space1) as unbounded arrays from the heaps' starts (resource binding tier 2); t16 rows, t17 instances, t18 the
    // frame's texture lists.
    D3D12_DESCRIPTOR_RANGE tex_range{};
    tex_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    tex_range.NumDescriptors = UINT_MAX;
    tex_range.RegisterSpace = 1u;
    D3D12_DESCRIPTOR_RANGE samp_range{};
    samp_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
    samp_range.NumDescriptors = UINT_MAX;
    samp_range.RegisterSpace = 1u;

    D3D12_ROOT_PARAMETER params[9]{};
    for (UINT i = 0; i < 3u; ++i) {
        params[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[i].Descriptor.ShaderRegister = i;
        params[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    }
    params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[3].Constants.ShaderRegister = 3;
    params[3].Constants.Num32BitValues = gpu::kDrawRootWords;
    params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    params[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[4].DescriptorTable.NumDescriptorRanges = 1;
    params[4].DescriptorTable.pDescriptorRanges = &tex_range;
    params[4].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[5].DescriptorTable.NumDescriptorRanges = 1;
    params[5].DescriptorTable.pDescriptorRanges = &samp_range;
    params[5].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    for (UINT i = 0; i < 2u; ++i) {
        params[6u + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[6u + i].Descriptor.ShaderRegister = 16u + i;
        params[6u + i].ShaderVisibility = i == 0u ? D3D12_SHADER_VISIBILITY_ALL : D3D12_SHADER_VISIBILITY_VERTEX;
    }
    params[8].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    params[8].Descriptor.ShaderRegister = 18u;
    params[8].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC rsd{};
    rsd.NumParameters = 9;
    rsd.pParameters = params;
    rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    return core::make_root_signature(device, rsd, root_signature);
}

bool RendererD3D12::create_root_signature() {
    d3d_check(
        create_draw_root_signature(
            device_.Get(), root_signature_.ReleaseAndGetAddressOf()),
        "Create the root signature");
    return true;
}

// Each frame slot owns a sampler heap. Slots 0-7 hold its default table;
// dynamic tables are reclaimed only after that slot's submission fence.

D3D12_SAMPLER_DESC build_sampler_desc_from_key(
    const SamplerKey& key,
    const RenderConfig& cfg) noexcept {
    auto to_d3d_wrap = [](std::uint32_t wrap) -> D3D12_TEXTURE_ADDRESS_MODE {
        switch (wrap) {
        case 0:  return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        case 1:  return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        case 2:  return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
        default: return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        }
    };

    const float cfg_bias =
        static_cast<float>(std::clamp(cfg.texture_lod_bias, 0u, 8u)) * 0.5f;
    const unsigned anisotropy =
        std::clamp(cfg.anisotropic_filtering, 1u, 16u);
    const std::uint32_t wrap_s = key.filter & 3u;
    const std::uint32_t wrap_t = (key.filter >> 2u) & 3u;
    const bool mag_linear = (key.filter & 16u) != 0u;
    const std::uint32_t minf = (key.filter >> 5u) & 7u;
    const float lod_bias = key.lod_bias;
    const float min_lod = key.min_lod, max_lod = key.max_lod;

    // The minified filter (texture_sampler.h min_filter_code): 4 linear, plus 1 the nearest level or 2 between levels.
    const bool min_linear = (minf >= 4u);
    // 0 none, 1 point, 2 linear, 3 linear without anisotropy (make_sampler_key's arbitrary levels). Levels drawn by hand
    // take neither anisotropy nor the settings' bias (kSamplerAuthoredLevels).
    const bool authored = (key.filter & kSamplerAuthoredLevels) != 0u;
    const bool no_anisotropy = (minf & 0x3u) == 3u || authored;
    const unsigned mip_mode = (minf & 0x3u) == 3u ? 2u : minf & 0x3u;
    const D3D12_FILTER_TYPE ft_min = min_linear
        ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT;
    const D3D12_FILTER_TYPE ft_mag = mag_linear
        ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT;
    const D3D12_FILTER_TYPE ft_mip = (mip_mode == 2u)
        ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT;

    D3D12_SAMPLER_DESC desc{};
    const bool use_anisotropic =
        anisotropy > 1u && mip_mode != 0u && min_linear && mag_linear && !no_anisotropy;
    desc.Filter = use_anisotropic
        ? D3D12_FILTER_ANISOTROPIC
        : D3D12_ENCODE_BASIC_FILTER(
              ft_min, ft_mag, ft_mip, D3D12_FILTER_REDUCTION_TYPE_STANDARD);
    desc.AddressU = to_d3d_wrap(wrap_s);
    desc.AddressV = to_d3d_wrap(wrap_t);
    desc.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    desc.MipLODBias = std::clamp(lod_bias + (authored ? 0.0f : cfg_bias), D3D12_MIP_LOD_BIAS_MIN, D3D12_MIP_LOD_BIAS_MAX);
    desc.MaxAnisotropy = use_anisotropic ? anisotropy : 1u;
    desc.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    if (mip_mode == 0u) {
        desc.MinLOD = 0.0f;
        desc.MaxLOD = 0.0f;
    } else {
        desc.MinLOD = min_lod;
        desc.MaxLOD = (max_lod > min_lod) ? max_lod : min_lod;
    }
    return desc;
}

bool RendererD3D12::create_sampler_heap() {
    const RenderConfig cfg = get_render_config();
    sampler_heap_ = make_sampler_heap(cfg);
    sampler_config_ = sampler_config_key(cfg);
    sampler_slots_.reset();
    sampler_ready_ = true;
    return true;
}

Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> RendererD3D12::make_sampler_heap(const RenderConfig& cfg) {
    D3D12_DESCRIPTOR_HEAP_DESC dhd{};
    dhd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
    dhd.NumDescriptors = kSamplerHeapSlots;
    dhd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
    d3d_check(device_->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&heap)), "CreateDescriptorHeap Sampler");
    fill_sampler_heap(heap.Get(), cfg);
    return heap;
}

// Every slot a draw can be given holds the default sampler, so one no draw named reads it and the heap is defined from its creation.
void RendererD3D12::fill_sampler_heap(ID3D12DescriptorHeap* heap, const RenderConfig& cfg) {
    const unsigned anisotropy = std::clamp(cfg.anisotropic_filtering, 1u, 16u);
    D3D12_SAMPLER_DESC sd{};
    sd.Filter = anisotropy > 1u ? D3D12_FILTER_ANISOTROPIC : D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sd.AddressU = sd.AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sd.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sd.MipLODBias = static_cast<float>(std::clamp(cfg.texture_lod_bias, 0u, 8u)) * 0.5f;
    sd.MaxAnisotropy = anisotropy;
    sd.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    sd.MaxLOD = D3D12_FLOAT32_MAX;
    const UINT stride = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
    D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
    for (unsigned i = 0; i < kWrapSamplerSlot; ++i, h.ptr += stride) {
        device_->CreateSampler(&sd, h);
    }
    sd.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sd.MipLODBias = 0.0f;
    device_->CreateSampler(&sd, h);
    sd.AddressU = sd.AddressV = sd.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    for (const D3D12_FILTER filter : {D3D12_FILTER_MIN_MAG_MIP_POINT, D3D12_FILTER_MIN_MAG_MIP_LINEAR}) {
        h.ptr += stride;
        sd.Filter = filter;
        device_->CreateSampler(&sd, h);
    }
}

// Between frames, with nothing recorded (core::renew_samplers): when the settings change or fewer than
// kSamplerFrameRoom slots are free, a new heap beside the old one, which the frames in flight still read.
void RendererD3D12::reset_sampler_frame() {
    const RenderConfig cfg = get_render_config();
    const unsigned used = sampler_slots_.used();
    struct Samplers {
        RendererD3D12& renderer;
        const RenderConfig& cfg;
        // Descriptors only: no sampler objects of their own to count.
        [[nodiscard]] static std::size_t samplers_made() noexcept { return 0u; }
        void make_samplers(core::RetireRing& ring, unsigned slot, std::uint32_t, bool) {
            renderer.replace_sampler_heap(ring, slot, cfg);
        }
    } samplers{*this, cfg};
    bool restarted = false;
    if (core::renew_samplers(samplers, retire_ring_, frame_slot_,
                             {&sampler_slots_, sampler_config_, sampler_ready_, sampler_generation_}, sampler_config_key(cfg),
                             kWrapSamplerSlot, kSamplerFrameRoom, SIZE_MAX, &restarted) &&
        restarted && used + kSamplerFrameRoom > kWrapSamplerSlot) {
        std::fprintf(stderr, "[samplers] %u of %u slots made: a new heap beside the old one\n", used, kWrapSamplerSlot);
    }
}

// The old heap is destroyed once this slot's fence has passed: the frames in flight read it until then.
void RendererD3D12::replace_sampler_heap(core::RetireRing& ring, unsigned slot, const RenderConfig& cfg) {
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> old = std::move(sampler_heap_);
    sampler_heap_ = make_sampler_heap(cfg);
    if (old) {
        ring.retire(slot, std::move(old));
    }
    srv_ring_.set_sampler_heap(sampler_heap_.Get());
    srv_ring_.forget_bound();
    invalidate_draw_bindings();
}

void RendererD3D12::bind_draw_textures(gpu::Address lists) {
    if (mirrored_backend_ == nullptr) {
        throw std::runtime_error("[textures] a draw before the texture heap was made");
    }
    // One heap for the whole list: this binds it only on a list that has not got it (or after the heap was replaced).
    srv_ring_.bind(command_list_.Get());
    encoder_.set_texture_arrays(srv_ring_.texture_gpu_start(), sampler_heap_->GetGPUDescriptorHandleForHeapStart(), lists);
}

// The capture pipelines (root signature: SceneConversionShaderConstants, one SRV table, a static linear clamp sampler).
bool RendererD3D12::create_conversion_pipeline() {
    {
        D3D12_DESCRIPTOR_RANGE range{};
        range.RangeType          = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.NumDescriptors     = 1;
        range.BaseShaderRegister = 0;
        range.OffsetInDescriptorsFromTableStart = 0;

        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants.ShaderRegister = 0;
        params[0].Constants.RegisterSpace  = 0;
        params[0].Constants.Num32BitValues = kSceneConversionConstantCount;
        params[0].ShaderVisibility         = D3D12_SHADER_VISIBILITY_PIXEL;

        params[1].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable.NumDescriptorRanges = 1;
        params[1].DescriptorTable.pDescriptorRanges   = &range;
        params[1].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_STATIC_SAMPLER_DESC ss{};
        ss.Filter           = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        ss.AddressU = ss.AddressV = ss.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        ss.ShaderRegister   = 0;
        ss.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_ROOT_SIGNATURE_DESC rsd{};
        rsd.NumParameters     = 2;
        rsd.pParameters       = params;
        rsd.NumStaticSamplers = 1;
        rsd.pStaticSamplers   = &ss;

        ComPtr<ID3DBlob> blob, err;
        d3d_check(D3D12SerializeRootSignature(
            &rsd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err),
            "SerializeConvRS");
        d3d_check(device_->CreateRootSignature(
            0, blob->GetBufferPointer(), blob->GetBufferSize(),
            IID_PPV_ARGS(&s_conv_root_sig)),
            "CreateConvRS");
    }

    // PSO (fullscreen triangle, no depth, RGBA8 target).
    {
        const UtilityShaderBytes vs = utility_shader(UtilityShader::BlitVs);
        const UtilityShaderBytes ps = utility_shader(UtilityShader::SceneConversionPs);

        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = s_conv_root_sig.Get();
        pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask =
            D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode        = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode        = D3D12_CULL_MODE_NONE;
        pd.RasterizerState.DepthClipEnable = TRUE;
        pd.DepthStencilState.DepthEnable   = FALSE;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets      = 1;
        pd.RTVFormats[0]         = kSceneColorFormat;
        pd.SampleDesc.Count      = 1;
        d3d_check(core::utility_pipeline(device_.Get(), pd, &conv_pipeline_), "CreateConvPSO");
        pd.RTVFormats[0] = kSceneHdrColorFormat;
        d3d_check(core::utility_pipeline(device_.Get(), pd, &conv_pipeline_wide_), "CreateConvPSO wide");
        const UtilityShaderBytes filter = utility_shader(UtilityShader::DisplayFilterPs);
        pd.PS = {filter->GetBufferPointer(), filter->GetBufferSize()};
        pd.RTVFormats[0] = kSceneColorFormat;
        d3d_check(core::utility_pipeline(device_.Get(), pd, &display_filter_pipeline_), "CreateDisplayFilterPSO");
        pd.RTVFormats[0] = kSceneHdrColorFormat;
        d3d_check(core::utility_pipeline(device_.Get(), pd, &display_filter_pipeline_wide_), "CreateDisplayFilterPSO wide");
    }

    // CPU-only RTV slot reused after each conversion bind is recorded.
    {
        D3D12_DESCRIPTOR_HEAP_DESC dhd{};
        dhd.NumDescriptors = 1u;
        dhd.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        d3d_check(device_->CreateDescriptorHeap(
            &dhd, IID_PPV_ARGS(&conv_rtv_heap_)), "ConvRTV heap");
        conv_scratch_rtv_ =
            conv_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
        conv_scratch_rtv_slot_.reset();
    }

    refresh_scene_conversion_source_views();
    return true;
}

void RendererD3D12::refresh_scene_conversion_source_views() {
    if (!live_->color || !live_->depth) {
        throw std::runtime_error("scene target conversion source resource unavailable");
    }
    if (!live_->conv_table) {
        live_->conv_table = allocate_persistent_descriptors(2u);
    }
    release_conv_table(live_->conv_ring);
    write_scene_conversion_views(*live_->conv_table);
}

void RendererD3D12::retire_persistent(std::optional<DescriptorRing::Persistent>& table, unsigned count) {
    if (table) {
        retired_persistent_.push_back({*table, count, frame_index_ + kFramesInFlight + 1u});
        table.reset();
    }
}

DescriptorRing::Persistent RendererD3D12::fresh_persistent(unsigned count) {
    for (auto it = retired_persistent_.begin(); it != retired_persistent_.end(); ++it) {
        if (it->count == count && frame_index_ >= it->free_from) {
            const DescriptorRing::Persistent table = it->table;
            retired_persistent_.erase(it);
            return table;
        }
    }
    return allocate_persistent_descriptors(count);
}

void RendererD3D12::retire_resource(ComPtr<ID3D12Resource> resource) {
    if (!resource) {
        return;
    }
    // The video-memory log counts textures (device-local); buffers (rings, chunks, streams) are not counted.
    const std::uint64_t bytes =
        resource->GetDesc().Dimension == D3D12_RESOURCE_DIMENSION_BUFFER ? 0u : allocation_bytes(resource.Get());
    retire_ring_.retire(frame_slot_, std::move(resource), bytes, core::RetireRing::Release::Worker);
}

void RendererD3D12::retire_scene_set(SceneTargetSet& set, bool own_depth_view) {
    // std::addressof: ComPtr's operator& releases what it holds.
    for (ComPtr<ID3D12Resource>* resource : {std::addressof(set.color), std::addressof(set.depth),
                                             std::addressof(set.msaa.color), std::addressof(set.msaa.depth)}) {
        if (*resource) {
            retire_resource(std::move(*resource));
        }
        resource->Reset();
    }
    retire_persistent(set.conv_table, 2u);
    set.conv_color_index = set.conv_depth_index = DescriptorRing::kNoPersistent;
    if (own_depth_view) {
        retire_persistent(set.msaa.depth_srv, 1u);
    } else {
        set.msaa.depth_srv.reset();
    }
    release_conv_table(set.conv_ring);
}

// A set's views left a ring entry: free once the frames that could read it are done.
void RendererD3D12::release_conv_table(std::size_t& entry) {
    if (entry < conv_scene_tables_.size()) {
        conv_scene_tables_[entry].free_from = frame_index_ + kFramesInFlight + 1u;
    }
    entry = ~std::size_t{0};
}

void RendererD3D12::write_scene_conversion_views(const DescriptorRing::Persistent& table) {
    const UINT stride = device_->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Texture2D.MipLevels = 1u;
    view.Format = live_->color->GetDesc().Format;
    const D3D12_CPU_DESCRIPTOR_HANDLE color_cpu = srv_ring_.persistent_cpu(table.index);
    device_->CreateShaderResourceView(live_->color.Get(), &view, color_cpu);
    auto depth_cpu = color_cpu;
    depth_cpu.ptr += stride;
    view.Format = kSceneDepthSrvFormat;
    device_->CreateShaderResourceView(live_->depth.Get(), &view, depth_cpu);
    srv_ring_.commit(table, 2u);
    live_->conv_color_index = table.index;
    live_->conv_depth_index = table.index + 1u;
}

void RendererD3D12::apply_dynamic_resolution() {
    // 2D-only pictures and anything drawn before the scene take the whole target; the main set is bound here, or held by
    // the output scene's swap.
    if (target_pass_active_ || wide_live_ || layer2d_live_) {
        return;
    }
    if (output_scene_active_) {
        if (alt_scene_.extent == scene_extent_) {
            alt_scene_.map = alt_scene_.extent;
        }
    } else if (live_->extent == scene_extent_ && live_->map != live_->extent) {
        // Bound by the frame's walk (RenderCore::begin_walk_frame's bind_scene) once begin_frame has opened the list:
        // here, before its reset, the list is the last frame's, closed (a resize's 4380 debug-layer errors, id 547).
        live_->map = live_->extent;
        invalidate_draw_bindings();
    }
}

unsigned RendererD3D12::dynamic_resolution_floor() const {
    constexpr unsigned lowest = kResolutionSixteenths[kResolutionStepCount - 1u];
    if (!temporal_ || !temporal_mode() || scene_extent_.width == 0u) {
        return lowest;
    }
    const unsigned width = temporal_->smallest_render_width();
    if (width == 0u) {
        return lowest;
    }
    // The fewest sixteenths whose rectangle (rounded to the nearest pixel) is at least that wide.
    const unsigned sixteenths = static_cast<unsigned>(
        (static_cast<std::uint64_t>(width) * 16u + scene_extent_.width - 1u) / scene_extent_.width);
    return std::clamp(sixteenths, lowest, 16u);
}

void RendererD3D12::begin_scene_rectangle() {
    // The main scene target only, at the size the rectangle is taken from (a target pass, the output scene and the wide
    // scene are each their own size).
    if (output_scene_active_ || target_pass_active_ || wide_live_ || layer2d_live_ || live_->extent != scene_extent_) {
        return;
    }
    if (rectangle_frame_ != frame_index_) {
        // Once a scene picture: the governor takes the scene pictures' GPU time against the picture's budget.
        rectangle_frame_ = frame_index_;
        scene_rectangle_ = dynamic_resolution_.picture_step(
            get_render_config(), live_resolution_inputs(display_refresh_hz_), scene_extent_, dynamic_resolution_floor(),
            frame_gpu_.scene_ema_ms(), frame_index_, static_cast<std::size_t>(sampler_slots_.used()));
    }
    if (!(scene_rectangle_.width <= live_->extent.width && scene_rectangle_.height <= live_->extent.height) ||
        scene_rectangle_.empty() || live_->map == scene_rectangle_) {
        return;
    }
    live_->map = scene_rectangle_;
    invalidate_draw_bindings();
    bind_scene();
}

bool RendererD3D12::publish_scene_depth_copy(std::uint64_t key, TextureStore& textures) {
    const GpuPassScope pass{*this, GpuPass::FramePass};
    const FrameExtent extent = frame_pass_extent(live_->extent);
    if (extent.width == 0u || extent.height == 0u || live_->conv_depth_index == ~0u) {
        return false;
    }
    make_depth_copy_pipeline();
    // Its own key beside the colour captures' (channels in bits 48 and up, at most 4): freed with the texture's id.
    const std::uint64_t dest_key = static_cast<std::uint64_t>(static_cast<std::uint32_t>(key)) | (0xFFull << 48);
    FramePassTarget& dest = frame_pass_targets_[dest_key];
    if (!dest.texture || dest.width != extent.width || dest.height != extent.height) {
        if (dest.texture) {
            retire_resource(std::move(dest.texture));
        }
        dest = {};
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = extent.width;
        rd.Height = extent.height;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_R32_FLOAT;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        std::uint64_t allocation_bytes = 0u;
        if (FAILED(frame_pass_heap_.create(rd, gpu::Use::ColorWrite, nullptr, dest.texture, allocation_bytes))) {
            frame_pass_targets_.erase(dest_key);
            return false;
        }
        // Placed: undefined until written, which the draw below does whole.
        command_list_->DiscardResource(dest.texture.Get(), nullptr);
        dest.width = extent.width;
        dest.height = extent.height;
    } else {
        BarriersD3D12 back{command_list_.Get()};
        back.texture(dest.texture.Get(), gpu::Use::PixelRead, gpu::Use::ColorWrite);
        back.issue();
    }
    dest.rtv = allocate_conversion_rtv(dest.texture.Get());

    resolve_scene(true);
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(live_->depth.Get(), gpu::Use::DepthWrite, gpu::Use::PixelRead);
    uses.issue();
    command_list_->OMSetRenderTargets(1, &dest.rtv, FALSE, nullptr);
    bound_rt_aux_ = 0u;
    const D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
    const D3D12_RECT sci{0, 0, static_cast<LONG>(extent.width), static_cast<LONG>(extent.height)};
    command_list_->RSSetViewports(1, &vp);
    command_list_->RSSetScissorRects(1, &sci);
    command_list_->SetGraphicsRootSignature(s_conv_root_sig.Get());
    command_list_->SetPipelineState(depth_copy_pso_.Get());
    const FramePassGeometry sampling = frame_pass_geometry(extent.width, extent.height, live_->map);
    const SceneConversionShaderConstants constants =
        make_scene_conversion_constants(0u, sampling.src_x, sampling.src_y, sampling.step_x, sampling.step_y,
                                        static_cast<float>(live_->map.width), static_cast<float>(live_->map.height));
    command_list_->SetGraphicsRoot32BitConstants(0, kSceneConversionConstantCount, &constants, 0);
    srv_ring_.bind(command_list_.Get());
    command_list_->SetGraphicsRootDescriptorTable(1, srv_ring_.gpu_at(live_->conv_depth_index));
    command_list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    command_list_->DrawInstanced(3, 1, 0, 0);
    ++frame_passes_drawn_;
    uses.undo();
    BarriersD3D12 done{command_list_.Get()};
    done.texture(dest.texture.Get(), gpu::Use::ColorWrite, gpu::Use::PixelRead);
    done.issue();

    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    invalidate_draw_bindings();
    bind_scene();
    return publish_picture(key, extent.width, extent.height, dest.texture, 0u, textures);
}

bool RendererD3D12::can_trade_scene() const noexcept {
    return live_->color && !frame_generation_running() && !output_scene_active_ && !target_pass_active_ && live_->msaa.samples <= 1u &&
           !wide_live_ && !layer2d_live_;
}

// The game is given the picture whole: only where the frame is all of the scene target.
bool RendererD3D12::can_take_scene() const noexcept {
    return can_trade_scene() && live_->map == live_->extent;
}

bool RendererD3D12::take_scene(std::uint64_t key, gpu::TextureRef fresh, TextureStore& textures, gpu::TextureRef& released) {
    if (const auto it = pictures_.find(key); it != pictures_.end()) {
        released = it->second.viewed;
    }
    gpu::TextureRef picture = swap_scene_color(std::move(fresh));
    const FrameExtent size = frame_pass_extent(live_->map);
    return publish_picture(key, size.width, size.height, std::move(picture), 0u, textures);
}

void RendererD3D12::open_frame_for_pass(std::uint64_t color_key, std::uint8_t channels, std::uint64_t depth_key,
                                        TextureStore& textures) {
    if (live_->map != live_->extent) {
        // Dynamic resolution's rectangle: the pass reads pictures of the whole frame at the extent's size, as at the
        // whole render size (the game samples a picture whole).
        if (color_key != 0u) {
            FramePassRequest request{};
            request.key = color_key;
            request.channels = channels;
            (void)draw_frame_pass(request, textures);
        }
        if (depth_key != 0u) {
            (void)publish_scene_depth_copy(depth_key, textures);
        }
        frame_pass_color_key_ = 0u;  // nothing of the scene target's own is lent: close_frame_for_pass returns nothing
        frame_pass_depth_key_ = 0u;
        return;
    }
    resolve_scene(depth_key != 0u);
    BarriersD3D12 uses{command_list_.Get()};
    if (color_key != 0u) {
        uses.texture(live_->color.Get(), gpu::Use::ColorWrite, gpu::Use::PixelRead);
    }
    if (depth_key != 0u) {
        uses.texture(live_->depth.Get(), gpu::Use::DepthWrite, gpu::Use::PixelRead);
    }
    uses.issue();
    const FrameExtent size = frame_pass_extent(live_->map);
    if (color_key != 0u) {
        (void)publish_picture(color_key, size.width, size.height, live_->color, channels, textures);
    }
    if (depth_key != 0u) {
        (void)publish_picture(depth_key, size.width, size.height, live_->depth, 0u, textures);
    }
    frame_pass_color_key_ = color_key;
    frame_pass_depth_key_ = depth_key;
}

void RendererD3D12::close_frame_for_pass(TextureStore& textures) {
    BarriersD3D12 uses{command_list_.Get()};
    for (const auto& [resource, use, key] :
         {std::tuple{live_->color.Get(), gpu::Use::ColorWrite, frame_pass_color_key_},
          std::tuple{live_->depth.Get(), gpu::Use::DepthWrite, frame_pass_depth_key_}}) {
        if (key == 0u) {
            continue;
        }
        uses.texture(resource, gpu::Use::PixelRead, use);
        if (const auto it = pictures_.find(key); it != pictures_.end()) {
            textures.retire_view(it->second.view, std::move(it->second.viewed));
            pictures_.erase(it);
        }
    }
    uses.issue();
    frame_pass_color_key_ = 0u;
    frame_pass_depth_key_ = 0u;
    invalidate_draw_bindings();
}

gpu::TextureRef RendererD3D12::take_frame_picture(gpu::TextureRef fresh) {
    if (wide_live_) {
        end_wide_scene();
    }
    end_layer_2d();
    resolve_scene(false);
    return swap_scene_color(std::move(fresh));
}

gpu::TextureRef RendererD3D12::swap_scene_color(gpu::TextureRef fresh) {
    const GpuPassScope pass{*this, GpuPass::DisplayCopy};
    const D3D12_RESOURCE_DESC desc = live_->color->GetDesc();
    BarriersD3D12 uses{command_list_.Get()};
    std::erase_if(old_scene_targets_, [this](const OldSceneTarget& old) { return frame_index_ >= old.free_from; });
    if (fresh) {
        const D3D12_RESOURCE_DESC got = fresh->GetDesc();
        if (got.Width != desc.Width || got.Height != desc.Height || got.Format != desc.Format ||
            got.Flags != desc.Flags || got.SampleDesc.Count != 1u) {
            old_scene_targets_.push_back({std::move(fresh), frame_index_ + kFramesInFlight + 1u});
            fresh = nullptr;
        }
    }
    if (fresh) {
        // Released pictures are kept as shader resources.
        uses.texture(fresh.Get(), gpu::Use::PixelRead, gpu::Use::ColorWrite);
    } else {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_CLEAR_VALUE clear{};
        clear.Format = desc.Format;  // the wide scene's too
        clear.Color[3] = 1.0f;
        d3d_check(create_texture(device_.Get(), &heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                   gpu::Use::ColorWrite, &clear, IID_PPV_ARGS(&fresh)),
                  "Create scene target colour");
    }
    // The picture becomes an display picture: a shader resource, as presentation reads pictures.
    uses.texture(live_->color.Get(), gpu::Use::ColorWrite, gpu::Use::PixelRead);
    uses.issue();

    gpu::TextureRef picture = std::move(live_->color);
    live_->color = std::move(fresh);
    // RTVs are copied when recorded: the scene target's slot takes the new target now. Its conversion views, which the GPU reads
    // when it runs, go to a free table (a frame in flight still reads the one before; a set put aside keeps its own).
    if (live_->msaa.samples <= 1u) {
        device_->CreateRenderTargetView(live_->color.Get(), nullptr, live_->rtv);
    }
    release_conv_table(live_->conv_ring);
    std::size_t table = 0u;
    while (table < conv_scene_tables_.size() && frame_index_ < conv_scene_tables_[table].free_from) {
        ++table;
    }
    if (table == conv_scene_tables_.size()) {
        conv_scene_tables_.push_back({allocate_persistent_descriptors(2u)});
    }
    conv_scene_tables_[table].free_from = ~std::uint64_t{0};
    live_->conv_ring = table;
    write_scene_conversion_views(conv_scene_tables_[table].table);
    bind_scene();
    return picture;
}

void RendererD3D12::sync_post_process_settings() {
    if (!post_process_.ready()) {
        return;
    }
    const PostProcessSettings next = post_process_settings_from(get_render_config());
    const PostProcessSettings& current = post_process_.settings();
    if (next.aa != current.aa || next.smaa_quality != current.smaa_quality ||
        next.upscaler != current.upscaler || next.sharpness != current.sharpness) {
        post_process_.apply_settings(next, frame_index_, kFramesInFlight);
    }
}

void RendererD3D12::apply_window_size() {
    // A size or format change, between frames: its wait for the GPU is named apart from play's (gpu_drains.h).
    const gpu_drains::BetweenFrames between_frames;
    if (!device_ || !live_->color || output_scene_active_ || wide_live_ || layer2d_live_) {
        return;
    }
    // HDR output keeps the scene's light past white: the scene's targets in the wide format (float_scene_), the post
    // chain's pictures with them.
    const bool float_wanted = (hdr_active_ || test_wide_scene()) && post_process_.ready();
    const bool format_changes = float_wanted != float_scene_;
    // The 3D scene's target alone in that format for a denoiser that takes light; not where the scene is drawn in a wide
    // target of its own, whose camera writes ten bits (begin_wide_scene).
    const bool light_wanted = !float_wanted && denoiser_takes_light() && !scene_wide(get_render_config());
    const bool light_changes = light_wanted != light_scene_;
    // An edge drag resizes every frame: settle first, then re-create once.
    if (host_window::move_size_active.load(std::memory_order_acquire)) {
        return;
    }
    const RenderConfig render = get_render_config();
    // The picture's exact size on the screen, square pixels; the internal resolution and the scene follow from it.
    const auto aspect = galaxy::drawn_display_aspect();
    const galaxy::ContentViewport content = galaxy::fit_content_viewport(
        static_cast<int>(host_window::backbuffer_width), static_cast<int>(host_window::backbuffer_height),
        aspect ? aspect->content_aspect : galaxy::kDesignContentAspect);
    if (content.width <= 0 || content.height <= 0) {
        return;
    }
    content_output_ = FrameMap(static_cast<unsigned>(content.width), static_cast<unsigned>(content.height));
    const SceneExtents sizes = host_window::scene_extents(render, {content_output_.width, content_output_.height},
                                                          D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION);
    const FrameMap target(sizes.target.first, sizes.target.second);
    const FrameMap wanted(sizes.scene.first, sizes.scene.second);
    const unsigned samples = wanted_msaa_samples();
    const bool same_scene = wanted == scene_extent_ && samples == live_->msaa.samples && !format_changes && !light_changes;
    if (same_scene && target == upscale_output_) {
        return;
    }
    // The internal resolution and the scene are taken together or not at all: an upscaler never runs between sizes of two
    // settings.
    if (!scene_fits_memory(wanted, target, samples)) {
        if (GetTickCount64() >= window_size_refused_ms_) {
            window_size_refused_ms_ = GetTickCount64() + 10'000u;
            std::cerr << "[Renderer] " << wanted.width << "x" << wanted.height << " of " << target.width << "x" << target.height
                      << " exceeds the video-memory budget; staying at " << scene_extent_.width << "x" << scene_extent_.height
                      << " of " << upscale_output_.width << "x" << upscale_output_.height << '\n';
        }
        return;
    }
    if (same_scene) {
        // The scene keeps its size: the upscaler alone is made again (prepare_temporal_upscaler).
        if (!upscale_output_.empty()) {  // else the first one taken, the scene's own
            std::cout << "[Renderer] internal resolution of " << target.width << "x" << target.height << ", the scene still "
                      << wanted.width << "x" << wanted.height << '\n';
        }
        upscale_output_ = target;
        return;
    }
    // Between frames with nothing recording; the GPU must be done with the
    // old targets and every scaled copy destination before they go away.
    wait_for_gpu();
    frame_pass_targets_.clear();
    retire_ring_.release_all();
    const FrameMap previous = scene_extent_;
    if (format_changes) {
        // The post chain first: a format it cannot take leaves everything as it was.
        if (!post_process_.set_wide(float_wanted)) {
            return;
        }
        float_scene_ = float_wanted;
        // The output scene and the frame shown's pictures are made again in the new format when next asked for; the
        // game's own pictures of the frame (traded scene targets) are kept by the texture store and replaced as they
        // come back (swap_scene_color takes only its own format).
        if (alt_scene_.color) {
            alt_scene_.color.Reset();
            alt_scene_.depth.Reset();
            alt_scene_.map = alt_scene_.extent = FrameMap{};
            release_conv_table(alt_scene_.conv_ring);
        }
        std::cerr << "[hdr] scene " << (float_scene_ ? "float: light past white kept" : "10-bit") << '\n';
    }
    const bool light_before = std::exchange(light_scene_, light_wanted);
    if (!create_scene_targets(wanted)) {
        // The old targets stay; so does their format.
        light_scene_ = light_before;
        if (format_changes) {
            float_scene_ = !float_wanted;
            static_cast<void>(post_process_.set_wide(float_scene_));
        }
        return;
    }
    // Dynamic resolution starts again from the whole of the new size (apply_dynamic_resolution).
    live_->map = live_->extent = scene_extent_ = scene_rectangle_ = wanted;
    upscale_output_ = target;
    refresh_scene_conversion_source_views();
    invalidate_draw_bindings();
    std::cout << "[Renderer] internal resolution " << previous.width << "x" << previous.height << " -> "
              << live_->map.width << "x" << live_->map.height;
    if (live_->msaa.samples > 1u) {
        std::cout << " MSAA " << live_->msaa.samples << 'x';
    }
    if (target != wanted) {
        std::cout << " of " << target.width << "x" << target.height;
    }
    std::cout << '\n';
}

bool RendererD3D12::scene_fits_memory(const FrameMap& scene, const FrameMap& target, unsigned samples) const {
    std::uint64_t usage = 0u;
    std::uint64_t budget = 0u;
    if (!memory_.read_now(usage, budget)) {
        return true;
    }
    if (const std::uint64_t asked = galaxy::extensions::vram_budget_bytes(); asked != 0u) {
        budget = asked;
    }
    const auto extent = [](const FrameMap& m) { return Extent{m.width, m.height}; };
    PictureMemory now;
    now.scene = extent(scene_extent_);
    now.target = extent(upscale_output_.empty() ? scene_extent_ : upscale_output_);
    now.output = extent(content_output_);
    now.samples = live_->msaa.samples;
    now.color_bytes = float_scene_ ? 8u : 4u;
    now.depth_bytes = static_cast<unsigned>(kSceneDepthBytes);
    now.temporal = temporal_ != nullptr;
    now.spatial = get_render_config().upscaler == 1u;
    now.tracer_held = static_cast<double>(g_rt_scaled_bytes.load(std::memory_order_relaxed));
    now.tracer_pixels = static_cast<double>(g_rt_scaled_pixels.load(std::memory_order_relaxed));
    PictureMemory then = now;
    then.scene = extent(scene);
    then.target = extent(target);
    then.samples = samples;
    then.temporal = temporal_mode();
    return picture_fits(now, then, usage, budget);
}

void RendererD3D12::probe_occlusion() {
    if (!swap_chain_ || !occluded_.load(std::memory_order_relaxed)) {
        return;
    }
    // A test present draws nothing and moves no buffer: S_OK once the window shows, DXGI_STATUS_OCCLUDED while it does not.
    const HRESULT hr = swap_chain_->Present(0u, DXGI_PRESENT_TEST);
    if (hr != DXGI_STATUS_OCCLUDED) {
        occluded_.store(false, std::memory_order_relaxed);
    }
}

bool RendererD3D12::video_memory(std::uint64_t& usage, std::uint64_t& budget) const noexcept {
    return memory_.read(usage, budget);
}

void RendererD3D12::make_depth_resolve_pipeline() {
    if (depth_resolve_pso_) {
        return;
    }
    const UtilityShaderBytes vs = utility_shader(UtilityShader::BlitVs);
    const UtilityShaderBytes ps = utility_shader(UtilityShader::DepthResolvePs);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = s_blit_root_sig.Get();
    pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pd.SampleMask = UINT_MAX;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.DepthStencilState.DepthEnable = TRUE;
    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 0;
    pd.DSVFormat = kSceneDepthFormat;
    pd.SampleDesc.Count = 1;
    d3d_check(core::utility_pipeline(device_.Get(), pd, &depth_resolve_pso_),
              "depth resolve PSO");
}

void RendererD3D12::make_depth_copy_pipeline() {
    if (depth_copy_pso_) {
        return;
    }
    const UtilityShaderBytes vs = utility_shader(UtilityShader::BlitVs);
    const UtilityShaderBytes ps = utility_shader(UtilityShader::DepthCopyPs);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = s_conv_root_sig.Get();
    pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.SampleMask = UINT_MAX;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = DXGI_FORMAT_R32_FLOAT;
    pd.SampleDesc.Count = 1;
    d3d_check(core::utility_pipeline(device_.Get(), pd, &depth_copy_pso_), "depth copy PSO");
}

void RendererD3D12::prepare_utility_pipelines() {
    const unsigned max_samples = msaa_max_samples();
    // The texture targets' format at a sample count the scene's formats take may still be one the device does not
    // draw: asked, not assumed (CreateGraphicsPipelineState would fail and the clear's check throws).
    const auto target_takes = [&](unsigned samples) {
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS levels{kTargetColorFormat, samples,
                                                             D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE, 0u};
        return samples == 1u ||
               (SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &levels, sizeof(levels))) &&
                levels.NumQualityLevels > 0u);
    };
    for (std::uint8_t variant = 0u; variant < kSceneVariantCount; ++variant) {
        const unsigned samples = 1u << (variant & kSceneVariantSamplesMask);
        if (samples > max_samples || ((variant & kSceneVariantTarget) != 0u && !target_takes(samples))) {
            continue;
        }
    }
    (void)layer_start_pair_pipeline();
    for (unsigned samples = 1u; samples <= max_samples; samples *= 2u) {
        if (samples > 1u) {
            (void)layer_pipeline(false, samples);
            (void)layer_pipeline(false, 1u);
        }
        (void)layer_pipeline(true, samples);
    }
    make_depth_resolve_pipeline();
    make_depth_copy_pipeline();
}

bool RendererD3D12::initialize(int window_width, int window_height, const FrameMap& frame) {
    live_->map   = frame;
    live_->extent = scene_extent_ = scene_rectangle_ = frame;
    frame_slot_ = 0;
    frame_index_ = 0;
    fence_values_.fill(0);
    timestamp_pending_.fill(false);
    window_shown_ = false;
    if (window_ != nullptr) {
        window_shown_ = true;
    } else {
        const host_window::OpenedWindow opened =
            host_window::open_game_window(*window_owner_, window_width, window_height);
        if (opened.window == nullptr) {
            return false;
        }
        window_ = opened.window;
        window_shown_ = opened.shown;
    }

    // --gpu-validation: 1 enables the D3D12 debug layer, 2 also GPU-based validation.
    const unsigned d3d_debug_level = ::galaxy::launch_args().gpu_validation;
    using CreateFactory2 = HRESULT(WINAPI*)(UINT, REFIID, void**);
    const auto create_factory2 = ::galaxy::win::system_function<CreateFactory2>(L"dxgi.dll", "CreateDXGIFactory2");
    // The runtime the device comes from: the Agility SDK's by its factory, else Windows' own. The debug layer and
    // the removal data are asked of the same one.
    const ComPtr<ID3D12DeviceFactory> agility = agility_device_factory();
    std::fprintf(stderr, "[d3d12] runtime: %s\n",
                 agility ? "the Agility SDK's from D3D12\\ (device factory)" : "Windows' own (D3D12\\ missing or not accepted)");
    const auto configuration = [&](REFCLSID which, REFIID riid, void** out) {
        return agility ? agility->GetConfigurationInterface(which, riid, out) : D3D12GetDebugInterface(riid, out);
    };
    bool debug_layer_on = false;
    try {
        // Windows without Direct3D 12 (Windows 7: no d3d12.dll, no CreateDXGIFactory2): no card runs this renderer,
        // said before any of its calls (d3d12.dll is delay-loaded, CMakeLists.txt nebula_host_delay_loads), and the
        // start goes on with the next renderer (host_main.cpp start_again_on_another_renderer).
        if (::galaxy::win::system_module(L"d3d12.dll") == nullptr || create_factory2 == nullptr) {
            if (::galaxy::launch_args().software_device) {
                const std::string missing = software_device_missing_line(RendererKind::kD3D12);
                std::cout << missing << '\n';
                throw std::runtime_error(missing.substr(std::string("[gpu] ").size()));
            }
            if (!same_card_only_) note_no_device();
            throw std::runtime_error("Windows has no Direct3D 12 (d3d12.dll or CreateDXGIFactory2 is missing)");
        }
        if (d3d_debug_level >= 1) {
            ComPtr<ID3D12Debug> d;
            if (SUCCEEDED(configuration(kClsidDebug, IID_PPV_ARGS(&d)))) {
                d->EnableDebugLayer();
                debug_layer_on = true;
                if (d3d_debug_level >= 2) {
                    ComPtr<ID3D12Debug1> d1;
                    if (SUCCEEDED(d.As(&d1))) {
                        d1->SetEnableGPUBasedValidation(TRUE);
                    }
                }
            }
        }
        // Whether the debug layer is really on (the validate lane of the gate reads this line, as it reads Direct3D 11's and
        // Vulkan's: it is off when the layer is not installed).
        std::cout << "[gpu] d3d12 debug-layer=" << (debug_layer_on ? 1 : 0) << '\n';
        // --diagnostics device-faults: the removal data dump_device_removal prints (auto-breadcrumbs, page-fault
        // allocations, breadcrumb contexts), asked for before the device exists. Otherwise the system's choice.
        if (::galaxy::diagnosing(::galaxy::kDiagnoseDeviceFaults)) {
            ComPtr<ID3D12DeviceRemovedExtendedDataSettings1> dred;
            if (SUCCEEDED(configuration(kClsidRemovedData, IID_PPV_ARGS(&dred)))) {
                dred->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
                dred->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
                dred->SetBreadcrumbContextEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
            } else {
                ComPtr<ID3D12DeviceRemovedExtendedDataSettings> basic;
                if (SUCCEEDED(configuration(kClsidRemovedData, IID_PPV_ARGS(&basic)))) {
                    basic->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
                    basic->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
                }
            }
        }
        boot_step("window and display");
        UINT flags = 0;
        if (d3d_debug_level >= 1) {
            flags |= DXGI_CREATE_FACTORY_DEBUG;
        }
        ComPtr<IDXGIFactory4> factory;
        const auto factory_from = std::chrono::steady_clock::now();
        d3d_check(create_factory2(flags, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
        boot_part("dxgi factory", factory_from);

        // Every hardware adapter is tried in preference order and the first that
        // creates a D3D12 device is kept (entry zero may not). Legacy enumeration
        // covers systems without IDXGIFactory6 or a failed preferred enumeration.
        // A software adapter is selected only by the start check (launch_args.h start_check), on a computer without a
        // graphics card, or by --software-device, which takes no other (renderer_choice.h adapter_allowed).
        ComPtr<IDXGIAdapter1> adapter;
        DXGI_ADAPTER_DESC1 adapter_desc{};
        std::string refused;  // the last adapter passed over for what the renderer needs, and why
        auto try_adapter = [&](IDXGIAdapter1* candidate) {
            DXGI_ADAPTER_DESC1 description{};
            if (candidate == nullptr ||
                FAILED(candidate->GetDesc1(&description)) ||
                !adapter_allowed((description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0u, ::galaxy::launch_args().software_device,
                                 ::galaxy::launch_args().start_check != 0u) ||
                (same_card_only_ && (description.AdapterLuid.LowPart != card_.LowPart ||
                                     description.AdapterLuid.HighPart != card_.HighPart))) {
                return false;
            }
            ComPtr<ID3D12Device> candidate_device;
            const auto device_from = std::chrono::steady_clock::now();
            const HRESULT made = agility ? agility->CreateDevice(candidate, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&candidate_device))
                                         : D3D12CreateDevice(candidate, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&candidate_device));
            boot_part("create device", device_from);
            if (FAILED(made)) {
                return false;
            }
            // What no draw runs without (d3d12_refusal: resource binding tier 2, shader model 6.0); the renderer check
            // judges every card by the same rule. An adapter without it is passed over, so the next one can be taken.
            D3D12Facts facts;
            facts.device = true;
            D3D12_FEATURE_DATA_D3D12_OPTIONS options{};
            if (SUCCEEDED(candidate_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options)))) {
                facts.binding_tier = static_cast<unsigned>(options.ResourceBindingTier);
            }
            D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_0};
            if (SUCCEEDED(candidate_device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model)))) {
                facts.shader_model = static_cast<unsigned>(model.HighestShaderModel);
            }
            if (const RendererRefusal refusal = d3d12_refusal(facts); refusal != RendererRefusal::kNone) {
                refused = narrow_utf8(description.Description) + ": " + refusal_reason(refusal);
                std::cout << "[gpu] passed over " << refused << '\n';
                return false;
            }
            adapter = candidate;
            adapter_desc = description;
            device_ = std::move(candidate_device);
            if (agility) {
                d3d_check(device_->SetPrivateDataInterface(core::kDeviceFactory, agility.Get()), "Keep the device's factory");
            }
            g_removal_told = false;
            return true;
        };
        // The GPU chosen in the settings (config.ini gpu) comes first, whatever Windows' GPU preference
        // says; that preference orders only the automatic choice below, which also covers a chosen GPU
        // that is missing or cannot create a device. Windows can list a GPU twice (a virtual display
        // adds an entry); searching in the automatic order takes the entry Windows prefers.
        ComPtr<IDXGIFactory6> preferred_factory;
        const bool preference_order = SUCCEEDED(factory.As(&preferred_factory));
        const auto enumerate = [&](UINT index, ComPtr<IDXGIAdapter1>& candidate) {
            return preference_order
                ? preferred_factory->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&candidate))
                : factory->EnumAdapters1(index, &candidate);
        };
        const std::string chosen_gpu = get_render_config().gpu.data();
        // DLSS: Streamline, for an NVIDIA RTX GPU only (DLSS runs on nothing else), whenever it is installed, so DLSS
        // can be chosen in the settings without a restart. It must run before the queue and the swap chain exist (its
        // proxies make them); the device is handed to it after. It starts beside the device's creation for the GPU
        // the choice below takes (the chosen one, else the first in Windows' order), and after it when another is
        // taken in the end. Elsewhere it never loads, which spares a second of the start on a laptop.
        const auto rtx = [](const DXGI_ADAPTER_DESC1& description) {
            return description.VendorId == 0x10DEu && std::wcsstr(description.Description, L"RTX") != nullptr;
        };
        bool expect_rtx = false;
        const auto adapters_from = std::chrono::steady_clock::now();
        {
            // Every hardware adapter, in Windows' order, for the System page's GRAPHICS CARD choice.
            std::vector<GpuChoice> choices;
            bool first = true;
            bool settled = false;
            for (UINT index = 0u;; ++index) {
                ComPtr<IDXGIAdapter1> candidate;
                DXGI_ADAPTER_DESC1 description{};
                if (FAILED(enumerate(index, candidate))) {
                    break;
                }
                if (FAILED(candidate->GetDesc1(&description)) || (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0u) {
                    continue;
                }
                const std::string identity = gpu_identity(description.VendorId, description.DeviceId, description.SubSysId);
                std::array<char, 128> name{};
                copy_adapter_description(description, name);
                choices.push_back(GpuChoice{identity, name.data()});
                const bool chosen = !chosen_gpu.empty() && identity == chosen_gpu;
                if (!settled && (chosen || first)) {
                    expect_rtx = rtx(description);
                }
                first = false;
                settled = settled || chosen;
            }
            record_gpu_choices(std::move(choices));
        }
        boot_part("list adapters", adapters_from);
        // --software-device: no card is used, so no card's DLSS starts.
        if (::galaxy::launch_args().software_device) {
            expect_rtx = false;
        }
        // DLSS Frame Generation's plugins load only when the game starts with it chosen (streamline_plugins.h).
        const bool frame_generation = streamline_plugins::wants_dlss_g(get_render_config().frame_generation);
        std::thread streamline_start;
        if (expect_rtx) {
            streamline_start = std::thread([frame_generation] {
                (void)streamline::startup(streamline::default_directory(), frame_generation);
            });
        }
        if (!chosen_gpu.empty()) {
            for (UINT index = 0u;; ++index) {
                ComPtr<IDXGIAdapter1> candidate;
                if (FAILED(enumerate(index, candidate))) {
                    break;
                }
                DXGI_ADAPTER_DESC1 description{};
                if (SUCCEEDED(candidate->GetDesc1(&description)) &&
                    gpu_identity(description.VendorId, description.DeviceId, description.SubSysId) == chosen_gpu &&
                    try_adapter(candidate.Get())) {
                    break;
                }
            }
            std::cout << "[gpu] chosen " << chosen_gpu
                      << (adapter ? " in use" : " not present or unusable; choosing automatically") << '\n';
        }
        if (!adapter && preference_order) {
            for (UINT index = 0u;; ++index) {
                ComPtr<IDXGIAdapter1> candidate;
                const HRESULT result = preferred_factory->EnumAdapterByGpuPreference(
                    index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                    IID_PPV_ARGS(&candidate));
                if (result == DXGI_ERROR_NOT_FOUND) {
                    break;
                }
                if (FAILED(result)) {
                    break;
                }
                if (try_adapter(candidate.Get())) {
                    break;
                }
            }
        }
        if (!adapter) {
            for (UINT index = 0u;; ++index) {
                ComPtr<IDXGIAdapter1> candidate;
                const HRESULT result = factory->EnumAdapters1(index, &candidate);
                if (result == DXGI_ERROR_NOT_FOUND) {
                    break;
                }
                if (FAILED(result)) {
                    break;
                }
                if (try_adapter(candidate.Get())) {
                    break;
                }
            }
        }
        if (streamline_start.joinable()) {
            const auto join_from = std::chrono::steady_clock::now();
            streamline_start.join();
            boot_part("wait for streamline", join_from);
        }
        if (!adapter || !device_) {
            if (::galaxy::launch_args().software_device) {
                // Said at the start, and no other renderer is tried in its place.
                const std::string missing = software_device_missing_line(RendererKind::kD3D12);
                std::cout << missing << '\n';
                throw std::runtime_error(missing.substr(std::string("[gpu] ").size()));
            }
            if (!same_card_only_) note_no_device();
            throw std::runtime_error(refused.empty() ? std::string("No hardware D3D12 adapter supports feature level 11_0")
                                                     : "No hardware D3D12 adapter can run the renderer (" + refused + ")");
        }
        if (!expect_rtx && rtx(adapter_desc)) {
            (void)streamline::startup(streamline::default_directory(), frame_generation);
        }
        boot_step("device and streamline");
        card_ = adapter_desc.AdapterLuid;
        // Published after every failure path, for adapter_is_unified_memory().
        g_selected_adapter_desc = adapter_desc;
        g_selected_adapter_valid = true;
        host_window::rtx_adapter.store(adapter_desc.VendorId == 0x10DEu &&
                                       std::wcsstr(adapter_desc.Description, L"RTX") != nullptr,
                                       std::memory_order_relaxed);
        memory_.attach(adapter.Get());
        {
            const std::string narrow = narrow_utf8(adapter_desc.Description);
            const bool is_software =
                (adapter_desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
            std::cout << "[gpu] adapter=\"" << narrow << "\""
                      << " vram-mb="
                      << (adapter_desc.DedicatedVideoMemory / (1024 * 1024))
                      // On integrated graphics vram-mb is a fixed compatibility value and the budget is shared-mb
                      // (capped by the OS at half of host RAM): a dedicated figure far below shared means unified memory.
                      << " shared-mb="
                      << (adapter_desc.SharedSystemMemory / (1024 * 1024))
                      << " host-ram-mb=" << host_ram_mb()
                      << " software=" << (is_software ? 1 : 0)
                      << " vendor=0x" << std::hex << adapter_desc.VendorId
                      << " device=0x" << adapter_desc.DeviceId << std::dec
                      << '\n';
            char gpu[640]{};
            std::snprintf(gpu, sizeof(gpu), "\"%s\" vram-mb=%llu vendor=0x%04X device=0x%04X", narrow.c_str(),
                          static_cast<unsigned long long>(adapter_desc.DedicatedVideoMemory / (1024 * 1024)),
                          static_cast<unsigned>(adapter_desc.VendorId), static_cast<unsigned>(adapter_desc.DeviceId));
            galaxy::crash_notes::set(galaxy::crash_notes::Fixed::Gpu, gpu);
        }

        // With the debug layer: ERROR/CORRUPTION messages go to stderr as they are produced.
        // A driver fail-fast (STATUS_STACK_BUFFER_OVERRUN in the UMD) ends the process before
        // the stored messages could be dumped at device removal.
        if (d3d_debug_level >= 1) {
            ComPtr<ID3D12InfoQueue1> iq1;
            if (SUCCEEDED(device_->QueryInterface(IID_PPV_ARGS(&iq1)))) {
                DWORD cookie = 0;
                iq1->RegisterMessageCallback(
                    [](D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity,
                       D3D12_MESSAGE_ID id, LPCSTR description, void*) {
                        if (s_listing_live_objects) {
                            std::cerr << "[D3D12-LIVE-OBJECT] " << description << '\n';
                            return;
                        }
                        if (severity == D3D12_MESSAGE_SEVERITY_ERROR ||
                            severity == D3D12_MESSAGE_SEVERITY_CORRUPTION) {
                            // The callback runs inside the call the message is about: the executable's return addresses
                            // name it (llvm-symbolizer --obj=Nebula.exe --relative-address).
                            void* frames[24]{};
                            const USHORT count = CaptureStackBackTrace(1u, 24u, frames, nullptr);
                            const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
                            std::cerr << "[D3D12-LIVE-ERR] id " << static_cast<int>(id) << ": " << description << " | at";
                            for (USHORT i = 0; i < count; ++i) {
                                HMODULE module = nullptr;
                                if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                                       static_cast<LPCWSTR>(frames[i]), &module) &&
                                    reinterpret_cast<std::uintptr_t>(module) == base) {
                                    std::cerr << " 0x" << std::hex << (reinterpret_cast<std::uintptr_t>(frames[i]) - base) << std::dec;
                                }
                            }
                            std::cerr << '\n';
                            std::cerr.flush();
                        }
                    },
                    D3D12_MESSAGE_CALLBACK_FLAG_NONE,
                    nullptr,
                    &cookie);
            }
        }

        D3D_FEATURE_LEVEL requested_feature_levels[] = {
            D3D_FEATURE_LEVEL_12_1,
            D3D_FEATURE_LEVEL_12_0,
            D3D_FEATURE_LEVEL_11_1,
            D3D_FEATURE_LEVEL_11_0,
        };
        D3D12_FEATURE_DATA_FEATURE_LEVELS feature_levels{};
        feature_levels.NumFeatureLevels =
            static_cast<UINT>(std::size(requested_feature_levels));
        feature_levels.pFeatureLevelsRequested = requested_feature_levels;
        feature_levels.MaxSupportedFeatureLevel = D3D_FEATURE_LEVEL_11_0;
        if (FAILED(device_->CheckFeatureSupport(
                D3D12_FEATURE_FEATURE_LEVELS,
                &feature_levels,
                sizeof(feature_levels)))) {
            feature_levels.MaxSupportedFeatureLevel = D3D_FEATURE_LEVEL_11_0;
        }
        {
            // Enhanced barriers when the runtime and the driver have them (OPTIONS12), legacy transitions otherwise.
            D3D12_FEATURE_DATA_D3D12_OPTIONS12 options12{};
            if (SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS12, &options12, sizeof(options12))) &&
                options12.EnhancedBarriersSupported && SUCCEEDED(device_.As(&barrier_device_))) {
                BarrierPath::device = barrier_device_.Get();
            } else {
                barrier_device_.Reset();
                BarrierPath::device = nullptr;
            }
            std::cerr << "[d3d12] barriers: " << (BarrierPath::enhanced() ? "enhanced" : "legacy") << '\n';
        }
        {
            // The GPU shares the system's memory (D3D12's own answer: UMA).
            D3D12_FEATURE_DATA_ARCHITECTURE1 architecture{};
            set_device_unified_memory(
                SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE1, &architecture, sizeof(architecture))) &&
                architecture.UMA != FALSE);
            std::array<char, 128> description{};
            copy_adapter_description(adapter_desc, description);
            record_render_adapter(description.data(), adapter_desc.VendorId, adapter_desc.DeviceId,
                                  adapter_desc.SubSysId);
            record_render_driver(dxgi_driver_version(adapter.Get()));
        }
#if defined(NEBULA_RT_HOST)
        {
            // What the tracer needs of the device (rt/rt_caps.h), from what the device says: inline ray queries (DXR 1.1 with
            // the shader model its shaders are compiled for, 6.5) and every texture in one table (resource binding tier 3).
            // Ray tracing starts later (RenderCore::rt_start) and only if the config.ini flag is on and rt_capable().
            ComPtr<ID3D12Device5> device5;
            D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5{};
            const bool dxr = SUCCEEDED(device_.As(&device5)) &&
                             SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options5, sizeof(options5))) &&
                             options5.RaytracingTier != D3D12_RAYTRACING_TIER_NOT_SUPPORTED;
            D3D12_FEATURE_DATA_SHADER_MODEL shader_model{D3D_SHADER_MODEL_6_5};
            D3D12_FEATURE_DATA_D3D12_OPTIONS options{};
            RtCaps rt{};
            rt.acceleration_structures = dxr;
            rt.ray_queries = dxr && options5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1 &&
                             SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shader_model, sizeof(shader_model))) &&
                             shader_model.HighestShaderModel >= D3D_SHADER_MODEL_6_5;
            rt.bindless = SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options))) &&
                          options.ResourceBindingTier >= D3D12_RESOURCE_BINDING_TIER_3 &&
                          options.TypedUAVLoadAdditionalFormats != FALSE;  // rt_reactive.hlsl reads the 8-bit mask it writes
            rt.micromaps = dxr && static_cast<int>(options5.RaytracingTier) >= 12;  // D3D12_RAYTRACING_TIER_1_2
            D3D12_FEATURE_DATA_ARCHITECTURE1 architecture{};
            rt.unified_memory = SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE1, &architecture, sizeof(architecture))) &&
                                architecture.UMA != FALSE;
            rt.shaders = rt_shaders_present();
            rt.enabled = true;  // Direct3D 12 enables nothing per device
            rt::set_rt_wanted(get_render_config().ray_tracing_enabled);
            set_rt_caps(rt);
            set_ray_tracing_offered(rt_capable(rt));
            log_rt_caps("d3d12", rt, get_render_config().ray_tracing_enabled);
        }
#endif
        RenderFeatureCaps caps{};
        caps.d3d12_device_created = true;
        caps.d3d_feature_level =
            static_cast<unsigned>(feature_levels.MaxSupportedFeatureLevel);
        caps.adapter_vendor_id = adapter_desc.VendorId;
        caps.adapter_device_id = adapter_desc.DeviceId;
        caps.adapter_subsys_id = adapter_desc.SubSysId;
        caps.adapter_revision = adapter_desc.Revision;
        caps.adapter_luid_low =
            static_cast<std::uint32_t>(adapter_desc.AdapterLuid.LowPart);
        caps.adapter_luid_high =
            static_cast<std::uint32_t>(adapter_desc.AdapterLuid.HighPart);
        copy_adapter_description(adapter_desc, caps.adapter_description);
        const bool dlss_ready = streamline::active() &&
                                streamline::attach_device(device_.Get(), adapter_desc.AdapterLuid);
        boot_step("streamline device");
        caps.streamline_bridge_built = kStreamlineBuilt;
        caps.msaa = make_render_feature_status(
            true,
            msaa_max_samples() > 1u,
            true,
            true,
            msaa_max_samples() > 1u ? "scene target targets multisampled; off with DLSS or FSR 3"
                                    : "the GPU has no multisampled scene target formats");
        caps.msaa_max_samples = std::max(msaa_max_samples(), 1u);
        caps.hdr_output = make_render_feature_status(true, true, true, true, "HDR10 to a display in HDR");
        caps.ten_bit_output = make_render_feature_status(true, true, true, true, "10-bit SDR swap chain, 8-bit where refused");
        caps.taa = make_render_feature_status(
            false,
            false,
            false,
            false,
            "motion vectors, jitter, and history resources are not built");
        caps.streamline = make_render_feature_status(
            caps.streamline_bridge_built,
            streamline::active(),
            streamline::active(),
            false,
            !caps.streamline_bridge_built ? "NVIDIA Streamline bridge is not built into this runtime"
            : streamline::active()        ? "NVIDIA Streamline is running"
                                          : "NVIDIA Streamline is not installed or not signed");
        caps.reflex = make_render_feature_status(
            caps.streamline_bridge_built,
            streamline::latency_ready(),
            streamline::latency_ready(),
            streamline::latency_ready(),
            streamline::latency_ready() ? "NVIDIA Reflex is running (Off, On or On + Boost)"
                                        : "NVIDIA Reflex needs Streamline's Reflex and PCL on an NVIDIA GPU");
        {
            // Without Reflex, the adapter's own vendor's low latency: AMD Anti-Lag 2 or Intel XeLL (render/vendor_latency.h),
            // on the device itself, not Streamline's proxy.
            const bool reflex = streamline::latency_ready();
            const bool vendor = !reflex && vendor_latency::attach_d3d12(device_.Get(), adapter_desc.VendorId);
            if (vendor) {
                galaxy::input::install_input_sampled(&vendor_latency::input_sampled);
            }
            caps.low_latency = make_render_feature_status(true, vendor, vendor, vendor, vendor_latency::status_text(reflex));
            caps.low_latency_vendor = static_cast<std::uint8_t>(vendor_latency::vendor());
        }
        caps.dlss_super_resolution = make_render_feature_status(
            caps.streamline_bridge_built,
            dlss_ready,
            dlss_ready,
            dlss_ready,
            dlss_ready ? "DLSS super resolution is available" : "DLSS needs Streamline and an NVIDIA RTX GPU");
        caps.dlss_frame_generation = make_render_feature_status(
            false,
            false,
            false,
            false,
            "DLFG requires Streamline, Reflex, motion vectors, and UI tagging");
        set_render_feature_caps(caps);

        D3D12_COMMAND_QUEUE_DESC qd{}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        // Streamline tracks queues through its device proxy.
        d3d_check(streamline::queue_device(device_.Get())->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue_)),
                  "CreateCommandQueue");
        {
            galaxy::xr::Graphics graphics;  // what svc.xr's start holds the headset's runtime against
            graphics.api = galaxy::xr::Api::D3D12;
            graphics.device = device_.Get();
            graphics.queue = queue_.Get();
            galaxy::xr::set_device(graphics);
        }
        d3d_check(
            queue_->GetTimestampFrequency(&timestamp_frequency_),
            "GetTimestampFrequency");
        QueryPerformanceFrequency(&qpc_frequency_);

        if (true) {
            D3D12_QUERY_HEAP_DESC qhd{};
            qhd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
            qhd.Count = kFramesInFlight * 2u;
            d3d_check(
                device_->CreateQueryHeap(
                    &qhd, IID_PPV_ARGS(&timestamp_query_heap_)),
                "Create timestamp query heap");

            D3D12_HEAP_PROPERTIES hp{};
            hp.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC rd{};
            rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            rd.Width =
                kFramesInFlight * 2u * sizeof(std::uint64_t);
            rd.Height = 1;
            rd.DepthOrArraySize = 1;
            rd.MipLevels = 1;
            rd.SampleDesc.Count = 1;
            rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            d3d_check(
                device_->CreateCommittedResource(
                    &hp, D3D12_HEAP_FLAG_NONE, &rd,
                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                    IID_PPV_ARGS(&timestamp_readback_)),
                "Create timestamp readback");
            const bool passes = ::galaxy::diagnosing(::galaxy::kDiagnoseGpuPasses);
            diagnostic_passes_ = passes;
            if (passes) {
                qhd.Count = kFramesInFlight * kGpuPassSlots;
                d3d_check(device_->CreateQueryHeap(&qhd, IID_PPV_ARGS(&pass_query_heap_)), "Create pass query heap");
                rd.Width = kFramesInFlight * kGpuPassSlots * sizeof(std::uint64_t);
                d3d_check(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                           D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                           IID_PPV_ARGS(&pass_readback_)),
                          "Create pass readback");
                D3D12_QUERY_HEAP_DESC sqd{};
                sqd.Type = D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS;
                sqd.Count = kFramesInFlight;
                d3d_check(device_->CreateQueryHeap(&sqd, IID_PPV_ARGS(&stats_query_heap_)),
                          "Create statistics query heap");
                rd.Width = kFramesInFlight * sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS);
                d3d_check(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                           D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                           IID_PPV_ARGS(&stats_readback_)),
                          "Create statistics readback");
            }
        }

        dxgi_factory_ = factory;
        create_swap_chain(fsr_generation_wanted());
        factory->MakeWindowAssociation(window_, DXGI_MWA_NO_ALT_ENTER);
        // Borderless fullscreen is set by the first frame's display check (reconcile_display_state), once the swap
        // chain's buffers exist; exclusive fullscreen is never entered (Alt+Enter is off above).

        // RTV heap: kSwapChainBuffers backbuffers + 1 scene target slot.
        {
            D3D12_DESCRIPTOR_HEAP_DESC dhd{};
            dhd.NumDescriptors = kSwapChainBuffers + 1;
            dhd.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            d3d_check(device_->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&rtv_heap_)), "RTV heap");
            const UINT stride = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
            D3D12_CPU_DESCRIPTOR_HANDLE h = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
            for (unsigned i = 0; i < kSwapChainBuffers; ++i) {
                d3d_check(swap_chain_->GetBuffer(i, IID_PPV_ARGS(&backbuffers_[i])), "GetBuffer");
                device_->CreateRenderTargetView(backbuffers_[i].Get(), nullptr, h);
                h.ptr += stride;
            }
            (void)stride;
        }

        for (unsigned i = 0; i < kFramesInFlight; ++i)
            d3d_check(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocators_[i])), "CreateCommandAllocator");
        d3d_check(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators_[0].Get(), nullptr, IID_PPV_ARGS(&command_list_)), "CreateCommandList");
        command_list_->SetName(L"FrameList");
        d3d_check(command_list_->Close(), "CommandList Close init");

        d3d_check(device_->CreateFence(next_fence_value_, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "CreateFence");
        fence_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!fence_event_) throw std::runtime_error("CreateEvent failed");

        boot_step("queue and swap chain");
        if (!create_scene_targets(live_->map)) return false;

        if (!create_root_signature()) return false;

        // Blit root signature: one SRV table + static linear-clamp sampler.
        {
            D3D12_STATIC_SAMPLER_DESC ss{};
            ss.Filter           = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
            ss.AddressU = ss.AddressV = ss.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            ss.ShaderRegister   = 0;
            ss.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

            D3D12_DESCRIPTOR_RANGE range{};
            range.RangeType          = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            range.NumDescriptors     = 1;
            range.BaseShaderRegister = 0;
            range.OffsetInDescriptorsFromTableStart = 0;

            D3D12_ROOT_PARAMETER param{};
            param.ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            param.DescriptorTable.NumDescriptorRanges = 1;
            param.DescriptorTable.pDescriptorRanges   = &range;
            param.ShaderVisibility                    = D3D12_SHADER_VISIBILITY_PIXEL;

            D3D12_ROOT_SIGNATURE_DESC rsd{};
            rsd.NumParameters     = 1;
            rsd.pParameters       = &param;
            rsd.NumStaticSamplers = 1;
            rsd.pStaticSamplers   = &ss;

            ComPtr<ID3DBlob> blob, err;
            d3d_check(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err), "SerializeBlitRS");
            d3d_check(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&s_blit_root_sig)), "CreateBlitRS");
        }

        {
            const UtilityShaderBytes vs = utility_shader(UtilityShader::BlitVs);
            const UtilityShaderBytes ps = utility_shader(UtilityShader::BlitPs);

            D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
            pd.pRootSignature = s_blit_root_sig.Get();
            pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
            pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
            pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            pd.SampleMask = UINT_MAX;
            pd.RasterizerState.FillMode        = D3D12_FILL_MODE_SOLID;
            pd.RasterizerState.CullMode        = D3D12_CULL_MODE_NONE;
            pd.RasterizerState.DepthClipEnable = TRUE;
            pd.DepthStencilState.DepthEnable   = FALSE;
            pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            pd.NumRenderTargets      = 1;
            pd.RTVFormats[0]         = kBackbufferFormat;
            pd.SampleDesc.Count      = 1;
            d3d_check(core::utility_pipeline(device_.Get(), pd, &blit_pipeline_), "CreateBlitPSO");
        }

        frame_pass_heap_.initialize(device_.Get());
        boot_step("targets, root signature, blit");

        // The passes' pipelines for every sample count, each pass on a thread of its own beside the rest of the start
        // (P-052); a future's destructor waits for its thread on every way out of initialize.
        std::vector<std::future<void>> preparing;
        // Presentation post-processing (SMAA, FSR 1, RCAS, box resample).
        {
            const RenderConfig cfg = get_render_config();
            const PostProcessSettings post = post_process_settings_from(cfg);
            PostProcessStatus off{};
            off.live_aa = static_cast<std::uint8_t>(post.aa);
            off.live_quality = post.smaa_quality;
            if (!cfg.post_process) {
                std::cerr << "[post-process] off; presenting with the plain blit\n";
                std::snprintf(off.skip_reason.data(), off.skip_reason.size(), "CONFIG OFF");
                set_post_process_status(off);
            } else if (!post_process_.initialize(device_.Get(), queue_.Get(), post)) {
                std::cerr << "[post-process] unavailable; presenting with the plain blit\n";
                std::snprintf(off.skip_reason.data(), off.skip_reason.size(), "INIT FAILED");
                set_post_process_status(off);
            } else {
                set_post_process_status(post_process_.status());
                std::cerr << "[post-process] aa=" << cfg.aa_mode << " smaa-quality=" << cfg.smaa_quality
                          << " upscaler=" << cfg.upscaler << " sharpness=" << cfg.sharpness << '\n';
            }
            set_curved_surfaces_offered(true);
            // The scene in a part of its targets, every pass reading that part (dynamic_resolution.h).
            set_dynamic_resolution_offered(true);
            if (!ambient_occlusion_.initialize(device_.Get())) {
                std::cerr << "[ambient-occlusion] unavailable\n";
            }
            // draw.post's programs compile with Microsoft's compiler beside the game (mod_shader_compile_d3d12.cpp).
            set_mod_post_compiler(&compile_mod_post_stage, false);
            if (!camera_pass_.initialize(device_.Get())) {
                std::cerr << "[scene-camera] unavailable: the scene stays in the scene target\n";
            }
            if (!game_bloom_.initialize(device_.Get())) {
                std::cerr << "[bloom] unavailable: the game's own chain\n";
            }
            const unsigned max_samples = msaa_max_samples();
            const auto prepare = [max_samples](auto& pass) {
                return std::async(std::launch::async, [&pass, max_samples] { pass.prepare_pipelines(max_samples); });
            };
            if (post_process_.ready()) preparing.push_back(prepare(post_process_));
            if (ambient_occlusion_.ready()) preparing.push_back(prepare(ambient_occlusion_));
            if (camera_pass_.ready()) preparing.push_back(prepare(camera_pass_));
            if (game_bloom_.ready()) preparing.push_back(prepare(game_bloom_));
        }
        boot_step("post-process and ambient occlusion");

        if (!create_sampler_heap()) return false;

        // The vertex, index and constant rings take a request past their segment and spill in a chunk; the matrix ring's rows are
        // indexed from its base, so it only grows between frames.
        const auto ring = [&](UploadRing& target, const char* name, std::size_t bytes, unsigned segments, bool chunks) {
            (void)bytes;
            return target.initialize(device_.Get(), name, UploadRing::budget(kFirstRingBytes, segments), segments, kFirstRingBytes, chunks);
        };
        // The vertex and constant rings are read by the GPU every frame and written once, in order: video memory the CPU maps,
        // where the adapter has it (gpu_upload_ring.cpp); the others stay in upload heaps.
        vertex_ring_.set_place(gpu::UploadPlace::GpuLocal);
        constant_ring_.set_place(gpu::UploadPlace::GpuLocal);
        // The matrix ring's rows are also the compose pass's to write (compose_rows.hlsl).
        matrix_ring_.set_place(gpu::UploadPlace::GpuWritable);
        if (!ring(vertex_ring_, "vertex", kVertexRingBytes, kRingSegments, true) ||
            !ring(index_ring_, "index", kIndexRingBytes, kFramesInFlight, true) ||
            !ring(constant_ring_, "constant", kConstantRingBytes, kFramesInFlight, true) ||
            !ring(matrix_ring_, "matrix", kMatrixRingBytes, kRingSegments, false)) {
            return false;
        }
        if (!compose_.initialize(device_.Get()) || !matrix_ring_.writable()) {
            std::cerr << "[Renderer] the compose pass cannot run on this device: it makes every model's matrices\n";
            return false;
        }
        // The shader-visible heap's limit from the device: resource binding tiers 1 and 2 hold one million descriptors, tier 3
        // names no limit (D3D12_FEATURE_DATA_D3D12_OPTIONS::ResourceBindingTier).
        unsigned heap_limit = DescriptorRing::kMaxHeapDescriptors;
        {
            D3D12_FEATURE_DATA_D3D12_OPTIONS options{};
            if (SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options))) &&
                options.ResourceBindingTier >= D3D12_RESOURCE_BINDING_TIER_3) {
                heap_limit = std::numeric_limits<unsigned>::max();  // no named limit: heaps double until the device refuses one
            }
            std::cerr << "[gpu] descriptor heap: resource binding tier " << static_cast<int>(options.ResourceBindingTier)
                      << (heap_limit == DescriptorRing::kMaxHeapDescriptors ? ", at most 1000000 descriptors\n"
                                                                            : ", no named limit\n");
        }
        if (!srv_ring_.initialize(device_.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kSrvPerFrame, kFramesInFlight,
                                  kPersistentSrvDescriptors, kTextureSlotsFirst, heap_limit)) {
            return false;
        }
        srv_ring_.set_sampler_heap(sampler_heap_.Get());
        srv_ring_.on_frames_grown([](void* renderer) { static_cast<RendererD3D12*>(renderer)->texture_heap_replaced(); }, this);
        null_texture_slot_ = 0u;
        mirrored_backend_ = nullptr;
        mirrored_store_ = nullptr;

        // Conversion sources occupy the descriptor ring's immutable prefix.
        if (!create_conversion_pipeline()) return false;
        prepare_utility_pipelines();
        for (std::future<void>& prepared : preparing) {
            prepared.get();
        }
        {
            const core::UtilityPipelineCounts counts = core::utility_pipeline_counts();
            utility_pipelines_seen_ = counts.loaded + counts.made;
            std::cerr << "[pipelines] the renderer's own: " << counts.loaded << " loaded from the driver cache, " << counts.made
                      << " made\n";
        }
        boot_step("pass pipelines");

        // Upload-ring buffers, logged next to the [gpu] adapter line.
        std::cerr << "[gpu-rings]"
                  << " vertex-mb=" << (kVertexRingBytes >> 20u)
                  << " index-mb=" << (kIndexRingBytes >> 20u)
                  << " constant-mb=" << (kConstantRingBytes >> 20u)
                  << " matrix-mb=" << (kMatrixRingBytes >> 20u)
                  << " unified-memory=" << (adapter_is_unified_memory() ? 1 : 0)
                  << " vertex-ring=" << (vertex_ring_.local() ? "video" : "host")
                  << " constant-ring=" << (constant_ring_.local() ? "video" : "host")
                  << " frames-in-flight=" << kFramesInFlight
                  << " total-mb="
                  << ((kVertexRingBytes + kIndexRingBytes + kConstantRingBytes + kMatrixRingBytes) >> 20u)
                  << '\n';
    } catch (const std::exception& e) {
        std::cerr << "[Renderer] initialize failed: " << e.what() << "\n";
        init_error_ = e.what();
        return false;
    }
    return true;
}

UploadBuffer RendererD3D12::create_upload_buffer(std::size_t bytes, const char* name) {
    return gpu::create_upload_memory(device_.Get(), bytes, name);
}

void RendererD3D12::attach_texture_uploads(TextureStore& cache) {
    cache.backend().set_upload_list(command_list_.Get());
    if (mirrored_backend_ != &cache.backend()) {
        // New textures are written on the copy queue where the adapter has memory of its own (gpu_texture_backend.h).
        cache.backend().enable_async_uploads(kFramesInFlight, frame_slot_);
        // Every view goes into the texture region from now on: room for twice the views made so far (at least
        // kTextureSlotsFirst), the null view in its last slot.
        const std::uint64_t wanted = std::max<std::uint64_t>(kTextureSlotsFirst, 2u * std::uint64_t{cache.backend().views_made()} + 1u);
        mirrored_store_ = &cache;
        mirrored_backend_ = &cache.backend();
        install_texture_heap(cache, static_cast<std::uint32_t>(std::min<std::uint64_t>(wanted, texture_slots_room(srv_ring_))));
    }
}

// The texture region takes `slots` descriptors (the last the null view). A larger count replaces the ring's heap
// (DescriptorRing::resize_textures: persistent descriptors and this frame's tables move with it) and every view made so
// far is copied in from the texture backend's CPU views. Commands already recorded keep the old heap, which is freed once
// the GPU is past this frame. The null slot moved, so the walker writes its texture lists again (sampler_generation_), and
// the encoder takes nothing as bound (a new heap can have the old one's address).
void RendererD3D12::install_texture_heap(TextureStore& cache, std::uint32_t slots) {
    const bool grown = slots > srv_ring_.texture_slots();
    if (grown) {
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> replaced = srv_ring_.resize_textures(slots);
        if (replaced) {
            retire_ring_.retire(frame_slot_, std::move(replaced), 0u, core::RetireRing::Release::Worker);
        }
    }
    const std::uint32_t count = srv_ring_.texture_slots();
    device_->CopyDescriptorsSimple(1u, srv_ring_.texture_cpu(count - 1u), cache.backend().null_srv(),
                                   D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    cache.backend().mirror_into(
        srv_ring_.texture_cpu(0u), count - 1u,
        [](void* renderer, std::uint32_t index) { static_cast<RendererD3D12*>(renderer)->grow_texture_heap(index); }, this);
    if (grown || null_texture_slot_ != count - 1u) {
        ++sampler_generation_;
        invalidate_draw_bindings();
    }
    null_texture_slot_ = count - 1u;
}

// Persistent descriptors from the ring, which doubles its region when it is full: the heap it builds has an empty texture
// region, so the views made so far are copied into it from the texture backend's CPU views (install_texture_heap) and the
// encoder takes nothing as bound.
DescriptorRing::Persistent RendererD3D12::allocate_persistent_descriptors(unsigned count) {
    ID3D12DescriptorHeap* const before = srv_ring_.heap();
    DescriptorRing::Persistent table = srv_ring_.allocate_persistent(count);
    if (srv_ring_.heap() != before) {
        if (mirrored_store_ != nullptr) {
            install_texture_heap(*mirrored_store_, srv_ring_.texture_slots());
        }
        ++sampler_generation_;
        invalidate_draw_bindings();
    }
    return table;
}

// A frame took more transient descriptors than its segment held (DescriptorRing::allocate): the ring's new heap has an
// empty texture region, so the views made so far are copied into it and the texture backend writes its next views
// there, as after the persistent region's growth. Commands already recorded keep the heap they were recorded with.
void RendererD3D12::texture_heap_replaced() {
    if (mirrored_store_ != nullptr) {
        install_texture_heap(*mirrored_store_, srv_ring_.texture_slots());
    }
    ++sampler_generation_;
    invalidate_draw_bindings();
}

// A view index reached the null slot (TextureBackend::publish_view): a heap twice as large, or as large as the views
// need, up to the device's heap limit less the ring's part.
void RendererD3D12::grow_texture_heap(std::uint32_t index) {
    if (mirrored_store_ == nullptr) {
        return;
    }
    const std::uint64_t needed = std::max<std::uint64_t>(std::uint64_t{index} + 2u, std::uint64_t{mirrored_store_->backend().views_made()} + 1u);
    std::uint64_t slots = std::max<std::uint64_t>(srv_ring_.texture_slots(), kTextureSlotsFirst);
    while (slots < needed) {
        slots *= 2u;
    }
    slots = std::min<std::uint64_t>(slots, texture_slots_room(srv_ring_));
    if (slots < needed || slots <= srv_ring_.texture_slots()) {
        return;  // publish_view reports the limit
    }
    install_texture_heap(*mirrored_store_, static_cast<std::uint32_t>(slots));
}

std::uint32_t RendererD3D12::texture_slot(const TextureHandle& handle) const noexcept {
    // A view past the heap's texture region (publish_view left it out) reads the null view, never a slot past it.
    const bool placed = mirrored_store_ == nullptr || handle.srv_index < null_texture_slot_;
    return handle.resource != nullptr && placed ? handle.srv_index : null_texture_slot_;
}

std::uint32_t RendererD3D12::sampler_slot(const SamplerKey& key) {
    const RenderConfig cfg = get_render_config();
    const auto allocation = sampler_slots_.get_within(make_sampler_slot_key(key, cfg), kWrapSamplerSlot);
    if (allocation.stand_in && sampler_slots_.nears() == 1u) {
        std::fprintf(stderr, "[samplers] the heap is full inside a frame: new samplers draw with near ones until the next frame\n");
    }
    if (allocation.created) {
        const D3D12_SAMPLER_DESC desc = build_sampler_desc_from_key(key, cfg);
        D3D12_CPU_DESCRIPTOR_HANDLE slot = sampler_heap_->GetCPUDescriptorHandleForHeapStart();
        slot.ptr += static_cast<SIZE_T>(allocation.index) *
            device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
        device_->CreateSampler(&desc, slot);
    }
    return allocation.index;
}

bool RendererD3D12::make_texture_list_chunk(std::uint32_t pairs, std::uint32_t*& mapped, gpu::Address& address) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = UINT64{pairs} * 8u;
    desc.Height = 1u;
    desc.DepthOrArraySize = 1u;
    desc.MipLevels = 1u;
    desc.SampleDesc.Count = 1u;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    if (FAILED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                IID_PPV_ARGS(&resource)))) {
        return false;
    }
    const D3D12_RANGE none{0u, 0u};
    void* at = nullptr;
    if (FAILED(resource->Map(0u, &none, &at))) {
        return false;
    }
    mapped = static_cast<std::uint32_t*>(at);
    address = resource->GetGPUVirtualAddress();
    texture_list_chunks_.push_back(std::move(resource));
    return true;
}

void RendererD3D12::free_target(std::uint32_t id, TextureStore& textures) {
    for (auto it = pictures_.begin(); it != pictures_.end();) {
        if (static_cast<std::uint32_t>(it->first) == id) {
            textures.retire_view(it->second.view, std::move(it->second.viewed));
            it = pictures_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = frame_pass_targets_.begin(); it != frame_pass_targets_.end();) {
        if (static_cast<std::uint32_t>(it->first) == id) {
            retire_resource(std::move(it->second.texture));
            it = frame_pass_targets_.erase(it);
        } else {
            ++it;
        }
    }
    // A target pass's set for this texture: ids are not used again, so no pass draws into it under this key after this. It
    // waits as a spare for the next scene's target of its size (kSpareTargetSlot, idle_clock.h); the sweep frees it once
    // kIdleSteps of play go by with no key taking it.
    spare_target_slots(target_slots_, [&](std::uint64_t key) {
        return static_cast<std::uint32_t>(key) == id && !(target_pass_active_ && key == target_key_);
    }, spare_target_serial_);
}

std::uint64_t RendererD3D12::allocation_bytes(ID3D12Resource* resource) const {
    if (resource == nullptr || !device_) {
        return 0u;
    }
    const D3D12_RESOURCE_DESC desc = resource->GetDesc();
    return device_->GetResourceAllocationInfo(0u, 1u, &desc).SizeInBytes;
}

// `[vram] breakdown`: every 600 game frames with --diagnostics memory (RenderCore's table log), the OS's reading of the process's local video memory and what the
// renderer holds of it by kind, each figure a resource's allocation size or a heap's size. Memory in upload heaps (host
// memory on a discrete adapter, video memory for a ring that got a GPU upload heap) is listed apart: `rings local` and the
// device-local kinds are subtracted from the OS figure to leave `other` (pipelines, the post chain's, ambient occlusion's
// and bloom's own targets, the driver's and the compositor's).
void RendererD3D12::log_video_memory(const VideoMemoryOutside& outside) {
    const auto mb = [](std::uint64_t bytes) { return static_cast<double>(bytes) / (1024.0 * 1024.0); };
    std::uint64_t usage = 0u;
    std::uint64_t budget = 0u;
    (void)video_memory(usage, budget);

    const auto set_bytes = [this](const SceneTargetSet& set) {
        return allocation_bytes(set.color.Get()) + allocation_bytes(set.depth.Get()) + allocation_bytes(set.msaa.color.Get()) +
               allocation_bytes(set.msaa.depth.Get());
    };
    // The scene targets: the live set, the output-resolution one, the open target pass's, the wide and HUD-less ones, and the
    // motion, reactive and effects-layer targets.
    std::uint64_t scene = allocation_bytes(live_->color.Get()) + allocation_bytes(live_->depth.Get()) +
                          allocation_bytes(live_->msaa.color.Get()) + allocation_bytes(live_->msaa.depth.Get());
    scene += set_bytes(alt_scene_) + set_bytes(hdr_scene_scene_) + set_bytes(fg_hudless_scene_target_) +
             set_bytes(layer2d_set_) + allocation_bytes(layer2d_base_.Get()) + allocation_bytes(upscaled_.Get());
    scene += allocation_bytes(fg_hudless_display_.texture.Get()) + allocation_bytes(fg_hudless_target_.Get()) +
             allocation_bytes(motion_target_.Get()) + allocation_bytes(reactive_target_.Get()) +
             allocation_bytes(layer_color_.Get()) + allocation_bytes(layer_trans_.Get()) +
             allocation_bytes(hdr_capture_target_.Get());
    for (const OldSceneTarget& old : old_scene_targets_) {
        scene += allocation_bytes(old.texture.Get());
    }
    std::uint64_t slots = 0u;
    for (const auto& entry : target_slots_) {
        slots += set_bytes(entry.second.set);
    }
    // Textures waiting out their frames (retire_resource), device-local.
    const std::uint64_t retired_textures = retire_ring_.bytes();
    std::uint64_t ring_local = 0u;
    std::uint64_t ring_host = 0u;
    std::uint64_t chunk_local = 0u;
    std::uint64_t chunk_host = 0u;
    for (const UploadRing* ring : {&vertex_ring_, &index_ring_, &constant_ring_, &matrix_ring_}) {
        (ring->local() ? ring_local : ring_host) += ring->capacity();
        (ring->local() ? chunk_local : chunk_host) += ring->live_chunk_bytes();
    }
    const PlacedTextureAllocator::Stats frame_pass_heap = frame_pass_heap_.stats();
    const std::uint64_t descriptor_heaps = srv_ring_.heap_bytes();  // the live heaps (replaced ones wait in retire_ring_)
    const std::uint64_t accounted = outside.texture_heap_bytes + frame_pass_heap.heap_bytes +
                                    scene + slots + outside.picture_bytes + retired_textures + ring_local + chunk_local +
                                    descriptor_heaps + outside.mesh_local_bytes;
    std::fprintf(stderr,
                 "[vram] breakdown os-usage=%.0f budget=%.0f MB | textures heaps=%llu %.0f used=%.1f committed=%llu | "
                 "scene-targets=%.1f target-slots=%zu %.1f frame-pass=%zu in %.0f (heap) pictures=%u %.1f retired=%.1f | "
                 "rings local=%.0f chunks=%.0f | descriptor-heaps=%.1f | accounted=%.0f other=%.0f | "
                 "host: staging=%.0f mesh-pages=%u (empty %u) %.0f (%.0f in video memory) live %.1f slots=%u %.1f rings=%.0f chunks=%.0f | "
                 "pipelines=%llu\n",
                 mb(usage), mb(budget), static_cast<unsigned long long>(outside.texture_heaps), mb(outside.texture_heap_bytes),
                 mb(outside.texture_used_bytes), static_cast<unsigned long long>(outside.texture_committed), mb(scene),
                 target_slots_.size(), mb(slots), frame_pass_targets_.size(), mb(frame_pass_heap.heap_bytes), outside.picture_count,
                 mb(outside.picture_bytes), mb(retired_textures), mb(ring_local), mb(chunk_local), mb(descriptor_heaps),
                 mb(accounted), usage > accounted ? mb(usage - accounted) : 0.0, mb(outside.staging_bytes), outside.mesh_pages,
                 outside.mesh_empty_pages, mb(outside.mesh_page_bytes), mb(outside.mesh_local_bytes), mb(outside.mesh_live_bytes),
                 outside.slots,
                 mb(outside.slot_bytes), mb(ring_host), mb(chunk_host),
                 static_cast<unsigned long long>(outside.pipelines));
}

void RendererD3D12::list_live_objects(Kept& kept) {
    if (kept.debug_device) {
        s_listing_live_objects = true;
        kept.debug_device->ReportLiveDeviceObjects(D3D12_RLDO_SUMMARY | D3D12_RLDO_DETAIL | D3D12_RLDO_IGNORE_INTERNAL);
        s_listing_live_objects = false;
        kept.debug_device.Reset();
    }
}

RendererD3D12::Kept RendererD3D12::take_apart_lost_device() {
    keep_window_ = true;
    device_gone_ = true;
    captures_.clear();  // their copies went with the device
    screenshot::abandon_all();
    try {
        shutdown();
    } catch (const std::exception& error) {
        std::cerr << "[Renderer] the lost device's shutdown: " << error.what() << "\n";
    }
    Kept kept{.window = window_, .card = card_, .debug_device = std::move(debug_device_)};
    return kept;
}

void RendererD3D12::shutdown() {
    gpu_drains::end_play("d3d12");
    release_wait();  // what the worker still holds goes before the device
    galaxy::xr::release_graphics();
    xr_rtv_heap_.Reset();
    frame_gpu_.reset_scene_ema();
    frame_scene_drawn_.fill(false);
    if (fsr_swap_chain_ && swap_chain_) {
        wait_for_gpu();
        fsr_generation_.destroy(swap_chain_.Get());
    }
    std::exception_ptr shutdown_failure;
    const auto retain_shutdown_failure =
        [&](const char* stage, auto&& action) {
            try {
                action();
            } catch (const std::exception& error) {
                std::cerr << "[Renderer] shutdown " << stage
                          << " failed: " << error.what() << "\n";
                if (shutdown_failure == nullptr) {
                    shutdown_failure = std::current_exception();
                }
            } catch (...) {
                std::cerr << "[Renderer] shutdown " << stage
                          << " failed with an unknown exception\n";
                if (shutdown_failure == nullptr) {
                    shutdown_failure = std::current_exception();
                }
            }
        };

    retain_shutdown_failure("settings flush", [&] {
        host_window::save_native_settings_now();
    });
    if (queue_ && fence_) {
        retain_shutdown_failure("GPU drain", [&] { wait_for_gpu(); });
    }
    displays_.reset();  // svc.display's chains and targets: made again at their next picture
    display_in_ = false;
    // A diagnostic copy can be the last submitted list: its data goes to the
    // background PPM writers before any D3D resource is released.
    retain_shutdown_failure("diagnostic captures", [&] {
        debug_log_backbuffer_readback();
        wait_picture_files();
        screenshot::wait();
    });
    // Streamline shuts down before the swap chain and device it wraps go; a retired DLSS context (in the retire ring,
    // the GPU drained above) frees its viewport's resources first.
    retain_shutdown_failure("Streamline", [&] {
        upscaler_report_.cleared();
        temporal_.reset();
        temporal_pending_ = {};
        retire_ring_.release_all();
        streamline::shutdown();
        if (vendor_latency::bound()) {
            galaxy::input::install_input_sampled(nullptr);
        }
        vendor_latency::detach_d3d12();  // before the device goes
    });
    if (fence_event_) { CloseHandle(fence_event_); fence_event_ = nullptr; }
    memory_.release();
    host_window::pending_resize_extent.store(0u, std::memory_order_relaxed);
    s_blit_root_sig.Reset();
    set_mod_post_compiler(nullptr, false);
    release_mod_post();
    post_process_.shutdown();
    ambient_occlusion_.shutdown();
    camera_pass_.shutdown();
    compose_.shutdown();
    game_bloom_.shutdown();
    {
        const PlacedTextureAllocator::Stats heap = frame_pass_heap_.stats();
        std::cerr << "[frame-read-heap] heaps=" << heap.heaps << " heap-bytes=" << heap.heap_bytes
                  << " used-bytes=" << heap.used_bytes << " placed=" << heap.placed
                  << " committed-fallbacks=" << heap.committed_fallbacks << '\n';
    }
    frame_pass_heap_.shutdown();
    blit_pipeline_.Reset();
    for (auto& pipelines : rt_apply_pipelines_) {
        for (auto& pipeline : pipelines) {
            pipeline.Reset();
        }
    }
    s_conv_root_sig.Reset();
    conv_pipeline_.Reset();
    display_filter_pipeline_.Reset();
    conv_pipeline_wide_.Reset();
    display_filter_pipeline_wide_.Reset();
    conv_scratch_rtv_slot_.reset();
    conv_rtv_heap_.Reset();
    conv_scratch_rtv_ = {};
    live_->conv_color_index = live_->conv_depth_index = DescriptorRing::kNoPersistent;
    live_->conv_table.reset();
    conv_scene_tables_.clear();
    retired_persistent_.clear();
    live_->conv_ring = ~std::size_t{0};
    for (SceneTargetSet* set : {&alt_scene_, &fg_hudless_scene_target_, &hdr_scene_scene_, &layer2d_set_}) {
        set->conv_ring = ~std::size_t{0};
    }
    layer2d_set_ = {};
    upscaled_.Reset();
    layer2d_base_.Reset();
    layer2d_rtv_heap_.Reset();
    layer2d_base_rtv_heap_.Reset();
    layer2d_merge_root_.Reset();
    layer2d_start_pipelines_ = {};
    layer2d_merge_pipelines_ = {};
    layer2d_start_pair_.Reset();
    layer2d_live_ = layer2d_failed_ = false;
    for (auto& entry : target_slots_) {
        entry.second.set.conv_ring = ~std::size_t{0};
    }
    timestamp_query_heap_.Reset();
    timestamp_readback_.Reset();
    timestamp_pending_.fill(false);
    timestamp_frequency_ = 0;
    hdr_capture_target_.Reset();
    hdr_capture_rtv_heap_.Reset();
    hdr_active_ = false;
    hdr_failed_ = false;
    ten_bit_active_ = false;
    ten_bit_failed_ = false;
    hdr_output_ = PostOutput{};
    display_read_ = false;
    display_reading_ = OutputHdr{};
    set_display_hdr(DisplayHdr{});
    captures_.clear();
    screenshot::abandon_all();
    if (frame_pass_requests_ != 0u) {
        std::cerr << "[frame-pass-work] requests=" << frame_pass_requests_
                  << " passes=" << frame_passes_drawn_ << '\n';
    }
    frame_pass_requests_ = 0u;
    frame_passes_drawn_ = 0u;
    frame_pass_targets_.clear();
    live_->color.Reset();
    live_->depth.Reset();
    for (auto& b : backbuffers_) b.Reset();
    retire_ring_.release_all();
    rtv_heap_.Reset(); dsv_heap_.Reset(); sampler_heap_.Reset(); root_signature_.Reset();
    sampler_slots_.reset();
    sampler_ready_ = false;
    texture_list_chunks_.clear();
    mirrored_backend_ = nullptr;
    mirrored_store_ = nullptr;
    release_latency_wait();
    swap_chain_.Reset(); command_list_.Reset();
    for (auto& a : allocators_) a.Reset();
    vertex_ring_.reset();
    index_ring_.reset();
    constant_ring_.reset();
    matrix_ring_.reset();
    srv_ring_.reset();
    invalidate_draw_bindings();
    telemetry_window_start_qpc_ = last_present_qpc_ = 0;
    present_pacer_.reset();
    telemetry_new_pictures_start_ = telemetry_pictures_made_start_ = 0;
    window_shown_ = false;
    telemetry_present_count_ = 0;
    telemetry_interval_count_ = 0;
    telemetry_interval_ms_ = telemetry_interval_max_ms_ = 0.0;
    telemetry_present_ms_ = telemetry_present_max_ms_ = 0.0;
    telemetry_pace_wait_ms_ = telemetry_pace_wait_max_ms_ = 0.0;
    telemetry_gpu_ms_ = 0.0;
    telemetry_gpu_samples_ = 0;
    if (device_ && ::galaxy::launch_args().gpu_validation != 0u) {
        (void)device_.As(&debug_device_);
    }
    BarrierPath::device = nullptr;
    barrier_device_.Reset();
    fence_.Reset(); queue_.Reset(); device_.Reset();
    if (!keep_window_) {
        host_window::close_game_window(*window_owner_);
        window_ = nullptr;
    }
    if (shutdown_failure != nullptr) {
        std::rethrow_exception(shutdown_failure);
    }
}

// FSR 3 frame generation: chosen, with an upscaler that gives it depth and motion, and not DLSS, whose presents are Streamline's.
// Made for the upscaler context's render size, the largest a dynamic resolution step draws (each prepare names the step's
// own size), and the swap chain's: a step change makes nothing again. Its making needs the GPU idle, so it is done here
// while no list records, not when the frame's upscale is recorded.
void RendererD3D12::prepare_frame_generation() {
    if (!fsr_swap_chain_ || temporal_render_w_ == 0u) {
        return;
    }
    const unsigned sizes[4]{temporal_render_w_, temporal_render_h_, host_window::backbuffer_width, host_window::backbuffer_height};
    const DXGI_FORMAT format = swap_chain_format();
    if (fsr_generation_.matches(sizes[0], sizes[1], sizes[2], sizes[3], format, hdr_active_) ||
        (std::equal(std::begin(sizes), std::end(sizes), std::begin(fsr_generation_refused_)) &&
         fsr_generation_refused_format_ == format && fsr_generation_refused_hdr_ == hdr_active_)) {
        return;
    }
    wait_for_gpu();
    fsr_generation_.destroy(swap_chain_.Get());
    const bool made = fsr_generation_.create(device_.Get(), sizes[0], sizes[1], sizes[2], sizes[3], format, hdr_active_);
    fsr_generation_refused_format_ = made ? DXGI_FORMAT_UNKNOWN : format;
    fsr_generation_refused_hdr_ = !made && hdr_active_;
    if (made) {
        std::fill(std::begin(fsr_generation_refused_), std::end(fsr_generation_refused_), 0u);
    } else {
        std::copy(std::begin(sizes), std::end(sizes), std::begin(fsr_generation_refused_));
    }
    std::cerr << "[fsr3-fg] context " << sizes[0] << "x" << sizes[1] << " -> " << sizes[2] << "x" << sizes[3]
              << (made ? ": made at the frame's start\n" : ": refused, not tried again for these sizes\n");
}

bool RendererD3D12::fsr_generation_wanted() const {
    const RenderConfig cfg = get_render_config();
    return fsr_frame_generation_compiled() && cfg.frame_generation == 2u && (cfg.upscaler == 2u || cfg.upscaler == 4u);
}

bool RendererD3D12::create_swap_chain(bool fsr) {
    DXGI_SWAP_CHAIN_DESC1 scd{};
    scd.BufferCount  = kSwapChainBuffers;
    scd.Width        = host_window::backbuffer_width;
    scd.Height       = host_window::backbuffer_height;
    scd.Format       = kBackbufferFormat;  // HDR10 and 10-bit SDR are switched to by reconcile_hdr_output (ResizeBuffers)
    hdr_active_      = false;
    ten_bit_active_  = false;
    scd.BufferUsage  = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.SwapEffect   = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scd.SampleDesc.Count = 1;
    scd.Scaling      = DXGI_SCALING_STRETCH;
    scd.AlphaMode    = DXGI_ALPHA_MODE_IGNORE;
    scd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    // Tearing where the system allows it (not under AMD's swap chain, which wraps a chain made without it), so VSync off
    // presents at once: the flag must be on the swap chain for a present to carry DXGI_PRESENT_ALLOW_TEARING.
    BOOL tearing = FALSE;
    ComPtr<IDXGIFactory5> factory5;
    if (!fsr && SUCCEEDED(dxgi_factory_.As(&factory5)) &&
        SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing))) && tearing) {
        scd.Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
    }
    tearing_allowed_ = (scd.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) != 0u;
    {
        // Once, and again only when it changes (a swap chain made again).
        static int logged_tearing = -1;
        if (logged_tearing != (tearing_allowed_ ? 1 : 0)) {
            logged_tearing = tearing_allowed_ ? 1 : 0;
            std::cerr << "[present] flip-model swap chain, " << (tearing_allowed_ ? "VSync off presents with ALLOW_TEARING (no wait for the display)"
                                                                                   : "VSync off still waits for the compositor (tearing not offered here)")
                      << ", VSync on: Present(1..4) paced by the latency object" << '\n';
        }
    }
    ComPtr<IDXGISwapChain1> sc1;
    ID3D12CommandQueue* const native = fsr ? streamline::native_queue(queue_.Get()) : queue_.Get();
    // Through Streamline's factory when it runs and the swap chain is not AMD's: its presents go through it.
    d3d_check((fsr ? dxgi_factory_ : streamline::swap_chain_factory(dxgi_factory_.Get()))
                  ->CreateSwapChainForHwnd(native, window_, &scd, nullptr, nullptr, &sc1),
              "CreateSwapChain");
    d3d_check(sc1.As(&swap_chain_), "SwapChain As");
    sc1.Reset();
    fsr_swap_chain_ = false;
    if (fsr) {
        if (FsrFrameGeneration::replace_swap_chain(native, swap_chain_)) {
            fsr_swap_chain_ = true;
        } else {
            swap_chain_.Reset();
            d3d_check(streamline::swap_chain_factory(dxgi_factory_.Get())
                          ->CreateSwapChainForHwnd(queue_.Get(), window_, &scd, nullptr, nullptr, &sc1),
                      "CreateSwapChain");
            d3d_check(sc1.As(&swap_chain_), "SwapChain As");
        }
    }
    ComPtr<IDXGISwapChain2> swap_chain2;
    d3d_check(swap_chain_.As(&swap_chain2), "SwapChain2 As");
    d3d_check(swap_chain2->SetMaximumFrameLatency(kDxgiFrameLatency), "SetMaximumFrameLatency");
    release_latency_wait();
    latency_wait_ = swap_chain2->GetFrameLatencyWaitableObject();
    return true;
}

unsigned RendererD3D12::present_queue() const noexcept {
    return latency_wait_ != nullptr ? kDxgiFrameLatency : kDxgiDefaultFrameLatency;
}

void RendererD3D12::release_latency_wait() noexcept {
    if (latency_wait_ != nullptr) {
        CloseHandle(latency_wait_);
        latency_wait_ = nullptr;
    }
}

// The swap chain made again when frame generation changes it (RenderConfig::frame_generation, applied between frames).
void RendererD3D12::recreate_swap_chain(bool fsr) {
    // A size or format change, between frames: its wait for the GPU is named apart from play's (gpu_drains.h).
    const gpu_drains::BetweenFrames between_frames;
    wait_for_gpu();
    if (fsr_swap_chain_) {
        fsr_generation_.destroy(swap_chain_.Get());
    }
    std::fill(std::begin(fsr_generation_refused_), std::end(fsr_generation_refused_), 0u);
    std::cerr << "[Renderer] the swap chain is made again: AMD's frame generation " << (fsr ? "on" : "off") << '\n';
    BOOL fullscreen = FALSE;
    if (SUCCEEDED(swap_chain_->GetFullscreenState(&fullscreen, nullptr)) && fullscreen) {
        (void)swap_chain_->SetFullscreenState(FALSE, nullptr);
        host_window::display_changed.store(true, std::memory_order_release);  // placed again at the next frame
    }
    for (auto& buffer : backbuffers_) {
        buffer.Reset();
    }
    release_latency_wait();
    swap_chain_.Reset();
    create_swap_chain(fsr);
    const UINT stride = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE h = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    for (unsigned i = 0; i < kSwapChainBuffers; ++i) {
        d3d_check(swap_chain_->GetBuffer(i, IID_PPV_ARGS(&backbuffers_[i])), "GetBuffer");
        device_->CreateRenderTargetView(backbuffers_[i].Get(), nullptr, h);
        h.ptr += stride;
    }
}

void RendererD3D12::apply_pending_resize() {
    const auto extent = host_window::pending_resize_extent.exchange(0u, std::memory_order_acq_rel);
    if (extent == 0u) return;
    resize_swap_chain(static_cast<UINT>(extent >> 32u), static_cast<UINT>(extent), false);
}

void RendererD3D12::resize_swap_chain(UINT new_width, UINT new_height, bool force) {
    // A size or format change, between frames: its wait for the GPU is named apart from play's (gpu_drains.h).
    const gpu_drains::BetweenFrames between_frames;
    if (!swap_chain_ || !rtv_heap_ || new_width == 0u || new_height == 0u) {
        return;
    }
    if (!force && new_width == host_window::backbuffer_width && new_height == host_window::backbuffer_height) {
        return;
    }

    DXGI_SWAP_CHAIN_DESC1 current_desc{};
    if (FAILED(swap_chain_->GetDesc1(&current_desc))) {
        std::cerr << "[Renderer] resize: GetDesc1 failed; keeping prior "
                     "backbuffer size\n";
        return;
    }

    // ResizeBuffers needs every backbuffer reference released and the GPU done
    // with them. Only the swap chain's resources change: present() blits into
    // whatever backbuffer size is current.
    wait_for_gpu();
    if (fsr_swap_chain_) {
        fsr_generation_.destroy(swap_chain_.Get());
    }
    for (auto& buffer : backbuffers_) {
        buffer.Reset();
    }

    const HRESULT resize_hr = swap_chain_->ResizeBuffers(
        kSwapChainBuffers,
        new_width,
        new_height,
        current_desc.Format,
        current_desc.Flags);
    if (FAILED(resize_hr)) {
        dump_device_removal(device_.Get());
        std::cerr << "[Renderer] resize: ResizeBuffers failed hr=0x"
                  << std::hex << static_cast<unsigned long>(resize_hr)
                  << std::dec << "; swap chain left at prior size\n";
        // The backbuffers are already released, so a failed ResizeBuffers is fatal.
        d3d_check(resize_hr, "ResizeBuffers");
        return;
    }

    const UINT stride =
        device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE h = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    for (unsigned i = 0; i < kSwapChainBuffers; ++i) {
        d3d_check(
            swap_chain_->GetBuffer(i, IID_PPV_ARGS(&backbuffers_[i])),
            "resize GetBuffer");
        device_->CreateRenderTargetView(backbuffers_[i].Get(), nullptr, h);
        h.ptr += stride;
    }

    host_window::backbuffer_width = new_width;
    host_window::backbuffer_height = new_height;
    // A swap chain made or resized in play is seen (a variable refresh display flickers at it): the log says when.
    if (static unsigned said = 0u; said < 32u || trace_present_stats_enabled()) {
        ++said;
        std::cerr << "[Renderer] resized backbuffer to " << new_width << "x"
                  << new_height << '\n';
    }
}

void RendererD3D12::reconcile_display_state() {
    if (!swap_chain_ || !host_window::reconcile_display_state(window_)) {
        return;
    }
    // The placed window's client size (WM_SIZE can lag behind the cross-thread placement).
    RECT client{};
    if (GetClientRect(window_, &client) && client.right > 0 && client.bottom > 0) {
        resize_swap_chain(static_cast<UINT>(client.right), static_cast<UINT>(client.bottom), false);
    }
}

void RendererD3D12::pump_messages() {
    // The window and its modal loops belong to window_owner_.
}

bool RendererD3D12::quit_requested() const noexcept {
    return host_window::quit_request.load(std::memory_order_acquire);
}

void RendererD3D12::invalidate_draw_bindings() {
    encoder_.reset();
}

// The compose blocks' rows of the walk (draw_walker.cpp), in the frame's list before its draws; the draws' pipeline is
// set again (the compute root signature and its arguments are the pass's own).
void RendererD3D12::compose_rows(const compose::Constants& constants) {
    const GpuPassScope pass{*this, GpuPass::Poses};
    compose_.record(command_list_.Get(), static_cast<ID3D12Resource*>(matrix_ring_.resource()), matrix_ring_.gpu_base(),
                    constants);
    invalidate_draw_bindings();
}

void RendererD3D12::set_render_targets(ID3D12GraphicsCommandList* list, unsigned aux) const {
    if (aux == 3u) {
        const D3D12_CPU_DESCRIPTOR_HANDLE targets[4]{live_->rtv, reactive_rtv_, layer_color_rtv_, layer_trans_rtv_};
        list->OMSetRenderTargets(4, targets, FALSE, &live_->dsv);
    } else if (aux == 7u) {
        // The clear layer's first interface: the scene's colour and motion bound and left alone (the pipeline writes
        // neither), its word at target 2, its own depth.
        const D3D12_CPU_DESCRIPTOR_HANDLE targets[3]{live_->rtv, motion_rtv_, water_vis_rtv_};
        list->OMSetRenderTargets(3, targets, FALSE, &water_dsv_);
    } else if (aux_vis(aux)) {
        const D3D12_CPU_DESCRIPTOR_HANDLE targets[3]{live_->rtv, motion_rtv_, vis_rtv_};
        list->OMSetRenderTargets(3, targets, FALSE, &live_->dsv);
    } else if (aux != 0u) {
        const D3D12_CPU_DESCRIPTOR_HANDLE targets[2]{live_->rtv, aux == 1u ? motion_rtv_ : reactive_rtv_};
        list->OMSetRenderTargets(2, targets, FALSE, &live_->dsv);
    } else {
        list->OMSetRenderTargets(1, &live_->rtv, FALSE, &live_->dsv);
    }
}

void RendererD3D12::set_draw_aux(unsigned aux) {
    if (aux == bound_rt_aux_) {
        return;
    }
    set_render_targets(command_list_.Get(), aux);
    bound_rt_aux_ = static_cast<std::uint8_t>(aux);
}

gpu::TextureArrays RendererD3D12::draw_texture_arrays(gpu::Address lists) {
    if (mirrored_backend_ == nullptr) {
        throw std::runtime_error("[textures] a draw before the texture heap was made");
    }
    gpu::TextureArrays arrays;
    arrays.textures = srv_ring_.texture_gpu_start();
    arrays.samplers = sampler_heap_->GetGPUDescriptorHandleForHeapStart();
    arrays.lists = lists;
    arrays.heap = srv_ring_.heap();
    return arrays;
}

namespace {
// The heaps a list of draws reads: the texture heap and the sampler heap.
void set_draw_heaps(ID3D12GraphicsCommandList* list, ID3D12DescriptorHeap* textures, ID3D12DescriptorHeap* samplers) {
    ID3D12DescriptorHeap* heaps[] = {textures, samplers};
    list->SetDescriptorHeaps(samplers != nullptr ? 2u : 1u, heaps);
}
}  // namespace

// A chunk of a recorded pass replayed on the frame's own list, as the walker would have drawn it.
void RendererD3D12::replay_draws(std::uint8_t aux, const gpu::DrawOp* ops, std::size_t count) {
    set_draw_aux(aux);
    gpu::replay_ops(encoder_, ops, count, [this](const gpu::TextureArrays& arrays) {
        ID3D12DescriptorHeap* const heap = const_cast<ID3D12DescriptorHeap*>(static_cast<const ID3D12DescriptorHeap*>(arrays.heap));
        if (heap == srv_ring_.heap()) {
            srv_ring_.bind(command_list_.Get());
        } else {
            // The heap was replaced while the pass was walked: the tables are the old one's.
            set_draw_heaps(command_list_.Get(), heap, sampler_heap_.Get());
            srv_ring_.forget_bound();
        }
        encoder_.set_texture_arrays(arrays.textures, arrays.samplers, arrays.lists);
    });
}

bool RendererD3D12::parallel_record_begin(const std::uint8_t* chunk_aux, unsigned chunk_count) {
    constexpr unsigned kMaxRecordLists = 256u;
    std::vector<RecordList>& lists = record_lists_[frame_slot_];
    // A pipeline statistics query begins and ends on one list: the diagnostics that ask for it keep the pass on one.
    if (device_gone_ || chunk_count == 0u || stats_query_heap_ || record_used_[frame_slot_] + chunk_count > kMaxRecordLists) {
        return false;
    }
    record_base_ = record_used_[frame_slot_];
    while (lists.size() < record_base_ + chunk_count) {
        RecordList made;
        d3d_check(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&made.allocator)),
                  "CreateCommandAllocator (chunk)");
        d3d_check(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, made.allocator.Get(), nullptr,
                                             IID_PPV_ARGS(&made.list)),
                  "CreateCommandList (chunk)");
        d3d_check(made.list->Close(), "CommandList Close (chunk)");
        lists.push_back(std::move(made));
    }
    record_used_[frame_slot_] += chunk_count;
    record_aux_.assign(chunk_aux, chunk_aux + chunk_count);
    // What the frame's list holds so far runs first.
    const HRESULT close_hr = command_list_->Close();
    if (FAILED(close_hr)) {
        dump_device_removal(device_.Get());
        d3d_check(close_hr, "CommandList Close (before a recorded pass)");
    }
    frame_lists_.push_back(command_list_.Get());
    return true;
}

void RendererD3D12::parallel_record_chunk(unsigned chunk, const gpu::DrawOp* ops, std::size_t count) {
    RecordList& record = record_lists_[frame_slot_][record_base_ + chunk];
    ID3D12GraphicsCommandList* const list = record.list.Get();
    d3d_check(list->Reset(record.allocator.Get(), nullptr), "CommandList Reset (chunk)");
    // The state the frame's list had at the pass: its root signature, the draw targets of the chunk, and (below) the heaps.
    list->SetGraphicsRootSignature(root_signature_.Get());
    set_render_targets(list, record_aux_[chunk]);
    gpu::Encoder encoder;
    encoder.attach(list);
    ID3D12DescriptorHeap* heap = nullptr;
    gpu::replay_ops(encoder, ops, count, [&](const gpu::TextureArrays& arrays) {
        ID3D12DescriptorHeap* const wanted = const_cast<ID3D12DescriptorHeap*>(static_cast<const ID3D12DescriptorHeap*>(arrays.heap));
        if (wanted != heap) {
            set_draw_heaps(list, wanted, sampler_heap_.Get());
            heap = wanted;
        }
        encoder.set_texture_arrays(arrays.textures, arrays.samplers, arrays.lists);
    });
    d3d_check(list->Close(), "CommandList Close (chunk)");
}

void RendererD3D12::parallel_record_end() {
    const std::vector<RecordList>& lists = record_lists_[frame_slot_];
    for (std::size_t c = 0; c < record_aux_.size(); ++c) {
        frame_lists_.push_back(lists[record_base_ + c].list.Get());
    }
    // The frame goes on in another list: opened on the frame's allocator after the one just closed.
    if (segment_lists_.size() <= segments_used_) {
        Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> made;
        d3d_check(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators_[frame_slot_].Get(), nullptr,
                                             IID_PPV_ARGS(&made)),
                  "CreateCommandList (frame continues)");
        d3d_check(made->Close(), "CommandList Close (frame continues)");
        segment_lists_.push_back(std::move(made));
    }
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList>& next = segment_lists_[segments_used_++];
    d3d_check(next->Reset(allocators_[frame_slot_].Get(), nullptr), "CommandList Reset (frame continues)");
    std::swap(command_list_, next);  // `next` now keeps the closed list alive until the frame is submitted
    const unsigned last_aux = record_aux_.empty() ? 0u : record_aux_.back();
    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    set_render_targets(command_list_.Get(), last_aux);
    bound_rt_aux_ = static_cast<std::uint8_t>(last_aux);
    srv_ring_.forget_bound();
    encoder_.attach(command_list_.Get());
    if (mirrored_store_ != nullptr) {
        mirrored_store_->backend().set_upload_list(command_list_.Get());
    }
}

gpu::Address RendererD3D12::zero_stream(std::uint32_t bytes) {
    if (bytes > zero_stream_bytes_) {
        // Frames in flight read the old one: it goes with them.
        if (zero_stream_.buffer) {
            retire_resource(std::move(zero_stream_.buffer));
        }
        zero_stream_bytes_ = std::max(bytes, 1u << 16u);
        zero_stream_ = gpu::create_upload_memory(device_.Get(), zero_stream_bytes_, "zero stream");
        if (zero_stream_.cpu == nullptr) {
            zero_stream_bytes_ = 0u;
            throw std::runtime_error(galaxy::crash::gpu_allocation_failure("the zero stream", gpu::device_removed(device_.Get())));
        }
        std::memset(zero_stream_.cpu, 0, zero_stream_bytes_);
    }
    return zero_stream_.gpu;
}

std::size_t RendererD3D12::gpu_pass_times(GpuPassTime* out, std::size_t capacity) const noexcept {
    return pass_times_.page_times(out, capacity);
}

// The pass timestamps' query heap and readback, made when the settings page asks for them (the diagnostics make theirs at start).
void RendererD3D12::ensure_pass_queries() {
    if (pass_query_heap_ || !device_) {
        return;
    }
    D3D12_QUERY_HEAP_DESC qhd{};
    qhd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qhd.Count = kFramesInFlight * kGpuPassSlots;
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = kFramesInFlight * kGpuPassSlots * sizeof(std::uint64_t);
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    Microsoft::WRL::ComPtr<ID3D12QueryHeap> heap;
    Microsoft::WRL::ComPtr<ID3D12Resource> readback;
    if (FAILED(device_->CreateQueryHeap(&qhd, IID_PPV_ARGS(&heap))) ||
        FAILED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                IID_PPV_ARGS(&readback)))) {
        gpu_timing_wanted_.store(false, std::memory_order_relaxed);  // this device cannot: the page shows it off
        return;
    }
    pass_readback_ = std::move(readback);
    pass_query_heap_ = std::move(heap);
}

void RendererD3D12::gpu_pass(GpuPass pass) {
    if (pass == current_pass_) {
        return;
    }
    current_pass_ = pass;
    // The pass by name for PIX and RenderDoc.
    if (pass_list_open_ && pass != GpuPass::Count) {
        const char* const name = kGpuPassPageNames[static_cast<std::size_t>(pass)];
        command_list_->SetMarker(1u, name, static_cast<UINT>(std::strlen(name) + 1u));
    }
    unsigned& marks = pass_mark_count_[frame_slot_];
    if (!pass_times_.timed() || !pass_query_heap_ || !pass_list_open_ || marks + 1u >= kGpuPassSlots) {
        return;
    }
    command_list_->EndQuery(pass_query_heap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, frame_slot_ * kGpuPassSlots + marks);
    pass_marks_[frame_slot_][marks++] = pass;
}

void RendererD3D12::lose_device() {
    ComPtr<ID3D12Device5> device;
    if (SUCCEEDED(device_.As(&device))) {
        device->RemoveDevice();
    }
}

void RendererD3D12::begin_frame() {
    // From the second frame on, a GPU drain is play's (P-030): the first frame's targets are the start's.
    gpu_drains::note_play_frame(frame_index_);
    scene_drawn_ = false;
    {
        // The passes' pipelines are made at the start (P-052): one made since (a settings change) is named here.
        const core::UtilityPipelineCounts counts = core::utility_pipeline_counts();
        if (const std::uint64_t now = counts.loaded + counts.made; now != utility_pipelines_seen_) {
            std::cerr << "[pipelines] the renderer's own after the start: " << now - utility_pipelines_seen_
                      << " more by frame " << frame_index_ << "\n";
            utility_pipelines_seen_ = now;
        }
    }
    // Display and size changes apply here, between command-list recordings.
    // They wait for the GPU themselves, so they come before any per-slot state
    // below is touched.
    host_window::watch_render_config_file();
    reconcile_display_state();
    apply_pending_resize();
    begin_screenshot_frame();
    if (const bool fsr = fsr_generation_wanted(); fsr != fsr_swap_chain_ && !streamline_frame_open_) {
        recreate_swap_chain(fsr);
    }
    if (!streamline_frame_open_) {
        // Frame generation runs with DLSS on a GPU that runs it, or with AMD's swap chain, while it is chosen.
        const RenderConfig fg_cfg = get_render_config();
        set_frame_generation_running(fsr_swap_chain_ || (streamline::frame_generation_supported() && fg_cfg.frame_generation == 1u &&
                                                         fg_cfg.upscaler == 3u && streamline::dlss_supported()));
        // Reflex low latency runs whenever its plugin loaded (streamline_plugins.h), generating or not.
        {
            const DisplayWait waits;
            streamline::reflex_sleep();
        }
        streamline::marker(streamline::Marker::kSimulationStart);
        streamline_frame_open_ = true;
    }
    reconcile_hdr_output();
    apply_window_size();
    prepare_temporal_upscaler();
    report_upscaler();
    prepare_frame_generation();
    apply_dynamic_resolution();
    sync_post_process_settings();
    {
        // A hold of the temporal upscaler on generated frames: decided again when its settings changed, tried again
        // when its wait passed (the governor then measures generated frames again, not by the cost that held it).
        if (temporal_interp_hold_.lift_at_frame_start([this] { return temporal_interp_key() != temporal_interp_key_; },
                                                      galaxy::qpc_to_ns(galaxy::qpc_now()))) {
            frame_gpu_.reset_generated_ema();
            std::cerr << "[interp] temporal upscaling of generated frames tried again\n";
        }
        // A ring whose frames took over half their budget grows (UploadRing::wants_growth); one whose last 30 seconds
        // (and 600 frames) stayed under a quarter of it gives half of its memory back on a frame without the scene
        // (UploadRing::kQuietNs). Its new buffer is made on a worker and taken at a later boundary. Only that ring is made
        // again. --diagnostics ring-stress makes them all again (at the size each wants) every kRingStressFrames frames.
        // No wait for the GPU: a ring is made again as a new buffer, and the old one and its chunks go to the newest frame in
        // flight's retired list, released after that frame's fence, which is past every earlier frame's.
        const UploadRingSlot rings[] = {{&vertex_ring_, "vertex", kRingSegments, true},
                                        {&index_ring_, "index", kFramesInFlight, true},
                                        {&constant_ring_, "constant", kFramesInFlight, true},
                                        {&matrix_ring_, "matrix", kRingSegments, false}};
        if (const RingRemake due = upload_rings_due(rings, frame_index_, ring_growth_failed_); due != RingRemake::None) {
            const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::RingResize);
            std::vector<gpu::BufferRef> old;
            const unsigned newest = static_cast<unsigned>((frame_index_ + kFramesInFlight - 1u) % kFramesInFlight);
            const auto retire_old = [&] {
                for (gpu::BufferRef& buffer : old) {
                    retire_ring_.retire(newest, std::move(buffer), 0u, core::RetireRing::Release::Worker);
                }
                old.clear();
            };
            bool remade = false;
            try {
                remade = remake_upload_rings(device_.Get(), rings, due == RingRemake::All, ring_growth_failed_, old);
            } catch (...) {
                // A ring that could not be made again even at its old size: the buffers it let go may still be read by
                // the frames in flight, so they go to the retire ring as on success, never freed by the unwinding.
                retire_old();
                throw;
            }
            if (remade) {
                // The vertex and matrix rings share one segment counter and one fence for each segment (history_segment_,
                // history_segment_fence_). A ring made again is a new buffer, every segment of which is free; a ring that was not made
                // again (the vertex ring, when only the matrix ring grew) keeps the segments the frames in flight write and read, so
                // the counter and the fences stay as they are: with the counter at 0 and the fences gone, the next frame wrote the
                // segment a frame in flight was still drawing from (P-339).
                history_used_ = true;
            }
            retire_old();
        }
    }
    frame_slot_ = static_cast<unsigned>(frame_index_ % kFramesInFlight);
    // Wait only on the slot about to be reused.
    const std::uint64_t wait_val = fence_values_[frame_slot_];
    if (wait_val != 0u) {
        const bool timeline_slot_wait =
            galaxy::timeline::recording() && completed_fence_value() < wait_val;
        if (timeline_slot_wait) {
            galaxy::timeline::record(galaxy::timeline::Event::SlotWaitBegin, wait_val);
        }
        wait_for_fence_value(wait_val);
        if (timeline_slot_wait) {
            galaxy::timeline::record(galaxy::timeline::Event::SlotWaitEnd, wait_val);
        }
    }

    if (timestamp_pending_[frame_slot_] && timestamp_readback_ &&
        timestamp_frequency_ != 0) {
        const SIZE_T offset =
            static_cast<SIZE_T>(frame_slot_) * 2u * sizeof(std::uint64_t);
        const D3D12_RANGE read_range{
            offset, offset + 2u * sizeof(std::uint64_t)};
        void* mapped = nullptr;
        if (SUCCEEDED(timestamp_readback_->Map(0, &read_range, &mapped))) {
            const auto* timestamps =
                reinterpret_cast<const std::uint64_t*>(
                    static_cast<const std::byte*>(mapped) + offset);
            if (galaxy::timeline::recording() && timestamps[1] >= timestamps[0]) {
                // GPU ticks map onto QPC through a calibration pair refreshed
                // every 60 frames; the two clocks drift by parts per million.
                static std::uint64_t calibration_gpu = 0u;
                static std::uint64_t calibration_qpc = 0u;
                static unsigned calibration_age = 0u;
                if (calibration_qpc == 0u || ++calibration_age >= 60u) {
                    UINT64 gpu = 0u;
                    UINT64 cpu = 0u;
                    if (SUCCEEDED(queue_->GetClockCalibration(&gpu, &cpu))) {
                        calibration_gpu = gpu;
                        calibration_qpc = cpu;
                        calibration_age = 0u;
                    }
                }
                if (calibration_qpc != 0u && qpc_frequency_.QuadPart > 0) {
                    const double scale =
                        static_cast<double>(qpc_frequency_.QuadPart) /
                        static_cast<double>(timestamp_frequency_);
                    const auto to_qpc = [&](std::uint64_t gpu_ticks) {
                        const double delta = static_cast<double>(
                            static_cast<std::int64_t>(gpu_ticks - calibration_gpu));
                        return static_cast<std::uint64_t>(
                            static_cast<std::int64_t>(calibration_qpc) +
                            static_cast<std::int64_t>(delta * scale));
                    };
                    galaxy::timeline::record_at(galaxy::timeline::Event::GpuBegin,
                                            to_qpc(timestamps[0]), wait_val);
                    galaxy::timeline::record_at(galaxy::timeline::Event::GpuEnd,
                                            to_qpc(timestamps[1]), wait_val);
                }
            }
            if (timestamps[1] >= timestamps[0]) {
                const double gpu_ms =
                    static_cast<double>(timestamps[1] - timestamps[0]) *
                    1000.0 / static_cast<double>(timestamp_frequency_);
                telemetry_gpu_ms_ += gpu_ms;
                frame_gpu_.add(gpu_ms, frame_scene_drawn_[frame_slot_], frame_generated_[frame_slot_]);
                telemetry_gpu_by_place_[timestamp_list_place_[frame_slot_]] += gpu_ms;
                ++telemetry_gpu_by_place_count_[timestamp_list_place_[frame_slot_]];
                ++telemetry_gpu_samples_;
            }
            const D3D12_RANGE no_write{0, 0};
            timestamp_readback_->Unmap(0, &no_write);
        }
        timestamp_pending_[frame_slot_] = false;
    }
    if (pass_readback_ && pass_mark_count_[frame_slot_] > 1u) {
        const unsigned marks = pass_mark_count_[frame_slot_];
        const SIZE_T offset = static_cast<SIZE_T>(frame_slot_) * kGpuPassSlots * sizeof(std::uint64_t);
        const D3D12_RANGE read_range{offset, offset + marks * sizeof(std::uint64_t)};
        void* mapped = nullptr;
        if (SUCCEEDED(pass_readback_->Map(0, &read_range, &mapped))) {
            const auto* ticks = reinterpret_cast<const std::uint64_t*>(static_cast<const std::byte*>(mapped) + offset);
            pass_times_.add_frame(gpu_pass_ms(ticks, pass_marks_[frame_slot_].data(), marks - 1u,
                                              1000.0 / static_cast<double>(timestamp_frequency_)),
                                  frame_scene_drawn_[frame_slot_] && !frame_generated_[frame_slot_]);
            const D3D12_RANGE no_write{0, 0};
            pass_readback_->Unmap(0, &no_write);
        }
    }
    pass_mark_count_[frame_slot_] = 0u;
    if (stats_pending_[frame_slot_]) {
        const SIZE_T offset = static_cast<SIZE_T>(frame_slot_) * sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS);
        const D3D12_RANGE read_range{offset, offset + sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS)};
        void* mapped = nullptr;
        if (SUCCEEDED(stats_readback_->Map(0, &read_range, &mapped))) {
            const auto& s = *reinterpret_cast<const D3D12_QUERY_DATA_PIPELINE_STATISTICS*>(
                static_cast<const std::byte*>(mapped) + offset);
            telemetry_stats_.IAVertices += s.IAVertices;
            telemetry_stats_.IAPrimitives += s.IAPrimitives;
            telemetry_stats_.VSInvocations += s.VSInvocations;
            telemetry_stats_.CInvocations += s.CInvocations;
            telemetry_stats_.CPrimitives += s.CPrimitives;
            telemetry_stats_.PSInvocations += s.PSInvocations;
            telemetry_stats_.HSInvocations += s.HSInvocations;
            telemetry_stats_.DSInvocations += s.DSInvocations;
            telemetry_stats_.CSInvocations += s.CSInvocations;
            const D3D12_RANGE no_write{0, 0};
            stats_readback_->Unmap(0, &no_write);
        }
        stats_pending_[frame_slot_] = false;
    }
    const HRESULT allocator_reset_hr = allocators_[frame_slot_]->Reset();
    if (FAILED(allocator_reset_hr)) {
        dump_device_removal(device_.Get());
        d3d_check(allocator_reset_hr, "CommandAllocator Reset");
    }
    for (RecordList& record : record_lists_[frame_slot_]) {
        d3d_check(record.allocator->Reset(), "CommandAllocator Reset (chunk)");
    }
    record_used_[frame_slot_] = 0u;
    segments_used_ = 0u;
    frame_lists_.clear();
    const HRESULT command_reset_hr =
        command_list_->Reset(allocators_[frame_slot_].Get(), nullptr);
    if (FAILED(command_reset_hr)) {
        dump_device_removal(device_.Get());
        d3d_check(command_reset_hr, "CommandList Reset");
    }
    // The submission's first list: the matrix ring, decayed to the common state at the last one's end, goes to the
    // state the draws read it in, which the compose pass leaves it in (compose_rows_d3d12.cpp).
    if (matrix_ring_.writable()) {
        ComposeRowsD3D12::begin_submission(command_list_.Get(), static_cast<ID3D12Resource*>(matrix_ring_.resource()));
    }
    if (timestamp_query_heap_) {
        command_list_->EndQuery(
            timestamp_query_heap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
            frame_slot_ * 2u);
    }
    {
        // The page's timing is on for the frames begun while it is asked for (nothing is recorded or read otherwise).
        const bool timing = diagnostic_passes_ || gpu_timing_wanted_.load(std::memory_order_relaxed);
        if (timing && !pass_query_heap_) {
            ensure_pass_queries();
        }
        pass_times_.begin_frame(timing && pass_query_heap_);
    }
    pass_list_open_ = true;
    if (stats_query_heap_) {
        command_list_->BeginQuery(stats_query_heap_.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, frame_slot_);
    }
    {
        const GpuPass pass = current_pass_;
        current_pass_ = GpuPass::Count;
        gpu_pass(pass);
    }

    // A frame that wrote neither keeps appending, so the last walk's stay readable across present-only frames.
    if (history_used_) {
        history_segment_ = (history_segment_ + 1u) % kRingSegments;
        if (const std::uint64_t fence = history_segment_fence_[history_segment_]; fence != 0u) {
            const bool timed = galaxy::timeline::recording() && completed_fence_value() < fence;
            if (timed) {
                galaxy::timeline::record(galaxy::timeline::Event::HistoryWaitBegin, fence);
            }
            wait_for_fence_value(fence);
            if (timed) {
                galaxy::timeline::record(galaxy::timeline::Event::HistoryWaitEnd, fence);
            }
        }
        vertex_ring_.begin_frame(history_segment_);
        matrix_ring_.begin_frame(history_segment_);
    }
    history_begin_vertex_ = vertex_ring_.cursor();
    history_begin_matrix_ = matrix_ring_.cursor();
    index_ring_.begin_frame(frame_slot_);
    constant_ring_.begin_frame(frame_slot_);
    srv_ring_.begin_frame(frame_slot_);
    // What this slot gave up goes first: its fence has passed, and the reset may retire the sampler heap to it. GPU
    // allocations are released on the worker (release_worker.h): a release takes 1 to 2 ms of driver and kernel.
    retire_ring_.release(frame_slot_, [](std::function<void()> destroy) { release_later(std::move(destroy)); });
    reset_sampler_frame();
    bound_rt_aux_ = 0u;
    game_bloom_.trim_idle(frame_index_, kFramesInFlight);
    ambient_occlusion_.trim_idle(frame_index_, kFramesInFlight);
    trim_idle_effect_targets();
    // Keyed slots as a load's wipe covers the screen, never in play; a spare no key took in kIdleSteps of play, in play too
    // (TargetSweep).
    sweep_target_slots(target_sweep_.due(g_screen_covered.load(std::memory_order_relaxed)));

    // draw.post: a program reading motion registers only while a temporal upscaler makes it.
    set_mod_post_motion(temporal_ != nullptr && temporal_mode());

    // Bind both heaps for the entire frame: the one list-wide SetDescriptorHeaps unless a heap is replaced.
    srv_ring_.bind(command_list_.Get());
    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    encoder_.attach(command_list_.Get());
}

bool RendererD3D12::vblank_grid(std::int64_t& vblank, std::int64_t& period) const noexcept {
    return window_ != nullptr && host_window::vblank_grid(window_, vblank, period);
}

void RendererD3D12::refresh_display_rate(bool read_mode, bool ask) {
    // The mode's rate (whole hertz: 239 or 240 for 239.76), read when the display changes (the output's query reaches the
    // driver), made exact by the vblanks where they fit it (display_rate.h).
    if (read_mode && swap_chain_ != nullptr) {
        display_mode_hz_ = 0.0;
        Microsoft::WRL::ComPtr<IDXGIOutput> output;
        DXGI_OUTPUT_DESC desc{};
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        if (SUCCEEDED(swap_chain_->GetContainingOutput(&output)) && output != nullptr && SUCCEEDED(output->GetDesc(&desc)) &&
            EnumDisplaySettingsW(desc.DeviceName, ENUM_CURRENT_SETTINGS, &mode) != FALSE && mode.dmDisplayFrequency > 1u) {
            display_mode_hz_ = static_cast<double>(mode.dmDisplayFrequency);
        }
    }
    const double mode_hz = display_mode_hz_;
    std::int64_t vblank = 0;
    std::int64_t period = 0;
    const bool timed = vblank_grid(vblank, period);
    const DisplayRate rate = display_rate(mode_hz, timed ? timed_hz(period, qpc_frequency_.QuadPart) : 0.0);
    // A flip-model chain that may tear is what a variable refresh display needs to engage (DXGI_FEATURE_PRESENT_ALLOW_TEARING):
    // without it every present waits for a refresh, and the answer is fixed. DXGI says nothing of the display itself: the
    // presents prove it (G2.3.5 point 5, fed by report_dxgi_present).
    const bool variable = refresh_answer_.update(mode_hz, tearing_allowed_, ask, RefreshKind::kUnknown, 0.0);
    variable_refresh_ = variable;
    const double hz = variable ? refresh_answer_.cap_hz(mode_hz) : rate.hz;
    if (hz <= 1.0) {
        return;
    }
    if (!variable && std::abs(hz - display_refresh_hz_) >= 0.1) {
        std::cerr << "[display] refresh-hz=" << hz << (rate.grid ? " (vblanks)\n" : "\n");
    }
    display_refresh_hz_ = hz;
}

// The output the window is on, read at the first frame and again after a move to another monitor, a density change or a
// display mode change (Windows turning HDR on or off for the output is one): its colour space (HDR10 when Windows has HDR on
// for it), bits and luminances, through a new factory (read_output_hdr), so the HDR state is the current one. The refresh rate,
// which sets the pacing period, is read by refresh_display_rate right after. The change is logged once and published
// (publish_display_hdr); reconcile_hdr_output switches the swap chain at the next frame boundary.
void RendererD3D12::read_display_output() {
    if (swap_chain_ == nullptr || window_ == nullptr) {
        return;
    }
    const OutputHdr now = read_output_hdr(window_);
    if (!display_read_ || !(now == display_reading_)) {
        hdr_failed_ = false;  // another display, or its HDR mode changed: a switch that failed may work now
        if (now.known) {
            std::cerr << "[display] output " << (now.hdr ? "HDR" : "SDR") << ", colour space " << now.colour_space << ", " << now.bits
                      << " bits, peak " << now.peak_nits << " nits, full frame " << now.full_frame_nits << " nits, black "
                      << static_cast<double>(now.min_nits_10000) / 10000.0 << " nits" << '\n';
        } else {
            std::cerr << "[display] output not described by DXGI: taken as SDR\n";
        }
    }
    display_reading_ = now;
    display_read_ = true;
    // Whether the display takes HDR with Windows HDR off, and a display turned off outside the game (os_hdr.h).
    os_display_ = os_hdr::read(now.monitor);
    os_hdr::display_changed();
    publish_display_hdr();
}

// What the settings page and the logs know of HDR: the display is in HDR mode and the post chain, which writes the last
// pass, is here to encode for it.
void RendererD3D12::publish_display_hdr() {
    DisplayHdr hdr{};
    hdr.available = display_reading_.hdr && swap_chain_ != nullptr && post_process_.ready();
    hdr.switchable = !display_reading_.hdr && os_display_.supported && !os_display_.blocked && swap_chain_ != nullptr && post_process_.ready();
    hdr.active = hdr_active_;
    hdr.ten_bit = ten_bit_active_;
    hdr.peak_nits = display_reading_.known && display_reading_.hdr ? display_reading_.peak_nits : 0u;
    hdr.full_frame_nits = display_reading_.known && display_reading_.hdr ? display_reading_.full_frame_nits : 0u;
    hdr.min_nits_10000 = display_reading_.known && display_reading_.hdr ? display_reading_.min_nits_10000 : 0u;
    set_display_hdr(hdr);
}

// Frame boundary: the swap chain is HDR10 while HDR is on in the settings and the display is in HDR mode. Frame generation
// takes the picture as the swap chain has it: AMD's chain reads the transfer function from the colour space (ST 2084) and the
// luminance from the metadata, DLSS's from the swap chain, and the HUD-less picture is written by the same pass into the
// swap chain's format (present_fg_hudless); the context is made again for a new format (prepare_frame_generation). The
// paper white and the display's peak only change the last write's constants (and the metadata), not the chain.
void RendererD3D12::reconcile_hdr_output() {
    if (swap_chain_ == nullptr || rtv_heap_ == nullptr) {
        return;
    }
    if (!display_read_) {
        read_display_output();
    }
    const RenderConfig cfg = get_render_config();
    const DisplayHdr display = get_display_hdr();
    // Windows HDR follows the game's wish for the window's display: on while the picture can be HDR (os_hdr.h). A hidden
    // start (a test's) never switches the display.
    const bool os_wanted = cfg.hdr && post_process_.ready() && (display.available || display.switchable) &&
                           !host_window::hidden_window_mode_enabled();
    if (!os_hdr_asked_ || os_wanted != os_hdr_wanted_ || display_reading_.monitor != os_hdr_monitor_) {
        os_hdr_asked_ = true;
        os_hdr_wanted_ = os_wanted;
        os_hdr_monitor_ = display_reading_.monitor;
        os_hdr::want(os_hdr_monitor_, os_wanted);
    }
    const bool wanted = hdr_output_wanted(cfg, display) && post_process_.ready();
    const PostOutput levels = post_output_for(cfg, display);
    if (!wanted) {
        hdr_failed_ = false;
    }
    if (wanted != hdr_active_) {
        if ((wanted && hdr_failed_) || !set_swap_chain_hdr(wanted, levels)) {
            return;
        }
    } else if (wanted && levels != hdr_output_) {
        apply_hdr_metadata(levels);
        // The calibration's levels change with each step of its slider: logged as it ends.
        if (levels.pattern == HdrPattern::None && !hdr_calibration().active) {
            std::cerr << "[hdr] on peak " << levels.peak_nits << " nits paper " << levels.paper_white_nits << " black "
                      << hdr_black_nits(levels.black) << '\n';
        }
        hdr_output_ = levels;
    }
    // 10-bit SDR where it is asked for: not with HDR10 (10 bits already); the post chain's R10G10B10A2 pipelines first.
    const bool ten_wanted = !hdr_active_ && cfg.ten_bit_output && post_process_.ready();
    if (!ten_wanted) {
        ten_bit_failed_ = false;
    }
    if (ten_wanted != ten_bit_active_ && !(ten_wanted && ten_bit_failed_)) {
        (void)set_swap_chain_ten_bit(ten_wanted);
    }
    if (display.active != hdr_active_ || display.ten_bit != ten_bit_active_) {
        publish_display_hdr();
    }
}

bool RendererD3D12::resize_swap_chain_format(DXGI_FORMAT format, const DXGI_SWAP_CHAIN_DESC1& current, const char* what) {
    // A size or format change, between frames: its wait for the GPU is named apart from play's (gpu_drains.h).
    const gpu_drains::BetweenFrames between_frames;
    wait_for_gpu();
    for (auto& buffer : backbuffers_) {
        buffer.Reset();
    }
    const HRESULT resized = swap_chain_->ResizeBuffers(kSwapChainBuffers, current.Width, current.Height, format, current.Flags);
    if (FAILED(resized)) {
        // The buffers are released already: this is as fatal as a failed resize.
        dump_device_removal(device_.Get());
        d3d_check(resized, what);
        return false;
    }
    const UINT stride = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE h = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    for (unsigned i = 0; i < kSwapChainBuffers; ++i) {
        d3d_check(swap_chain_->GetBuffer(i, IID_PPV_ARGS(&backbuffers_[i])), what);
        device_->CreateRenderTargetView(backbuffers_[i].Get(), nullptr, h);
        h.ptr += stride;
    }
    return true;
}

bool RendererD3D12::set_swap_chain_ten_bit(bool ten_bit) {
    Microsoft::WRL::ComPtr<IDXGISwapChain3> chain3;
    DXGI_SWAP_CHAIN_DESC1 current{};
    if (FAILED(swap_chain_.As(&chain3)) || FAILED(swap_chain_->GetDesc1(&current))) {
        return false;
    }
    if (ten_bit && !post_process_.prepare_hdr()) {
        ten_bit_failed_ = true;
        return false;
    }
    if (!resize_swap_chain_format(ten_bit ? DXGI_FORMAT_R10G10B10A2_UNORM : kBackbufferFormat, current, "ResizeBuffers (10-bit)")) {
        return false;
    }
    // The 10-bit buffers must present in the sRGB colour space here: else back to 8 bits.
    UINT support = 0u;
    if (ten_bit && (FAILED(chain3->CheckColorSpaceSupport(DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709, &support)) ||
                    (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) == 0u)) {
        std::cerr << "[output] the swap chain cannot present 10-bit SDR here: staying 8-bit\n";
        ten_bit_failed_ = true;
        if (!resize_swap_chain_format(kBackbufferFormat, current, "ResizeBuffers (8-bit)")) {
            return false;
        }
        ten_bit = false;
    }
    if (FAILED(chain3->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709))) {
        std::cerr << "[output] SetColorSpace1 failed\n";
    }
    ten_bit_active_ = ten_bit;
    std::cerr << (ten_bit ? "[output] 10-bit SDR\n" : "[output] 8-bit SDR\n");
    publish_display_hdr();
    return ten_bit_active_ || !ten_bit_failed_;
}

bool RendererD3D12::set_swap_chain_hdr(bool hdr, const PostOutput& levels) {
    Microsoft::WRL::ComPtr<IDXGISwapChain3> chain3;
    DXGI_SWAP_CHAIN_DESC1 current{};
    if (FAILED(swap_chain_.As(&chain3)) || FAILED(swap_chain_->GetDesc1(&current))) {
        return false;
    }
    if (hdr) {
        // The output must take the colour space for presenting, and the post chain's last writes exist for the new format.
        UINT support = 0u;
        if (FAILED(chain3->CheckColorSpaceSupport(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020, &support)) ||
            (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) == 0u) {
            std::cerr << "[hdr] the swap chain cannot present HDR10 here: staying SDR\n";
            hdr_output_ = PostOutput{};
            hdr_failed_ = true;
            return false;
        }
        if (!post_process_.prepare_hdr()) {
            hdr_failed_ = true;
            return false;
        }
    }
    if (!resize_swap_chain_format(hdr ? DXGI_FORMAT_R10G10B10A2_UNORM : kBackbufferFormat, current, "ResizeBuffers (HDR)")) {
        return false;
    }
    // HDR10's buffers take over a 10-bit SDR chain's; one turned off leaves 8 bits, which reconcile_hdr_output follows.
    ten_bit_active_ = false;
    if (FAILED(chain3->SetColorSpace1(hdr ? DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709))) {
        std::cerr << "[hdr] SetColorSpace1 failed\n";
    }
    if (hdr) {
        apply_hdr_metadata(levels);
    } else {
        (void)swap_chain_->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_NONE, 0u, nullptr);
    }
    hdr_active_ = hdr;
    hdr_output_ = hdr ? levels : PostOutput{};
    if (hdr) {
        std::cerr << "[hdr] on peak " << levels.peak_nits << " nits paper " << levels.paper_white_nits << '\n';
    } else {
        std::cerr << "[hdr] off\n";
    }
    publish_display_hdr();
    return true;
}

void RendererD3D12::apply_hdr_metadata(const PostOutput& levels) {
    const HdrMetadata m = hdr10_metadata(get_display_hdr(), levels);
    const auto chromaticity = [](float value) { return static_cast<UINT16>(std::lround(value * 50000.0f)); };
    DXGI_HDR_METADATA_HDR10 meta{};
    meta.RedPrimary[0] = chromaticity(m.red[0]);
    meta.RedPrimary[1] = chromaticity(m.red[1]);
    meta.GreenPrimary[0] = chromaticity(m.green[0]);
    meta.GreenPrimary[1] = chromaticity(m.green[1]);
    meta.BluePrimary[0] = chromaticity(m.blue[0]);
    meta.BluePrimary[1] = chromaticity(m.blue[1]);
    meta.WhitePoint[0] = chromaticity(m.white[0]);
    meta.WhitePoint[1] = chromaticity(m.white[1]);
    meta.MaxMasteringLuminance = static_cast<UINT>(std::lround(m.max_luminance));
    meta.MinMasteringLuminance = static_cast<UINT>(std::lround(m.min_luminance * 10000.0f));
    meta.MaxContentLightLevel = static_cast<UINT16>(std::min(std::lround(m.max_content_light), 65535L));
    meta.MaxFrameAverageLightLevel = static_cast<UINT16>(std::min(std::lround(m.max_frame_average_light), 65535L));
    if (FAILED(swap_chain_->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_HDR10, sizeof(meta), &meta))) {
        std::cerr << "[hdr] SetHDRMetaData failed\n";
    }
}

// The frame's picture as the SDR window would show it, for a capture (screenshots and test pictures stay SDR whatever the
// swap chain is): the post chain's last write run again into an 8-bit target of the swap chain's size.
ID3D12Resource* RendererD3D12::hdr_capture_picture(const DisplayTexture& source, const D3D12_VIEWPORT& viewport) {
    hdr_capture_used_step_ = idle_clock();
    if (!hdr_capture_target_ || hdr_capture_target_->GetDesc().Width != host_window::backbuffer_width ||
        hdr_capture_target_->GetDesc().Height != host_window::backbuffer_height) {
        if (hdr_capture_target_) {
            retire_resource(std::move(hdr_capture_target_));  // P-028: no GPU drain
        }
        hdr_capture_target_.Reset();
        if (!hdr_capture_rtv_heap_) {
            D3D12_DESCRIPTOR_HEAP_DESC dhd{};
            dhd.NumDescriptors = 1;
            dhd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            if (FAILED(device_->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&hdr_capture_rtv_heap_)))) {
                return nullptr;
            }
        }
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = host_window::backbuffer_width;
        rd.Height = host_window::backbuffer_height;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = kBackbufferFormat;
        rd.SampleDesc.Count = 1;
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE cv{};
        cv.Format = kBackbufferFormat;
        cv.Color[3] = 1.0f;
        if (FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::ColorWrite, &cv,
                                  IID_PPV_ARGS(&hdr_capture_target_)))) {
            return nullptr;
        }
        hdr_capture_target_->SetName(L"HDR capture (SDR picture)");
        device_->CreateRenderTargetView(hdr_capture_target_.Get(), nullptr, hdr_capture_rtv_heap_->GetCPUDescriptorHandleForHeapStart());
    }
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = hdr_capture_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    constexpr float kBlack[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    command_list_->ClearRenderTargetView(rtv, kBlack, 0, nullptr);
    command_list_->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    srv_ring_.bind(command_list_.Get());
    post_process_.record(command_list_.Get(), srv_ring_, source.texture.Get(), source.width, source.height, rtv, viewport,
                         frame_index_, kFramesInFlight, capture_output(hdr_output_, ::galaxy::diagnosing(::galaxy::kDiagnoseHdrHighlights)));
    invalidate_draw_bindings();
    return hdr_capture_target_.Get();
}

UINT RendererD3D12::present_sync_interval(unsigned configured, float max_fps) {
    const bool game_frame = std::exchange(present_game_frame_, false);
    // While the presents' proof holds the presents, the configured interval (each present at a refresh), as under variable.
    return dxgi_sync_interval(configured, variable_refresh_ || refresh_probe_hz_ > 0.0, display_refresh_hz_, max_fps, game_frame,
                              [this] { return interpolation_mode(); });
}

void RendererD3D12::present_to_swap_chain() {
    // A covered window (the last present said DXGI_STATUS_OCCLUDED): the frame is drawn and submitted as always, but nothing is
    // presented; the render thread's probe (probe_occlusion, every 100 ms) clears the state when the window shows again. Not
    // under frame generation, whose presents belong to its library.
    if (occluded_.load(std::memory_order_relaxed) && !frame_generation_running() && !fsr_swap_chain_) {
        present_game_frame_ = false;
        streamline_frame_open_ = false;
        return;
    }
    // Automatic-rate interpolation needs the display clock even with VSync and diagnostics off.
    // Also at once when the window has moved to another monitor (or its density or the display mode changed), whose rate,
    // colour space and HDR state may differ: read again, and only what differs is acted on.
    const bool display_moved = host_window::monitor_changed.exchange(false, std::memory_order_acq_rel);
    if (display_moved) {
        read_display_output();
    }
    // The rate twice a second on the clock, whatever the present rate (an unlimited one presents thousands a second); at
    // once when the window's way to the display changed (g_display_recheck, G2.3.5 point 5) or the presents' proof answered.
    const bool recheck = g_display_recheck.exchange(false, std::memory_order_acq_rel);
    if (display_refresh_.due() || display_moved || recheck || refresh_answer_.changed(tearing_allowed_)) {
        refresh_display_rate(display_moved || display_mode_hz_ == 0.0, display_moved || recheck);
    }
    const RenderConfig cfg = get_render_config();
    const bool generating = frame_generation_running();
    // The presents' proof: presents held at the probe rate, with VSync on, on the game's own chain; not where its probe
    // rate would hold the game's steps back (variable_refresh.h probe_keeps_steps, as on Vulkan).
    refresh_probe_hz_ = refresh_answer_.probe(tearing_allowed_, cfg.vsync_interval != 0u && !generating && !fsr_swap_chain_,
                                              probe_keeps_steps(display_refresh_hz_, static_cast<double>(kGameStepsPerSecond)));
    // With frame generation the sync interval is 0 or 1 (Streamline paces the generated frames).
    const UINT vsync = generating ? std::min(1u, cfg.vsync_interval)
                                  : present_sync_interval(std::min(2u, cfg.vsync_interval), cfg.max_fps);
    const UINT present_flags =
        vsync == 0u && tearing_allowed_ && !generating && !fsr_swap_chain_ ? DXGI_PRESENT_ALLOW_TEARING : 0u;
    // Interpolation presents on its own slot clock.
    // On a variable refresh display with VSync on the pacer holds every present whole under the cap (paced_present_rate),
    // and at the probe rate while the presents' proof runs; a frame under the cap goes out as soon as it is ready.
    const float paced_fps = paced_proof_rate(
        paced_present_rate(presented_max_fps(cfg), cfg.vsync_interval, variable_refresh_, display_refresh_hz_), refresh_probe_hz_);
    const bool hold = refresh_probe_hz_ > 0.0 || (variable_refresh_ && cfg.vsync_interval != 0u);
    const double pace_wait_ms = interpolation_mode()
        ? 0.0
        : present_pacer_.pace(variable_refresh_ || hold ? 0u : cfg.vsync_interval, paced_fps, hold);
    const std::int64_t held = hold ? held_period(paced_fps, qpc_frequency_.QuadPart) : 0;
    if (trace_present_stats_enabled()) {
        telemetry_pace_wait_ms_ += pace_wait_ms;
        telemetry_pace_wait_max_ms_ = std::max(telemetry_pace_wait_max_ms_, pace_wait_ms);
    }
    const bool collect_present_telemetry = trace_present_stats_enabled();
    LARGE_INTEGER present_start{};
    LARGE_INTEGER present_end{};
    if (collect_present_telemetry) {
        QueryPerformanceCounter(&present_start);
    }
    static std::uint64_t timeline_present_ordinal = 0u;
    const bool timeline_present = galaxy::timeline::recording();
    if (timeline_present) {
        galaxy::timeline::record(galaxy::timeline::Event::PresentBegin,
                             ++timeline_present_ordinal, vsync);
    }
    {
        // The target rate: dynamic multi frame generation reaches it, a fixed multiplier is the
        // largest multiple of 60 at or below it.
        // Only while the game shows play (no menu, window or full-screen page: render_config.h), as NVIDIA's guide
        // asks; otherwise its own frames alone.
        unsigned generated = 0u;
        if (generating && frame_generation_allowed()) {
            const double rate = present_frame_rate(cfg.max_fps, cfg.vsync_interval, display_refresh_hz_);
            // An unlimited rate takes every frame the library makes.
            const long most = static_cast<long>(streamline::frame_generation_max());
            const double multiple = std::isfinite(rate) ? std::min(rate / kGameStepRate + 1e-3, static_cast<double>(most) + 1.0)
                                                        : static_cast<double>(most) + 1.0;
            generated = static_cast<unsigned>(std::clamp<long>(static_cast<long>(multiple) - 1, 1, most));
        }
        streamline::set_frame_generation(generated, streamline::frame_generation_dynamic(),
                                         cfg.max_fps > 0.0f && std::isfinite(cfg.max_fps) ? cfg.max_fps : 0.0f);
    }
    if (fsr_swap_chain_) {
        fsr_generation_.configure(swap_chain_.Get(), generating && frame_generation_allowed(), fg_hudless_ready_ ? fg_hudless_target_.Get() : nullptr,
                                  fg_hudless_common_, fsr_rect_[0], fsr_rect_[1], fsr_rect_[2], fsr_rect_[3]);
        fg_hudless_ready_ = false;
    }
    streamline::marker(streamline::Marker::kPresentStart);
    // The display's own signal that a frame may be queued, awaited asleep (never a poll) and bounded, so a display that stopped
    // never holds the render thread. Not when presenting at once with no wait for the display (vsync off), and not on a chain
    // that frame generation replaced. With one present in flight it holds a picture drawn early for its refresh
    // (RenderCore's display lead) until the one before it is shown.
    DxgiPresent model_present{std::exchange(present_moment_, 0), galaxy::qpc_now(), 0};
    if (latency_wait_ != nullptr && vsync != 0u && !generating && !fsr_swap_chain_ && !present_skipped_) {
        const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::Acquire);
        const DisplayWait waits;
        if (timeline_present) {
            galaxy::timeline::record(galaxy::timeline::Event::AcquireBegin);
        }
        if (WaitForSingleObjectEx(latency_wait_, 100u, TRUE) == WAIT_TIMEOUT && ++latency_timeouts_ <= 4u) {
            std::cerr << "[present] the frame latency object did not signal within 100 ms\n";
        }
        if (timeline_present) {
            galaxy::timeline::record(galaxy::timeline::Event::AcquireEnd);
        }
    }
    model_present.call = galaxy::qpc_now();
    // No pipeline creation spans the Present (core/present_gate.h).
    // Out of play a Present waits for them a bounded time and is not made past it (core::PresentGate::
    // begin_present_within): the frame goes on, the picture before stays. Not with frame generation, whose chain counts
    // every Present. A Present not made signals no frame latency object: the next frame does not wait for it.
    HRESULT present_hr = S_OK;
    const bool may_skip = !generating && !fsr_swap_chain_ && !core::gPresentGate.in_play();
    present_skipped_ = may_skip && !core::gPresentGate.begin_present_within(kOutOfPlayPresentWait);
    if (!present_skipped_) {
        if (!may_skip) {
            core::gPresentGate.begin_present();
        }
        // A picture the test asked of this frame: the frame AMD makes between the last one and it, too.
        CaptureReadback made{};
        const UINT made_pitch = (host_window::backbuffer_width * 4u + 255u) & ~255u;
        const std::string made_path = std::exchange(generated_capture_path_, {});
        if (!made_path.empty() && fsr_swap_chain_ && generating) {
            made = capture_readback(static_cast<UINT64>(made_pitch) * host_window::backbuffer_height, L"generated frame capture");
            fsr_generation_.copy_next(made.buffer.Get(), made_pitch);
        }
        {
            const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::Present);
            const DisplayWait waits;
            present_hr = swap_chain_->Present(vsync, present_flags);
        }
        core::gPresentGate.end_present();
        // Copied on this queue inside the Present: written with the next frame's fence.
        if (made.buffer && fsr_generation_.copied()) {
            captures_.recorded({std::move(made), 0u, made_path, host_window::backbuffer_width, host_window::backbuffer_height, made_pitch,
                                hdr_active_ || ten_bit_active_ ? Captures::Form::TenBit : Captures::Form::Rgba8});
        }
        galaxy::timeline::note_present(core::gPresentGate.in_play());
    }
    if (generating && collect_present_telemetry) {
        // What frame generation sends to the display per frame here, every ten seconds.
        static UINT last_count = 0u;
        static unsigned frames = 0u;
        static galaxy::ClockInterval report{10'000};
        ++frames;
        if (report.due()) {
            UINT count = 0u;
            if (SUCCEEDED(swap_chain_->GetLastPresentCount(&count))) {
                std::cerr << "[frame-generation] swap chain presents per frame "
                          << static_cast<double>(count - last_count) / static_cast<double>(frames) << '\n';
                last_count = count;
            }
            frames = 0u;
        }
    }
    streamline::marker(streamline::Marker::kPresentEnd);
    streamline_frame_open_ = false;
    if (!present_skipped_) {
        occluded_.store(present_hr == DXGI_STATUS_OCCLUDED, std::memory_order_relaxed);
    }
    if (timeline_present) {
        galaxy::timeline::record(galaxy::timeline::Event::PresentEnd,
                             timeline_present_ordinal);
        // The OS's own record of which refresh showed which present.
        DXGI_FRAME_STATISTICS statistics{};
        // An occluded or not yet displayed swap chain reports a zero
        // sync time; that is no timeline instant.
        if (SUCCEEDED(swap_chain_->GetFrameStatistics(&statistics)) &&
            statistics.SyncQPCTime.QuadPart != 0) {
            galaxy::timeline::record_at(
                galaxy::timeline::Event::DisplayStats,
                static_cast<std::uint64_t>(statistics.SyncQPCTime.QuadPart),
                (static_cast<std::uint64_t>(statistics.PresentCount) << 32u) |
                    statistics.PresentRefreshCount,
                statistics.SyncRefreshCount);
        }
        // The compositor's timing twice a second, at any present rate.
        static galaxy::ClockInterval dwm_look{500, true};
        if (dwm_look.due()) {
            using DwmTimingFn = HRESULT(WINAPI*)(HWND, DWM_TIMING_INFO*);
            static const DwmTimingFn dwm_timing = [] {
                const HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
                return dwm == nullptr ? nullptr
                    : reinterpret_cast<DwmTimingFn>(
                          GetProcAddress(dwm, "DwmGetCompositionTimingInfo"));
            }();
            DWM_TIMING_INFO timing{};
            timing.cbSize = sizeof(timing);
            if (dwm_timing != nullptr && SUCCEEDED(dwm_timing(nullptr, &timing)) &&
                timing.qpcVBlank != 0u) {
                galaxy::timeline::record_at(galaxy::timeline::Event::VBlank, timing.qpcVBlank,
                                        timing.qpcRefreshPeriod);
            }
        }
    }
    if (FAILED(present_hr)) {
        dump_device_removal(device_.Get());
        d3d_check(present_hr, "Present");
    }
    {
        std::int64_t vblank = 0, period = 0;
        report_dxgi_present(swap_chain_.Get(), !generating && !fsr_swap_chain_ && !present_skipped_ && present_hr == S_OK,
                            vblank_grid(vblank, period) ? period : 0, display_model_, model_present, refresh_answer_, held);
    }
    {
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        swap_present_qpc_ = now.QuadPart;
        if (present_rate_.note(now.QuadPart, qpc_frequency_.QuadPart,
                               pictures_per_present(generating, frame_generation_allowed(), fsr_swap_chain_, streamline::frames_presented()))) {
            measured_present_hz_.store(present_rate_.presents_hz(), std::memory_order_relaxed);
            host_window::note_present_rate(present_rate_);
        }
    }
    if (collect_present_telemetry) {
        QueryPerformanceCounter(&present_end);
        DXGI_FRAME_STATISTICS shown{};
        if (SUCCEEDED(swap_chain_->GetFrameStatistics(&shown)) &&
            shown.PresentCount != last_stats_present_count_) {
            if (last_stats_present_count_ != 0u &&
                shown.PresentCount == last_stats_present_count_ + 1u) {
                const UINT refreshes =
                    shown.PresentRefreshCount - last_stats_present_refresh_count_;
                ++telemetry_shown_refreshes_[std::min<UINT>(refreshes, 4u)];
            }
            last_stats_present_count_ = shown.PresentCount;
            last_stats_present_refresh_count_ = shown.PresentRefreshCount;
        }
    }

    if (collect_present_telemetry && qpc_frequency_.QuadPart != 0) {
        const double present_ms =
            static_cast<double>(
                present_end.QuadPart - present_start.QuadPart) *
            1000.0 / static_cast<double>(qpc_frequency_.QuadPart);
        telemetry_present_ms_ += present_ms;
        telemetry_present_max_ms_ =
            std::max(telemetry_present_max_ms_, present_ms);

        if (telemetry_window_start_qpc_ == 0) {
            telemetry_window_start_qpc_ = present_end.QuadPart;
            telemetry_new_pictures_start_ = display_present_stats().new_pictures_shown;
            telemetry_pictures_made_start_ = pictures_made();
        }
        if (last_present_qpc_ != 0) {
            const double interval_ms =
                static_cast<double>(
                    present_end.QuadPart - last_present_qpc_) *
                1000.0 / static_cast<double>(qpc_frequency_.QuadPart);
            telemetry_interval_ms_ += interval_ms;
            ++telemetry_interval_count_;
            telemetry_interval_max_ms_ =
                std::max(telemetry_interval_max_ms_, interval_ms);
        }
        last_present_qpc_ = present_end.QuadPart;
        ++telemetry_present_count_;

        const double elapsed_seconds =
            static_cast<double>(
                present_end.QuadPart - telemetry_window_start_qpc_) /
            static_cast<double>(qpc_frequency_.QuadPart);
        if (elapsed_seconds >= 2.0) {
            const auto progress = display_present_stats();
            const auto produced_copies = pictures_made();
            const double present_fps =
                static_cast<double>(telemetry_present_count_) /
                elapsed_seconds;
            const double interval_avg =
                telemetry_interval_count_ != 0u
                    ? telemetry_interval_ms_ /
                          static_cast<double>(telemetry_interval_count_)
                    : 0.0;
            const double present_avg =
                telemetry_present_ms_ /
                static_cast<double>(telemetry_present_count_);
            const double pace_wait_avg =
                telemetry_pace_wait_ms_ /
                static_cast<double>(telemetry_present_count_);
            const double gpu_avg =
                telemetry_gpu_samples_ != 0
                    ? telemetry_gpu_ms_ /
                          static_cast<double>(telemetry_gpu_samples_)
                    : 0.0;
            // cerr is unit-buffered: the record is assembled first so it is one write, not one per field.
            std::ostringstream message;
            message
                << "[present-stats] fps=" << present_fps
                << " new-picture-hz="
                << static_cast<double>(progress.new_pictures_shown - telemetry_new_pictures_start_) / elapsed_seconds
                << " pictures-made-hz="
                << static_cast<double>(produced_copies - telemetry_pictures_made_start_) / elapsed_seconds
                << " new-pictures-total=" << progress.new_pictures_shown
                << " pictures-made-total=" << produced_copies
                << " steady-ns=" << std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()
                << " frame-ms(avg/max)=" << interval_avg << "/"
                << telemetry_interval_max_ms_
                << " pace-wait-ms(avg/max)=" << pace_wait_avg << "/"
                << telemetry_pace_wait_max_ms_
                << " present-ms(avg/max)=" << present_avg << "/"
                << telemetry_present_max_ms_
                << " vsync=" << vsync
                << " present-flags=" << present_flags
                << " remote-session="
                << (GetSystemMetrics(SM_REMOTESESSION) != 0 ? 1 : 0)
                << " gpu-timing=" << (false ? "disabled" :
                    telemetry_gpu_samples_ == 0u ? "pending" : "measured")
                << " gpu-ms(avg)=";
            if (telemetry_gpu_samples_ != 0u) message << gpu_avg;
            else message << "unavailable";
            message
                << " gpu-samples=" << telemetry_gpu_samples_
                << " gpu-total-ms=" << telemetry_gpu_ms_
                << " gpu-by-list-ms=";
            for (unsigned place = 0; place < kGpuListPlaces; ++place) {
                message << (place == 0 ? "" : "/")
                        << (telemetry_gpu_by_place_count_[place] != 0u
                                ? telemetry_gpu_by_place_[place] / telemetry_gpu_by_place_count_[place]
                                : 0.0);
            }
            if (pass_query_heap_) {
                // Each pass's ms a timed frame (gpu_pass_times.h).
                message << pass_times_.take_window_field();
                const double presents = static_cast<double>(std::max<std::uint64_t>(telemetry_present_count_, 1u));
                const D3D12_QUERY_DATA_PIPELINE_STATISTICS& st = telemetry_stats_;
                message << " gpu-stats=vs:" << static_cast<double>(st.VSInvocations) / presents
                        << ",hs:" << static_cast<double>(st.HSInvocations) / presents
                        << ",ds:" << static_cast<double>(st.DSInvocations) / presents
                        << ",prims:" << static_cast<double>(st.CPrimitives) / presents
                        << ",ps:" << static_cast<double>(st.PSInvocations) / presents
                        << ",cs:" << static_cast<double>(st.CSInvocations) / presents;
                telemetry_stats_ = {};
            }
            message
                << " post-frames-total=" << post_process_.status().frames
                << " aa-wanted-frames-total=" << post_process_.status().aa_wanted_frames
                << " smaa-frames-total=" << post_process_.status().smaa_frames
                << " fxaa-frames-total=" << post_process_.status().fxaa_frames
                << " aa-skipped-frames-total=" << post_process_.status().aa_skipped_frames
                << " refresh-hz=" << display_refresh_hz_
                << " shown-refreshes(0/1/2/3/4+)="
                << telemetry_shown_refreshes_[0] << '/'
                << telemetry_shown_refreshes_[1] << '/'
                << telemetry_shown_refreshes_[2] << '/'
                << telemetry_shown_refreshes_[3] << '/'
                << telemetry_shown_refreshes_[4]
                << '\n';
            std::cerr << message.str();
            telemetry_shown_refreshes_ = {};

            telemetry_window_start_qpc_ = present_end.QuadPart;
            telemetry_new_pictures_start_ = progress.new_pictures_shown;
            telemetry_pictures_made_start_ = produced_copies;
            telemetry_present_count_ = 0;
            telemetry_interval_count_ = 0;
            telemetry_interval_ms_ = 0.0;
            telemetry_interval_max_ms_ = 0.0;
            telemetry_present_ms_ = 0.0;
            telemetry_present_max_ms_ = 0.0;
            telemetry_pace_wait_ms_ = 0.0;
            telemetry_pace_wait_max_ms_ = 0.0;
            telemetry_gpu_ms_ = 0.0;
            telemetry_gpu_by_place_.fill(0.0);
            telemetry_gpu_by_place_count_.fill(0u);
            telemetry_gpu_samples_ = 0;
        }
    }

    if (!window_shown_ && window_ != nullptr &&
        !host_window::hidden_window_mode_enabled()) {
        window_shown_ = true;
        host_window::show_window(window_);
    }
}

std::uint64_t RendererD3D12::end_frame(
    bool present_swap_chain,
    SubmissionCallback on_submitted,
    void* submission_context,
    bool generated) {
    if (timestamp_query_heap_ && timestamp_readback_) {
        command_list_->EndQuery(
            timestamp_query_heap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
            frame_slot_ * 2u + 1u);
        command_list_->ResolveQueryData(
            timestamp_query_heap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
            frame_slot_ * 2u, 2u, timestamp_readback_.Get(),
            static_cast<UINT64>(frame_slot_) * 2u * sizeof(std::uint64_t));
    }
    if (pass_query_heap_ && pass_mark_count_[frame_slot_] != 0u) {
        unsigned& marks = pass_mark_count_[frame_slot_];
        command_list_->EndQuery(pass_query_heap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
                                frame_slot_ * kGpuPassSlots + marks);
        pass_marks_[frame_slot_][marks++] = GpuPass::Count;
        command_list_->ResolveQueryData(pass_query_heap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
                                        frame_slot_ * kGpuPassSlots, marks, pass_readback_.Get(),
                                        static_cast<UINT64>(frame_slot_) * kGpuPassSlots * sizeof(std::uint64_t));
    }
    pass_list_open_ = false;
    if (stats_query_heap_) {
        command_list_->EndQuery(stats_query_heap_.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, frame_slot_);
        command_list_->ResolveQueryData(stats_query_heap_.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, frame_slot_, 1u,
                                        stats_readback_.Get(),
                                        static_cast<UINT64>(frame_slot_) *
                                            sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS));
        stats_pending_[frame_slot_] = true;
    }
    // The frame's tables go into the heap before the GPU can read them.
    srv_ring_.flush();
    // Heaps the descriptor ring replaced while it grew: freed once this frame's submission has completed.
    for (Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>& replaced : srv_ring_.take_replaced()) {
        retire_ring_.retire(frame_slot_, std::move(replaced), 0u, core::RetireRing::Release::Worker);
    }
    const HRESULT close_hr = command_list_->Close();
    if (FAILED(close_hr)) {
        dump_device_removal(device_.Get());
        d3d_check(close_hr, "CommandList Close");
    }
    // The textures the copy queue wrote and this frame names are acquired first (the queue waits for the copy fence).
    submit_lists_.clear();
    if (mirrored_store_ != nullptr) {
        if (ID3D12CommandList* const acquire = mirrored_store_->backend().submit_uploads(queue_.Get())) {
            submit_lists_.push_back(acquire);
        }
    }
    // The lists a recorded pass cut the frame into (parallel_record_begin), then the frame's last.
    submit_lists_.insert(submit_lists_.end(), frame_lists_.begin(), frame_lists_.end());
    submit_lists_.push_back(command_list_.Get());
    if (present_swap_chain) {
        streamline::marker(streamline::Marker::kSimulationEnd);
        streamline::marker(streamline::Marker::kRenderSubmitStart);
    }
    {
        const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::Submit);
        queue_->ExecuteCommandLists(static_cast<UINT>(submit_lists_.size()), submit_lists_.data());
    }
    if (present_swap_chain) {
        streamline::marker(streamline::Marker::kRenderSubmitEnd);
    }

    timestamp_pending_[frame_slot_] =
        timestamp_query_heap_ != nullptr && timestamp_readback_ != nullptr;
    timestamp_list_place_[frame_slot_] = static_cast<std::uint8_t>(std::min(list_in_frame_, kGpuListPlaces - 1u));
    list_in_frame_ = present_swap_chain ? 0u : list_in_frame_ + 1u;

    const std::uint64_t submitted_frame = frame_index_ + 1u;
    const std::uint64_t submitted_fence = ++next_fence_value_;
    fence_values_[frame_slot_] = submitted_fence;
    history_used_ = vertex_ring_.cursor() != history_begin_vertex_ || matrix_ring_.cursor() != history_begin_matrix_;
    history_segment_fence_[history_segment_] = submitted_fence;
    frame_generated_[frame_slot_] = generated;
    frame_scene_drawn_[frame_slot_] = scene_drawn_;
    const HRESULT signal_hr = queue_->Signal(fence_.Get(), submitted_fence);
    if (FAILED(signal_hr)) {
        dump_device_removal(device_.Get());
        d3d_check(signal_hr, "Queue Signal");
    }
    // Readbacks recorded on this list complete at this signal; nothing waits for them here.
    captures_.submitted(submitted_fence);
    galaxy::xr::frame_done();  // the eyes to the headset (svc.xr; one load with no runtime)
    // Reached only after a successful signal; presenting follows.
    if (on_submitted != nullptr) {
        on_submitted(submission_context, submitted_fence);
    }

    if (present_swap_chain) {
        present_to_swap_chain();
    }

    frame_index_ = submitted_frame;
    return submitted_fence;
}

std::uint64_t RendererD3D12::completed_fence_value() const {
    if (!fence_) {
        return 0u;
    }
    const std::uint64_t completed = fence_->GetCompletedValue();
    if (completed == ~std::uint64_t{0}) {
        dump_device_removal(device_.Get());
        throw std::runtime_error(
            "device removed while polling a GPU fence");
    }
    return completed;
}

void RendererD3D12::wait_for_fence_value(std::uint64_t fence_value) {
    const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::FrameWait);
    if (device_gone_) {
        return;
    }
    if (!fence_ || fence_event_ == nullptr || fence_value == 0u) {
        throw std::runtime_error("invalid frame-specific GPU fence wait");
    }
    const std::uint64_t completed_before = fence_->GetCompletedValue();
    if (completed_before == ~std::uint64_t{0}) {
        dump_device_removal(device_.Get());
        throw std::runtime_error(
            "device removed before a GPU fence completed");
    }
    if (completed_before >= fence_value) {
        return;
    }
    const auto deadline = std::chrono::steady_clock::now() +
        std::chrono::milliseconds(kGpuLostAfterMs);
    const HRESULT event_hr =
        fence_->SetEventOnCompletion(fence_value, fence_event_);
    if (FAILED(event_hr)) {
        dump_device_removal(device_.Get());
        d3d_check(event_hr, "frame PE SetEventOnCompletion");
    }
    // A previous timed-out registration can wake this reusable auto-reset
    // event later. Only the fence value authorizes resource reuse/readback.
    // Consume stale wakes without extending the original timeout budget.
    for (;;) {
        const std::uint64_t completed = completed_fence_value();
        if (completed >= fence_value) {
            return;
        }
        if (device_->GetDeviceRemovedReason() != S_OK) {
            dump_device_removal(device_.Get());
            throw std::runtime_error("device removed while waiting for a GPU fence");
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            throw std::runtime_error("device lost: a GPU fence never completed");
        }
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(
            deadline - now).count();
        const DWORD wait_result = WaitForSingleObjectEx(
            fence_event_, static_cast<DWORD>(remaining), FALSE);
        if (wait_result == WAIT_OBJECT_0 || wait_result == WAIT_TIMEOUT) {
            // Recheck on both wake and timeout: completion can race the timeout.
            continue;
        }
        const DWORD wait_error = GetLastError();
        dump_device_removal(device_.Get());
        throw std::runtime_error(
            "GPU fence wait failed: result=" +
            std::to_string(wait_result) +
            " win32=" + std::to_string(wait_error));
    }
}

namespace {

// The temporal upscaler that runs here for the configured one (render_config.h temporal_upscaler_run): DLSS or XeSS that
// cannot run on this device with what is installed gives way to FSR 3.1 at the same render scale; 0 none.
unsigned temporal_upscaler_here(unsigned upscaler) {
    return temporal_upscaler_run(upscaler, fsr3_available(), streamline::dlss_supported(), xess_library::available());
}

}  // namespace

bool RendererD3D12::temporal_mode() const {
    if (display_in_) {
        return false;  // a display's picture has no upscaler and no motion (render_core.h)
    }
    return temporal_upscaler_here(get_render_config().upscaler) != 0u;
}

void RendererD3D12::trim_idle_effect_targets() {
    // ComPtr's operator& yields a ComPtrRef, so each resource goes through a reference.
    const auto retire = [this](Microsoft::WRL::ComPtr<ID3D12Resource>& resource) {
        if (resource) {
            retire_resource(std::move(resource));
        }
    };
    if (frame_generation_running()) {
        fg_hudless_used_step_ = idle_clock();
    }
    if (idle_since(fg_hudless_used_step_)) {
        retire(fg_hudless_scene_target_.color);
        retire(fg_hudless_scene_target_.depth);
        retire(fg_hudless_scene_target_.msaa.color);
        retire(fg_hudless_scene_target_.msaa.depth);
        retire(fg_hudless_display_.texture);
        retire(fg_hudless_target_);
        fg_hudless_scene_target_.map = FrameMap{};
        fg_hudless_scene_ = fg_hudless_taken_ = fg_hudless_ready_ = false;
    }
    if (idle_since(hdr_capture_used_step_)) {
        retire(hdr_capture_target_);
    }
    if (motion_target_ && !layer_window_ && idle_since(motion_used_step_)) {
        retire(motion_target_);
        retire(reactive_target_);
        retire(layer_color_);
        retire(layer_trans_);
        motion_target_map_ = FrameMap{};
        retire_vis_targets();
    }
    // The tracer stopped: its visibility targets go (a scene draws none until it runs again).
    if (vis_target_ && !rt::rt_active() && !rt::rt_warming() && !vis_scene_) {
        retire_vis_targets();
    }
    // The output scene target and the wide set are the live scene target while a swap holds them; between scenes they
    // are idle targets of their own.
    if (alt_scene_.color && !output_scene_active_ && !wide_live_ && idle_since(output_scene_used_step_)) {
        retire_resource(std::move(alt_scene_.color));
        retire_resource(std::move(alt_scene_.depth));
        alt_scene_.map = FrameMap{};
        release_conv_table(alt_scene_.conv_ring);
    }
    if (upscaled_ && idle_since(upscaled_used_step_)) {
        retire_resource(std::move(upscaled_));
    }
    if (hdr_scene_scene_.color && !wide_live_ && !output_scene_active_ && !target_pass_active_ &&
        idle_since(wide_scene_used_step_)) {
        retire_resource(std::move(hdr_scene_scene_.color));
        if (hdr_scene_scene_.msaa.color) {
            retire_resource(std::move(hdr_scene_scene_.msaa.color));
        }
        hdr_scene_scene_.depth.Reset();  // the scene target's own depth, held by the scene target too
        hdr_scene_scene_.map = FrameMap{};
        release_conv_table(hdr_scene_scene_.conv_ring);
    }
    if (layer2d_set_.color && !layer2d_live_ && !output_scene_active_ && !target_pass_active_ &&
        idle_since(layer2d_used_step_)) {
        retire_resource(std::move(layer2d_set_.color));
        if (layer2d_set_.msaa.color) {
            retire_resource(std::move(layer2d_set_.msaa.color));
        }
        if (layer2d_base_) {
            retire_resource(std::move(layer2d_base_));
        }
        layer2d_set_.depth.Reset();
        layer2d_set_.msaa.depth.Reset();
        layer2d_set_.map = FrameMap{};
        release_conv_table(layer2d_set_.conv_ring);
    }
}

bool RendererD3D12::ensure_motion_target() {
    motion_used_frame_ = frame_index_;  // mod post: motion drawn this frame
    motion_used_step_ = idle_clock();
    if (motion_target_ && motion_target_map_ == live_->extent) {
        return true;
    }
    if (motion_target_) {
        // A render-scale change inside a scene: this frame's command list
        // may still name them.
        retire_resource(std::move(motion_target_));
        retire_resource(std::move(reactive_target_));
        retire_resource(std::move(layer_color_));
        retire_resource(std::move(layer_trans_));
    }
    motion_target_.Reset();
    reactive_target_.Reset();
    layer_color_.Reset();
    layer_trans_.Reset();
    layer_window_ = false;
    motion_target_map_ = FrameMap{};
    if (!motion_rtv_heap_) {
        D3D12_DESCRIPTOR_HEAP_DESC dhd{};
        dhd.NumDescriptors = 4;
        dhd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        d3d_check(device_->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&motion_rtv_heap_)),
                  "motion vector RTV heap");
    }
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = live_->extent.width;
    rd.Height = live_->extent.height;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = kMotionVectorFormat;
    rd.SampleDesc.Count = 1;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE cv{};
    cv.Format = kMotionVectorFormat;
    if (FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::ColorWrite,
            &cv, IID_PPV_ARGS(&motion_target_)))) {
        return false;
    }
    rd.Format = kReactiveMaskFormat;
    cv.Format = kReactiveMaskFormat;
    // A device that traces writes the mask from the tracer's reactive pass too (rt_reactive_begin).
    if (rt_capable(rt_caps())) {
        rd.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    }
    if (FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::ColorWrite,
            &cv, IID_PPV_ARGS(&reactive_target_)))) {
        motion_target_.Reset();
        return false;
    }
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    rd.Format = kLayerFormat;
    cv.Format = kLayerFormat;
    if (FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::ColorWrite,
                                                &cv, IID_PPV_ARGS(&layer_color_))) ||
        FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::ColorWrite,
                                                &cv, IID_PPV_ARGS(&layer_trans_)))) {
        motion_target_.Reset();
        reactive_target_.Reset();
        layer_color_.Reset();
        layer_trans_.Reset();
        return false;
    }
    layer_color_->SetName(L"effects layer colour");
    layer_trans_->SetName(L"effects layer transmittance");
    const UINT rtv_step = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    motion_rtv_ = motion_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    reactive_rtv_ = motion_rtv_;
    reactive_rtv_.ptr += rtv_step;
    layer_color_rtv_ = reactive_rtv_;
    layer_color_rtv_.ptr += rtv_step;
    layer_trans_rtv_ = layer_color_rtv_;
    layer_trans_rtv_.ptr += rtv_step;
    device_->CreateRenderTargetView(motion_target_.Get(), nullptr, motion_rtv_);
    device_->CreateRenderTargetView(reactive_target_.Get(), nullptr, reactive_rtv_);
    device_->CreateRenderTargetView(layer_color_.Get(), nullptr, layer_color_rtv_);
    device_->CreateRenderTargetView(layer_trans_.Get(), nullptr, layer_trans_rtv_);
    const float zero[4]{};
    command_list_->ClearRenderTargetView(motion_rtv_, zero, 0u, nullptr);
    command_list_->ClearRenderTargetView(reactive_rtv_, zero, 0u, nullptr);
    record_layer_begin();  // an empty layer until the first layer window, as that window starts
    motion_target_map_ = live_->extent;
    return true;
}


bool RendererD3D12::interpolation_mode() const {
    const RenderConfig cfg = get_render_config();
    const double rate = present_frame_rate(presented_max_fps(cfg), cfg.vsync_interval, display_refresh_hz_);
    // With a temporal upscaler every presented frame is upscaled, its motion from the frame presented before (any
    // rate: the slots' t need not divide the game frame evenly), unless the GPU could not afford it.
    if (temporal_mode() && temporal_interp_hold_.held()) {
        return false;
    }
    return interpolated_frames_per_game_frame(rate) != 0u;
}

RendererD3D12::TemporalInterpKey RendererD3D12::temporal_interp_key() const {
    const RenderConfig cfg = get_render_config();
    TemporalInterpKey key{};
    key.upscaler = cfg.upscaler;
    key.quality = cfg.temporal_quality;
    key.scene_map = scene_extent_;  // the render scene target's size (a dynamic resolution step is not a new key)
    key.output_map = upscale_output_;
    key.max_fps = presented_max_fps(cfg);
    key.vsync = cfg.vsync_interval;
    key.refresh_hz = display_refresh_hz_;
    return key;
}

void RendererD3D12::suspend_temporal_interpolation(double ms_per_frame) {
    if (temporal_interp_hold_.held()) {
        return;
    }
    temporal_interp_hold_.hold(galaxy::qpc_to_ns(galaxy::qpc_now()));
    temporal_interp_key_ = temporal_interp_key();
    std::cerr << "[interp] temporal upscaling of generated frames off: " << ms_per_frame
              << " ms GPU per presented frame; tried again in " << temporal_interp_hold_.wait_ns() / 1000000000 << " s\n";
}

bool RendererD3D12::begin_motion_scene() {
    reactive_scene_ = false;
    layer_window_ = false;
    vis_scene_ = false;
    water_vis_drawn_ = false;
    if (display_in_) {
        return false;
    }
    // The tracer reads the raster's visibility buffer, drawn in the motion pass: while it runs the scene has one, with a
    // temporal upscaler or without (the motion target then drawn for the tracer alone).
    const bool vis = rt::rt_active() && rt_capable(rt_caps()) && live_->msaa.samples <= 1u;
    if (rt::rt_warming() && rt_capable(rt_caps()) && live_->msaa.samples <= 1u) {
        // The tracer starts soon: what its first frame draws into is made in the frames before, one part a frame.
        const bool motion_made = motion_target_ && motion_target_map_ == live_->extent;
        if (ensure_motion_target() && motion_made) {
            (void)ensure_vis_targets();
        }
    }
    if ((!scene_motion_ && !vis) || !ensure_motion_target()) {
        return false;
    }
    const float zero[4]{};
    command_list_->ClearRenderTargetView(motion_rtv_, zero, 0u, nullptr);
    command_list_->ClearRenderTargetView(reactive_rtv_, zero, 0u, nullptr);
    reactive_scene_ = true;
    if (vis && ensure_vis_targets()) {
        // (0, kVisNoPrimitive): an integer target clears from floats converted with saturation, so 2^32 is 0xFFFFFFFF
        // (and a word of item 0 names nothing whatever its triangle: vis_buffer.h vis_unpack).
        const float none[4]{0.0f, 4294967296.0f, 0.0f, 0.0f};
        command_list_->ClearRenderTargetView(vis_rtv_, none, 0u, nullptr);
        vis_scene_ = true;
    }
    return true;
}

bool RendererD3D12::ensure_vis_targets() {
    if (vis_target_ && water_vis_target_ && water_depth_ && vis_target_map_ == live_->extent) {
        return true;
    }
    retire_vis_targets();
    if (!vis_rtv_heap_) {
        D3D12_DESCRIPTOR_HEAP_DESC dhd{};
        dhd.NumDescriptors = 2;
        dhd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        if (FAILED(device_->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&vis_rtv_heap_)))) {
            return false;
        }
    }
    if (!water_dsv_heap_) {
        D3D12_DESCRIPTOR_HEAP_DESC dhd{};
        dhd.NumDescriptors = 1;
        dhd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        if (FAILED(device_->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&water_dsv_heap_)))) {
            return false;
        }
    }
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = live_->extent.width;
    rd.Height = live_->extent.height;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = kVisFormatD3D12;
    rd.SampleDesc.Count = 1;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE cv{};
    cv.Format = kVisFormatD3D12;
    cv.Color[1] = 4294967296.0f;
    if (FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::ColorWrite, &cv,
                              IID_PPV_ARGS(&vis_target_))) ||
        FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::ColorWrite, &cv,
                              IID_PPV_ARGS(&water_vis_target_)))) {
        retire_vis_targets();
        return false;
    }
    rd.Format = kWaterDepthFormatD3D12;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;
    D3D12_CLEAR_VALUE dcv{};
    dcv.Format = kWaterDepthFormatD3D12;
    dcv.DepthStencil.Depth = 0.0f;  // reversed: the farthest
    if (FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::DepthWrite, &dcv,
                              IID_PPV_ARGS(&water_depth_)))) {
        retire_vis_targets();
        return false;
    }
    vis_target_->SetName(L"visibility buffer");
    water_vis_target_->SetName(L"visibility buffer: the clear layer's first interface");
    water_depth_->SetName(L"visibility buffer: the first interface's depth");
    const UINT rtv_step = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    vis_rtv_ = vis_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    water_vis_rtv_ = vis_rtv_;
    water_vis_rtv_.ptr += rtv_step;
    water_dsv_ = water_dsv_heap_->GetCPUDescriptorHandleForHeapStart();
    device_->CreateRenderTargetView(vis_target_.Get(), nullptr, vis_rtv_);
    device_->CreateRenderTargetView(water_vis_target_.Get(), nullptr, water_vis_rtv_);
    device_->CreateDepthStencilView(water_depth_.Get(), nullptr, water_dsv_);
    vis_target_map_ = live_->extent;
    return true;
}

void RendererD3D12::retire_vis_targets() {
    // This frame's command list may still name them.
    if (vis_target_) {
        retire_resource(std::move(vis_target_));
    }
    if (water_vis_target_) {
        retire_resource(std::move(water_vis_target_));
    }
    if (water_depth_) {
        retire_resource(std::move(water_depth_));
    }
    vis_target_.Reset();
    water_vis_target_.Reset();
    water_depth_.Reset();
    vis_target_map_ = FrameMap{};
    vis_scene_ = false;
    water_vis_drawn_ = false;
}

bool RendererD3D12::rt_water_vis_begin() {
    if (!vis_scene_ || !water_vis_target_ || !water_depth_) {
        return false;
    }
    const float none[4]{0.0f, 4294967296.0f, 0.0f, 0.0f};
    command_list_->ClearRenderTargetView(water_vis_rtv_, none, 0u, nullptr);
    command_list_->ClearDepthStencilView(water_dsv_, D3D12_CLEAR_FLAG_DEPTH, 0.0f, 0u, 0u, nullptr);
    bound_rt_aux_ = 0xFFu;  // the next draw binds its targets (aux 7: the first interface's)
    water_vis_drawn_ = true;
    return true;
}

void RendererD3D12::rt_water_vis_end() {
    bound_rt_aux_ = 0xFFu;  // the scene's targets again at the next draw
}

bool RendererD3D12::rt_vis_begin(rt::TextureView& vis, rt::TextureView& water_vis) {
    vis = {};
    water_vis = {};
    if (!vis_scene_ || !vis_target_) {
        return false;
    }
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(vis_target_.Get(), gpu::Use::ColorWrite, gpu::Use::ShaderRead);
    if (water_vis_drawn_) {
        uses.texture(water_vis_target_.Get(), gpu::Use::ColorWrite, gpu::Use::ShaderRead);
    }
    uses.issue();
    vis = {vis_target_.Get(), static_cast<std::uint32_t>(kVisFormatD3D12)};
    if (water_vis_drawn_) {
        water_vis = {water_vis_target_.Get(), static_cast<std::uint32_t>(kVisFormatD3D12)};
    }
    return true;
}

void RendererD3D12::rt_vis_end() {
    if (!vis_scene_ || !vis_target_) {
        return;
    }
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(vis_target_.Get(), gpu::Use::ShaderRead, gpu::Use::ColorWrite);  // the opaque draws after the tracer's point
    if (water_vis_drawn_) {
        uses.texture(water_vis_target_.Get(), gpu::Use::ShaderRead, gpu::Use::ColorWrite);
    }
    uses.issue();
}

void RendererD3D12::begin_layer_window() {
    if (!reactive_scene_ || layer_window_ || !layer_color_ || !layer_trans_) {
        return;
    }
    record_layer_begin();
    layer_window_ = true;
}

// Nothing added yet, everything behind let through.
void RendererD3D12::record_layer_begin() {
    if (!layer_color_ || !layer_trans_) {
        return;
    }
    const float zero[4]{};
    const float one[4]{1.0f, 1.0f, 1.0f, 1.0f};
    command_list_->ClearRenderTargetView(layer_color_rtv_, zero, 0u, nullptr);
    command_list_->ClearRenderTargetView(layer_trans_rtv_, one, 0u, nullptr);
}

// Command lists recorded before this point may name the old context: it goes to the retire ring with the frame slot
// last recorded, and is destroyed once that slot's fence has passed.
void RendererD3D12::prepare_temporal_upscaler() {
    // The context's largest render size: the scene targets' (dynamic resolution's steps are within it).
    const FrameMap render_map = scene_extent_;
    const FrameMap output_map = upscale_output_;
    if (!temporal_mode() || output_map.empty() || render_map.width > output_map.width) {
        retire_upscaler();
        drop_pending_upscaler();
        temporal_render_w_ = temporal_render_h_ = 0u;
        temporal_output_w_ = temporal_output_h_ = 0u;
        temporal_history_valid_ = false;
        return;
    }
    const unsigned rw = render_map.width;
    const unsigned rh = render_map.height;
    const unsigned ow = output_map.width;
    const unsigned oh = output_map.height;
    const RenderConfig cfg = get_render_config();
    // What runs: the chosen one, or FSR 3.1 at the same render size where the chosen DLSS or XeSS cannot run here.
    const unsigned kind = temporal_upscaler_here(cfg.upscaler);
    const unsigned quality = std::min(cfg.temporal_quality, 5u);
    // DLSS as Ray Reconstruction while the tracer runs, where it is installed and supported (it falls back to DLSS alone for a frame
    // the tracer left no guides for).
    const bool rr = denoiser_takes_light();
    // A failed creation is not retried until its sizes or mode change.
    const bool wide = float_scene_;
    if (rw == temporal_render_w_ && rh == temporal_render_h_ && ow == temporal_output_w_ &&
        oh == temporal_output_h_ && kind == temporal_kind_ && wide == temporal_wide_ &&
        (kind < 3u || (quality == temporal_quality_ && rr == temporal_rr_))) {
        if (temporal_pending_.valid() &&
            temporal_pending_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            temporal_ = temporal_pending_.get();
            temporal_history_valid_ = false;
            if (temporal_) {
                std::cout << "[Renderer] " << temporal_->name() << " " << rw << "x" << rh
                          << " -> " << ow << "x" << oh << "\n";
            }
        }
        return;
    }
    retire_upscaler();
    drop_pending_upscaler();
    if (kind != cfg.upscaler) {
        std::cout << "[upscaler] " << temporal_upscaler_name(cfg.upscaler)
                  << " was chosen and cannot run here (its files are not installed, or not for this graphics card): "
                  << temporal_upscaler_name(kind) << " runs instead at the same render size, " << rw << "x" << rh << " -> " << ow
                  << "x" << oh << "\n";
    }
    temporal_kind_ = kind;
    temporal_quality_ = quality;
    temporal_rr_ = rr;
    temporal_wide_ = wide;
    temporal_history_valid_ = false;
    temporal_render_w_ = rw;
    temporal_render_h_ = rh;
    temporal_output_w_ = ow;
    temporal_output_h_ = oh;
    if (kind == 4u) {
        // Until it is ready the scene renders at the render scale without the upscale.
        temporal_pending_ = std::async(std::launch::async, [device = device_, ow, oh, quality, wide] {
            return create_xess_upscaler(device.Get(), ow, oh, quality, wide);
        });
        return;
    }
    if (kind != 3u) {
        // Until it is ready the scene renders at the render scale without the upscale.
        temporal_pending_ = std::async(std::launch::async, [device = device_, rw, rh, ow, oh, wide] {
            return create_fsr3_upscaler(device.Get(), rw, rh, ow, oh, wide);
        });
        return;
    }
    temporal_ = create_dlss_upscaler(rw, rh, ow, oh, quality, rr, wide);
    if (temporal_) {
        std::cout << "[Renderer] " << temporal_->name() << " " << rw << "x" << rh
                  << " -> " << ow << "x" << oh << "\n";
    }
}

void RendererD3D12::report_upscaler() {
    const RenderConfig cfg = get_render_config();
    const bool sized = !upscale_output_.empty();
    upscaler_report_.frame(cfg.upscaler, temporal_upscaler_here(cfg.upscaler), temporal_ != nullptr, temporal_pending_.valid() || !sized,
                           !sized || scene_extent_.width <= upscale_output_.width);
    if (!rt::rt_active()) {
        scene_denoised_ = false;
        upscaler_report_.denoiser(TracedDenoiser::None, TracedDenoiser::None, UpscalerReason::None);
        return;
    }
    const bool refused = rt_denoiser_refusal() != nullptr;
    const TracedDenoiser wanted = refused || denoiser_takes_light() ? TracedDenoiser::RayReconstruction : TracedDenoiser::Own;
    const bool seen = upscaler_status().state == UpscalerState::Running;
    const TracedDenoiser ran = !seen && !refused ? TracedDenoiser::None : scene_denoised_ ? TracedDenoiser::RayReconstruction : TracedDenoiser::Own;
    upscaler_report_.denoiser(ran, wanted, refused ? UpscalerReason::NotHere : UpscalerReason::None);
}

// Every kind goes to the retire ring: DLSS's contexts each have their own viewport (P-049), so freeing an old one's
// resources leaves its replacement's alone, and no frame waits for the GPU.
void RendererD3D12::retire_upscaler() {
    if (!temporal_) {
        return;
    }
    retire_ring_.retire(frame_slot_, std::move(temporal_));
}

void RendererD3D12::drop_pending_upscaler() {
    if (!temporal_pending_.valid()) {
        return;
    }
    auto pending = std::make_shared<std::future<std::unique_ptr<TemporalUpscaler>>>(std::move(temporal_pending_));
    release_later([pending] {
        try {
            (void)pending->get();  // made for sizes no longer wanted: destroyed here, never used
        } catch (...) {
        }
    });
}

bool RendererD3D12::scene_temporal_begin(float& jitter_x, float& jitter_y) {
    jitter_x = 0.0f;
    jitter_y = 0.0f;
    scene_temporal_ = false;
    scene_motion_ = false;
    const unsigned rw = live_->map.width;
    const unsigned ow = temporal_output_w_;
    // The context is replaced only by begin_frame (prepare_temporal_upscaler).
    if (!temporal_ || !temporal_mode() || output_scene_active_ || live_->extent.width != temporal_render_w_ ||
        live_->extent.height != temporal_render_h_ || rw > temporal_render_w_ || live_->map.height > temporal_render_h_) {
        temporal_history_valid_ = false;
        return false;
    }
    const unsigned phases = std::max(temporal_->jitter_phase_count(rw, ow), 1u);
    temporal_->jitter_offset(static_cast<unsigned>(temporal_frame_ % phases), phases,
                             jitter_x, jitter_y);
    scene_jitter_index_ = static_cast<unsigned>(temporal_frame_ % phases);
    scene_jitter_phases_ = phases;
    ++temporal_frame_;
    scene_jitter_[0] = jitter_x;
    scene_jitter_[1] = jitter_y;
    scene_temporal_ = true;
    scene_motion_ = true;
    return true;
}

void RendererD3D12::set_scene_camera(float near_plane, float far_plane, float fov_y) noexcept {
    scene_camera_[0] = near_plane;
    scene_camera_[1] = far_plane;
    scene_camera_[2] = fov_y;
}

// The upscaler's context was created for exactly these sizes and the resources cover them. An
// internal-resolution change applied between a scene's start and its upscale (a render chunk
// boundary) would otherwise dispatch past the context's maximum (FidelityFX OUT_OF_RANGE) or
// outside the resources.
bool RendererD3D12::temporal_inputs_match(const TemporalUpscaleInputs& in) const {
    const auto covers = [](ID3D12Resource* resource, unsigned width, unsigned height) {
        if (resource == nullptr) {
            return true;
        }
        const D3D12_RESOURCE_DESC desc = resource->GetDesc();
        return desc.Width >= width && desc.Height >= height;
    };
    // A render size within the context's (dynamic resolution's step: each dispatch names the size it read).
    const bool match =
        in.render_width != 0u && in.render_height != 0u && in.render_width <= temporal_render_w_ &&
        in.render_height <= temporal_render_h_ &&
        in.output_width == temporal_output_w_ && in.output_height == temporal_output_h_ &&
        covers(in.color, in.render_width, in.render_height) &&
        covers(in.depth, in.render_width, in.render_height) &&
        covers(in.motion, in.render_width, in.render_height) &&
        covers(in.reactive, in.render_width, in.render_height) &&
        covers(in.output, in.output_width, in.output_height);
    if (!match) {
        static std::uint64_t reported = 0u;
        if (reported++ < 8u) {
            std::cerr << "[temporal] skipped: " << in.render_width << 'x' << in.render_height << " -> "
                      << in.output_width << 'x' << in.output_height << " context " << temporal_render_w_ << 'x'
                      << temporal_render_h_ << " -> " << temporal_output_w_ << 'x' << temporal_output_h_ << '\n';
        }
    }
    return match;
}


// The settings ask for DLSS Ray Reconstruction when DLSS upscales and the denoiser is DLSS or Auto (Auto: it, where it
// runs), or when the denoiser is DLSS whatever the upscaler.
const char* RendererD3D12::rt_denoiser_refusal() const {
#if defined(NEBULA_RT_HOST)
    const RenderConfig cfg = get_render_config();
    const bool asked =
        cfg.ray_tracing_denoiser == RenderConfig::kRtDenoiserDlss || (cfg.upscaler == 3u && cfg.ray_tracing_denoiser_allows_rr());
    if (!asked || !rt::rt_active()) {
        return nullptr;
    }
    if (cfg.upscaler != 3u) {
        return "it runs with DLSS upscaling, and another upscaler is chosen";
    }
    if (!streamline::dlss_supported()) {
        return "DLSS does not run here (the [streamline] lines say why)";
    }
    if (!streamline::dlss_rr_supported()) {
        return "not installed (sl.dlss_d.dll, nvngx_dlssd.dll), or this adapter does not run it";
    }
    if (!(temporal_upscaler_here(cfg.upscaler) == 3u)) {
        return "DLSS upscaling is not running yet";
    }
    return nullptr;
#else
    return nullptr;
#endif
}

bool RendererD3D12::denoiser_takes_light() const { return rt::rt_active() && rt_denoiser_ahead(); }

bool RendererD3D12::rt_denoiser_ahead() const {
#if defined(NEBULA_RT_HOST)
    const RenderConfig cfg = get_render_config();
    return temporal_upscaler_here(cfg.upscaler) == 3u && streamline::dlss_rr_supported() && cfg.ray_tracing_denoiser_allows_rr();
#else
    return false;
#endif
}

bool RendererD3D12::record_temporal_upscale(ID3D12Resource* picture, const FrameMap& output) {
    const GpuPassScope pass{*this, GpuPass::Upscale};
    const rt::LightBack light_back = std::exchange(rt_light_back_, nullptr);
    if (!scene_temporal_ || !temporal_ || !ensure_motion_target()) {
        return false;
    }
    TemporalUpscaleInputs in{};
    in.list = command_list_.Get();
    in.color = live_->color.Get();
    in.depth = live_->depth.Get();
    in.motion = motion_target_.Get();
    in.reactive = reactive_target_.Get();
    in.output = picture;
    in.render_width = live_->map.width;
    in.render_height = live_->map.height;
    in.output_width = output.width;
    in.output_height = output.height;
    in.jitter_x = scene_jitter_[0];
    in.jitter_y = scene_jitter_[1];
    in.camera_near = scene_camera_[0];
    in.camera_far = scene_camera_[1];
    in.fov_y = scene_camera_[2];
    // The time since the last upscale, as measured.
    const std::int64_t now_us = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    in.frame_ms = temporal_last_upscale_us_ != 0 ? static_cast<float>(now_us - temporal_last_upscale_us_) * 0.001f : 0.0f;
    temporal_last_upscale_us_ = now_us;
    in.reset = !temporal_history_valid_;
    in.view = scene_view_;
    in.view_known = scene_view_known_;
    // An SDK that records its own legacy barriers takes its textures in the common layout on the enhanced path (the
    // only place the two models meet), and gives them back there; then they go back to their uses.
    const bool common = BarrierPath::enhanced();
    in.common = common && temporal_->own_barriers();
    BarriersD3D12 handed{command_list_.Get()};
    if (in.common) {
        handed.texture(in.color, gpu::Use::ColorWrite, gpu::Use::Common);
        handed.texture(in.depth, gpu::Use::DepthWrite, gpu::Use::Common);
        handed.texture(in.motion, gpu::Use::ColorWrite, gpu::Use::Common);
        handed.texture(in.reactive, gpu::Use::ColorWrite, gpu::Use::Common);
        handed.texture(in.output, gpu::Use::ColorWrite, gpu::Use::Common);
        // An outside denoiser's guides (DLSS Ray Reconstruction), from the shader-read layout the tracer left them in.
        if (const rt::Denoiser* denoiser = temporal_->denoiser()) {
            if (const rt::DenoiseGuides guides = denoiser->pending_guides(); guides.valid) {
                for (void* guide : {guides.diffuse_albedo, guides.specular_albedo, guides.normal_roughness, guides.hit_distance,
                                    guides.diffuse_hit_distance, guides.specular_motion}) {
                    handed.texture(static_cast<ID3D12Resource*>(guide), gpu::Use::ShaderRead, gpu::Use::Common);
                }
                if (guides.light != nullptr) {
                    handed.texture(static_cast<ID3D12Resource*>(guides.light), gpu::Use::ShaderRead, gpu::Use::Common);
                    handed.texture(static_cast<ID3D12Resource*>(guides.light_out), gpu::Use::ComputeWrite, gpu::Use::Common);
                }
            }
        }
        handed.issue();
    }
    bool recorded = temporal_inputs_match(in) && temporal_->evaluate(in);
    if (in.common) {
        handed.undo();
    }
    // Frame generation's SDKs too (FSR 3's, Streamline's): the depth and the motion.
    BarriersD3D12 generation{command_list_.Get()};
    const auto hand_generation = [&] {
        if (common) {
            generation.texture(in.depth, gpu::Use::DepthWrite, gpu::Use::Common);
            generation.texture(in.motion, gpu::Use::ColorWrite, gpu::Use::Common);
            generation.issue();
        }
    };
    if (recorded && fsr_swap_chain_) {
        const unsigned display_width = host_window::backbuffer_width;
        const unsigned display_height = host_window::backbuffer_height;
        // Its context was matched at the frame's start (prepare_frame_generation); one refused draws no generated frame.
        if (fsr_generation_.matches(temporal_render_w_, temporal_render_h_, display_width, display_height, swap_chain_format(), hdr_active_)) {
            FsrFrameGeneration::Prepare prepare{};
            prepare.list = command_list_.Get();
            prepare.depth = in.depth;
            prepare.motion = in.motion;
            prepare.jitter_x = in.jitter_x;
            prepare.jitter_y = in.jitter_y;
            prepare.render_width = in.render_width;
            prepare.render_height = in.render_height;
            prepare.frame_ms = in.frame_ms;
            prepare.camera_near = in.camera_near;
            prepare.camera_far = in.camera_far;
            prepare.fov_y = in.fov_y;
            prepare.common = common;
            prepare.reset = in.reset;
            hand_generation();
            (void)fsr_generation_.prepare(prepare);
            if (common) {
                generation.undo();
            }
        }
    } else if (recorded && frame_generation_running()) {
        streamline::FrameGenerationInputs fg{};
        fg.list = command_list_.Get();
        fg.depth = in.depth;
        fg.motion = in.motion;
        fg.render_width = in.render_width;
        fg.render_height = in.render_height;
        fg.common = common;
        hand_generation();
        (void)streamline::tag_frame_generation(fg);
        if (common) {
            generation.undo();
        }
    }
    // The upscaler binds its own heaps, root signature and pipelines.
    srv_ring_.forget_bound();
    srv_ring_.bind(command_list_.Get());
    if (recorded && light_back) {
        // The denoiser gave light: shown in the upscaler's picture, where the rest of the frame goes on.
        BarriersD3D12 shown{command_list_.Get()};
        shown.texture(picture, gpu::Use::ColorWrite, gpu::Use::ComputeWrite);
        shown.issue();
        rt::ScenePicture scene{};
        scene.picture = {picture, static_cast<std::uint32_t>(picture->GetDesc().Format)};
        scene.width = scene.image_width = scene.output_width = output.width;
        scene.height = scene.image_height = scene.output_height = output.height;
        scene.wide = float_scene_;
        recorded = light_back(command_list_.Get(), &srv_ring_, scene);
        shown.undo();
    }
    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    invalidate_draw_bindings();
    temporal_history_valid_ = recorded;
    scene_denoised_ = recorded && light_back;
    upscaler_report_.scene(recorded, in.render_height, in.output_height);
    return recorded;
}

FrameMap RendererD3D12::output_frame_for_window() const {
    if (display_in_) {
        return content_output_;  // the display's picture, fitted into its window
    }
    const auto aspect = galaxy::drawn_display_aspect();
    const double content_aspect =
        aspect ? aspect->content_aspect : galaxy::kDesignContentAspect;
    const galaxy::ContentViewport content = galaxy::fit_content_viewport(
        static_cast<int>(host_window::backbuffer_width), static_cast<int>(host_window::backbuffer_height),
        content_aspect);
    if (content.width <= 0 || content.height <= 0) {
        return FrameMap{};
    }
    return FrameMap(static_cast<unsigned>(content.width), static_cast<unsigned>(content.height));
}

bool RendererD3D12::ensure_upscaled(const FrameMap& map) {
    upscaled_used_step_ = idle_clock();
    const DXGI_FORMAT format = scene_color_format();
    if (upscaled_) {
        const D3D12_RESOURCE_DESC made = upscaled_->GetDesc();
        if (made.Width == map.width && made.Height == map.height && made.Format == format) {
            return true;
        }
        retire_resource(std::move(upscaled_));  // a frame in flight may still read it
        upscaled_.Reset();
    }
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = map.width;
    rd.Height = map.height;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = format;
    rd.SampleDesc.Count = 1;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    return SUCCEEDED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::ColorWrite, nullptr,
                                    IID_PPV_ARGS(&upscaled_)));
}

bool RendererD3D12::record_scene_finish(ID3D12Resource* source, const FrameMap& size) {
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(source, gpu::Use::ColorWrite, gpu::Use::PixelRead);
    uses.issue();
    const FrameMap& output = alt_scene_.map;
    // The temporal upscaler's picture is the internal resolution already: nothing is left to enlarge to it.
    const FrameMap& target = upscale_output_.empty() ? output : upscale_output_;
    const bool drawn = post_process_.record_finish(command_list_.Get(), srv_ring_, source, {size.width, size.height},
                                                   {target.width, target.height}, alt_scene_.rtv,
                                                   {output.width, output.height}, frame_index_, kFramesInFlight);
    uses.undo();
    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    invalidate_draw_bindings();
    bound_rt_aux_ = 0xFFu;
    return drawn;
}

bool RendererD3D12::ensure_output_scene(const FrameMap& map) {
    output_scene_used_step_ = idle_clock();
    const DXGI_FORMAT format = scene_color_format();
    if (alt_scene_.color && alt_scene_.map == map && alt_scene_.color->GetDesc().Format == format) {
        return true;
    }
    const UINT w = map.width;
    const UINT h = map.height;
    if (w > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
        h > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION) {
        return false;
    }
    if (alt_scene_.color) {
        // A new output scale (window resize or internal resolution): frames in
        // flight and this frame's command list may still name the old targets.
        retire_resource(std::move(alt_scene_.color));
        retire_resource(std::move(alt_scene_.depth));
    }
    release_conv_table(alt_scene_.conv_ring);  // its views are written below
    alt_scene_.color.Reset();
    alt_scene_.depth.Reset();
    alt_scene_.map = alt_scene_.extent = FrameMap{};
    if (!alt_scene_rtv_heap_) {
        D3D12_DESCRIPTOR_HEAP_DESC dhd{};
        dhd.NumDescriptors = 1;
        dhd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        d3d_check(device_->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&alt_scene_rtv_heap_)),
                  "output scene target RTV heap");
        dhd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        d3d_check(device_->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&alt_scene_dsv_heap_)),
                  "output scene target DSV heap");
        alt_scene_.rtv = alt_scene_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
        alt_scene_.dsv = alt_scene_dsv_heap_->GetCPUDescriptorHandleForHeapStart();
    }
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = w;
    rd.Height = h;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = format;
    rd.SampleDesc.Count = 1;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET |
               D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    D3D12_CLEAR_VALUE cv{};
    cv.Format = format;
    cv.Color[3] = 1.0f;
    if (FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::ColorWrite,
            &cv, IID_PPV_ARGS(&alt_scene_.color)))) {
        return false;
    }
    rd.Format = kSceneDepthResourceFormat;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    D3D12_CLEAR_VALUE dcv{};
    dcv.Format = kSceneDepthFormat;
    dcv.DepthStencil.Depth = 1.0f;
    if (FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::DepthWrite,
            &dcv, IID_PPV_ARGS(&alt_scene_.depth)))) {
        alt_scene_.color.Reset();
        return false;
    }
    device_->CreateRenderTargetView(alt_scene_.color.Get(), nullptr, alt_scene_.rtv);
    D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
    dsv.Format = kSceneDepthFormat;
    dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    device_->CreateDepthStencilView(alt_scene_.depth.Get(), &dsv, alt_scene_.dsv);
    if (!alt_scene_.conv_table) {
        alt_scene_.conv_table = allocate_persistent_descriptors(2u);
    }
    const UINT stride = device_->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Texture2D.MipLevels = 1u;
    view.Format = format;
    const D3D12_CPU_DESCRIPTOR_HANDLE color_cpu = srv_ring_.persistent_cpu(alt_scene_.conv_table->index);
    device_->CreateShaderResourceView(alt_scene_.color.Get(), &view, color_cpu);
    auto depth_cpu = color_cpu;
    depth_cpu.ptr += stride;
    view.Format = kSceneDepthSrvFormat;
    device_->CreateShaderResourceView(alt_scene_.depth.Get(), &view, depth_cpu);
    srv_ring_.commit(*alt_scene_.conv_table, 2u);
    alt_scene_.conv_color_index = alt_scene_.conv_table->index;
    alt_scene_.conv_depth_index = alt_scene_.conv_table->index + 1u;
    alt_scene_.map = alt_scene_.extent = map;
    alt_scene_.hdr = float_scene_;
    return true;
}

void RendererD3D12::write_scene_set_views(SceneTargetSet& set, const DescriptorRing::Persistent& table) {
    const UINT stride = device_->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Texture2D.MipLevels = 1u;
    view.Format = set.color->GetDesc().Format;
    const D3D12_CPU_DESCRIPTOR_HANDLE color_cpu = srv_ring_.persistent_cpu(table.index);
    device_->CreateShaderResourceView(set.color.Get(), &view, color_cpu);
    auto depth_cpu = color_cpu;
    depth_cpu.ptr += stride;
    view.Format = kSceneDepthSrvFormat;
    device_->CreateShaderResourceView(set.depth.Get(), &view, depth_cpu);
    srv_ring_.commit(table, 2u);
    release_conv_table(set.conv_ring);
    set.conv_table = table;
    set.conv_color_index = table.index;
    set.conv_depth_index = table.index + 1u;
}

bool RendererD3D12::create_scene_set(
    SceneTargetSet& set, ComPtr<ID3D12DescriptorHeap>& rtv_heap,
    ComPtr<ID3D12DescriptorHeap>& dsv_heap, const FrameMap& map, bool persistent_views,
    bool unordered_access, unsigned samples, bool hdr, unsigned width, unsigned height, bool target) {
    const UINT w = static_cast<UINT>(std::lround(static_cast<double>(width) * map.sx));
    const UINT h = static_cast<UINT>(std::lround(static_cast<double>(height) * map.sy));
    // The old set goes when the frames that drew or read it are done (P-028); its own views with it.
    retire_scene_set(set, true);
    set.map = set.extent = FrameMap{};
    if (!rtv_heap) {
        D3D12_DESCRIPTOR_HEAP_DESC dhd{};
        dhd.NumDescriptors = 1;
        dhd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        d3d_check(device_->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&rtv_heap)), "scene target set RTV heap");
        dhd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        d3d_check(device_->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&dsv_heap)), "scene target set DSV heap");
    }
    set.rtv = rtv_heap->GetCPUDescriptorHandleForHeapStart();
    set.dsv = dsv_heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = w;
    rd.Height = h;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = target ? kTargetColorFormat : hdr ? kSceneHdrColorFormat : kSceneColorFormat;
    rd.SampleDesc.Count = 1;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET |
               (unordered_access ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE);
    D3D12_CLEAR_VALUE cv{};
    cv.Format = rd.Format;
    cv.Color[3] = 1.0f;
    if (FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::ColorWrite,
            &cv, IID_PPV_ARGS(&set.color)))) {
        return false;
    }
    set.hdr = hdr;
    rd.Format = kSceneDepthResourceFormat;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    D3D12_CLEAR_VALUE dcv{};
    dcv.Format = kSceneDepthFormat;
    dcv.DepthStencil.Depth = 1.0f;
    if (FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::DepthWrite,
            &dcv, IID_PPV_ARGS(&set.depth)))) {
        set.color.Reset();
        return false;
    }
    device_->CreateRenderTargetView(set.color.Get(), nullptr, set.rtv);
    D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
    dsv.Format = kSceneDepthFormat;
    dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    device_->CreateDepthStencilView(set.depth.Get(), &dsv, set.dsv);
    if (!create_scene_msaa(set.msaa, set.color.Get(), set.depth.Get(), samples, set.rtv, set.dsv)) {
        set.color.Reset();
        set.depth.Reset();
        return false;
    }
    if (persistent_views) {
        write_scene_set_views(set, set.conv_table ? *set.conv_table : fresh_persistent(2u));
    } else {
        // The caller writes views into the frame's descriptor segment per use.
        set.conv_table.reset();
    }
    set.map = set.extent = map;
    return true;
}

void RendererD3D12::swap_scene_with(SceneTargetSet& other) {
    std::swap(*live_, other);
    invalidate_draw_bindings();
}

void RendererD3D12::swap_scene_sets() {
    std::swap(*live_, alt_scene_);
    output_scene_active_ = !output_scene_active_;
    invalidate_draw_bindings();
    bind_scene();
}

void RendererD3D12::name_target_attachments(TargetSlot& slot) {
    live_ = &slot.set;
    target_pass_active_ = true;
    invalidate_draw_bindings();
    bind_scene();
}

void RendererD3D12::name_scene_attachments() {
    live_ = &scene_set_;
    target_pass_active_ = false;
    invalidate_draw_bindings();
    bind_scene();
}

bool RendererD3D12::begin_target_pass(std::uint64_t key, std::uint32_t width, std::uint32_t height) {
    if (target_pass_active_ || width == 0u || height == 0u) {
        return false;
    }
    const FrameMap map(width, height);
    take_spare_target_slot(target_slots_, key, map, [](const TargetSlot& spare) { return spare.set.map; });
    TargetSlot& slot = target_slots_[key];
    // The test hook NEBULA_EXT_REMAKE_TARGETS makes it again at the same size, as a size change does (P-028).
    const bool kept = slot.set.color && slot.set.map == map &&
                      (galaxy::extensions::flags() & NEBULA_EXT_REMAKE_TARGETS) == 0u;
    // A new set starts as a render target; the pass's first clear (RenderCore) fills it. Its copy views are written
    // per use (no persistent descriptors per key).
    if (!kept) {
        if (!create_scene_set(slot.set, slot.rtv_heap, slot.dsv_heap, map, false, false, 1u, false, kFrameUnits,
                            kFrameUnits, true)) {
            target_slots_.erase(key);
            return false;
        }
        slot.width = width;
        slot.height = height;
        if (::galaxy::diagnosing(::galaxy::kDiagnoseMemory)) {  // where target sets are made: under a load's wipe or in play
            std::fprintf(stderr, "[target-slots] set made %ux%u %s, %llu game steps after the wipe, %zu slots\n", width, height,
                         target_sweep_.covered() ? "under the wipe" : "uncovered",
                         static_cast<unsigned long long>(target_sweep_.steps_since_wipe()), target_slots_.size());
        }
    } else {
        // Sampled since its last pass: drawn into again.
        BarriersD3D12 uses{command_list_.Get()};
        uses.texture(slot.set.color.Get(), gpu::Use::PixelRead, gpu::Use::ColorWrite);
        uses.issue();
    }
    slot.used = idle_clock();
    target_key_ = key;
    name_target_attachments(slot);
    // Generated frames sample its picture, never draw it again.
    return true;
}

void RendererD3D12::end_target_pass(std::uint8_t channels, TextureStore& textures) {
    if (!target_pass_active_) {
        return;
    }
    name_scene_attachments();
    if (frame_pass_color_key_ != 0u || frame_pass_depth_key_ != 0u) {
        close_frame_for_pass(textures);
    }
    // The picture is sampled until the key's next pass.
    TargetSlot& slot = target_slots_[target_key_];
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(slot.set.color.Get(), gpu::Use::ColorWrite, gpu::Use::PixelRead);
    uses.issue();
    (void)publish_picture(target_key_, slot.width, slot.height, slot.set.color, channels, textures);
}

void RendererD3D12::retire_target_slot(TargetSlot& slot) {
    // ComPtr's operator& yields a ComPtrRef, so each resource goes through a reference.
    const auto retire = [this](Microsoft::WRL::ComPtr<ID3D12Resource>& resource) {
        if (resource) {
            retire_resource(std::move(resource));
        }
    };
    retire(slot.set.color);
    retire(slot.set.depth);
    retire(slot.set.msaa.color);
    retire(slot.set.msaa.depth);
    release_conv_table(slot.set.conv_ring);
}

// The keys target_sweep_ lets go give back their render resources (their pictures stay).
void RendererD3D12::sweep_target_slots(bool swept) {
    if (target_slots_.empty()) {
        return;
    }
    unsigned released = 0u;
    for (auto it = target_slots_.begin(); it != target_slots_.end();) {
        if (target_sweep_.goes(it->first, it->second.used, swept) && !(target_pass_active_ && it->first == target_key_)) {
            retire_target_slot(it->second);
            it = target_slots_.erase(it);
            ++released;
        } else {
            ++it;
        }
    }
    if (released != 0u && ::galaxy::diagnosing(::galaxy::kDiagnoseMemory)) {
        std::fprintf(stderr, "[target-slots] %u sets released %s, %zu left\n", released, swept ? "at the wipe" : "in play",
                     target_slots_.size());
    }
}

bool RendererD3D12::target_picture(std::uint64_t key, TextureHandle& out) const {
    if (pictures_.empty()) {
        return false;
    }
    const auto it = pictures_.find(key);
    if (it == pictures_.end()) {
        return false;
    }
    out = TextureHandle{};
    out.resource = gpu::raw(it->second.viewed);
    out.srv_index = it->second.view;
    out.width = static_cast<std::uint16_t>(it->second.viewed->GetDesc().Width);
    out.height = static_cast<std::uint16_t>(it->second.viewed->GetDesc().Height);
    out.mip_levels = 1u;
    return true;
}

bool RendererD3D12::publish_picture(std::uint64_t key, std::uint32_t width, std::uint32_t height,
                                    gpu::TextureRef texture, std::uint8_t channels, TextureStore& textures) {
    Picture& picture = pictures_[key];
    if (picture.view != ~0u && picture.viewed == texture && picture.channels == channels && picture.width == width &&
        picture.height == height) {
        return false;
    }
    if (picture.view != ~0u) {
        textures.retire_view(picture.view, std::move(picture.viewed));
    }
    picture.view = textures.allocate_view();
    picture.viewed = std::move(texture);
    picture.width = width;
    picture.height = height;
    picture.channels = channels;
    const std::array<std::uint8_t, 4> swizzle = target_channel_swizzle(channels);
    // D3D12's component mapping: 0-3 the texture's R, G, B, A, 5 one.
    D3D12_SHADER_RESOURCE_VIEW_DESC desc{};
    desc.Format = picture.viewed.Get() == live_->depth.Get() ? kSceneDepthSrvFormat : picture.viewed->GetDesc().Format;
    desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    desc.Shader4ComponentMapping = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(
        swizzle[0] == 4u ? 5u : swizzle[0], swizzle[1] == 4u ? 5u : swizzle[1], swizzle[2] == 4u ? 5u : swizzle[2],
        swizzle[3] == 4u ? 5u : swizzle[3]);
    desc.Texture2D.MipLevels = 1u;
    const auto cpu = textures.backend().srv_cpu(picture.view);
    device_->CreateShaderResourceView(picture.viewed.Get(), &desc, cpu);
    textures.backend().publish_view(picture.view);
    return true;
}

// The eye's image is the picture's size: the runtime scales it to the headset through the eye's field of view.
void RendererD3D12::xr_eye(std::uint64_t key, std::uint32_t eye, std::uint32_t serial) {
    const auto found = pictures_.find(key);
    if (found == pictures_.end() || !found->second.viewed) {
        return;
    }
    ID3D12Resource* const source = found->second.viewed.Get();
    const D3D12_RESOURCE_DESC desc = source->GetDesc();
    galaxy::xr::Graphics graphics;
    graphics.api = galaxy::xr::Api::D3D12;
    graphics.device = device_.Get();
    graphics.queue = queue_.Get();
    graphics.finish = [](void* self) { static_cast<RendererD3D12*>(self)->wait_for_gpu(); };
    graphics.renderer = this;
    auto* const image = static_cast<ID3D12Resource*>(
        galaxy::xr::eye_image(graphics, eye, serial, static_cast<std::uint32_t>(desc.Width), desc.Height));
    if (image == nullptr) {
        return;
    }
    if (!xr_rtv_heap_) {
        D3D12_DESCRIPTOR_HEAP_DESC heap{};
        heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        heap.NumDescriptors = 1u;
        d3d_check(device_->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&xr_rtv_heap_)), "CreateXrRtvHeap");
    }
    // The runtime's images are typeless (XR_KHR_D3D12_enable): the picture's encoded colour is written as it is.
    D3D12_RENDER_TARGET_VIEW_DESC view{};
    view.Format = kBackbufferFormat;
    view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = xr_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    device_->CreateRenderTargetView(image, &view, rtv);
    const DescriptorRing::Table table = srv_ring_.allocate(1);
    D3D12_SHADER_RESOURCE_VIEW_DESC read{};
    read.Format = desc.Format;
    read.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    read.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    read.Texture2D.MipLevels = 1;
    srv_ring_.write_view(table.cpu, source, read);
    const D3D12_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(desc.Width), static_cast<float>(desc.Height), 0.0f, 1.0f};
    const D3D12_RECT scissor{0, 0, static_cast<LONG>(desc.Width), static_cast<LONG>(desc.Height)};
    command_list_->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    command_list_->SetGraphicsRootSignature(s_blit_root_sig.Get());
    command_list_->SetPipelineState(blit_pipeline_.Get());
    srv_ring_.bind(command_list_.Get());
    command_list_->SetGraphicsRootDescriptorTable(0, table.gpu);
    command_list_->RSSetViewports(1, &viewport);
    command_list_->RSSetScissorRects(1, &scissor);
    command_list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    command_list_->DrawInstanced(3, 1, 0, 0);
    // The frame's own root signature and targets again: the list's next draws are the scene's.
    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    invalidate_draw_bindings();
    bind_scene();
}

bool RendererD3D12::publish_frame_pass(const FramePassRequest& params, gpu::TextureRef texture, TextureStore& textures) {
    const FrameExtent size = frame_pass_extent(live_->extent);
    return publish_picture(params.key, size.width, size.height, std::move(texture), frame_copy_channels(params.channels),
                           textures);
}

// DLSS Frame Generation's HUD-less picture (fg_hudless_*): the output scene target right after the
// upscale, before the 2D layer draws into it.
void RendererD3D12::take_fg_hudless_scene() {
    fg_hudless_scene_ = false;
    if (!frame_generation_running()) {
        return;
    }
    // In the scene's own format (10-bit, or float with HDR output): CopyResource takes no other.
    const bool wide = live_->color->GetDesc().Format == kSceneHdrColorFormat;
    if (!fg_hudless_scene_target_.color || fg_hudless_scene_target_.map != live_->map || fg_hudless_scene_target_.hdr != wide) {
        if (!create_scene_set(fg_hudless_scene_target_, fg_hudless_rtv_heap_, fg_hudless_dsv_heap_, live_->map, true, false, 1u,
                              wide)) {
            return;
        }
    }
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(live_->color.Get(), gpu::Use::ColorWrite, gpu::Use::CopySource);
    uses.texture(fg_hudless_scene_target_.color.Get(), gpu::Use::ColorWrite, gpu::Use::CopyDest);
    uses.issue();
    command_list_->CopyResource(fg_hudless_scene_target_.color.Get(), live_->color.Get());
    uses.undo();
    fg_hudless_scene_ = true;
}

// The display copy of the taken scene: the same copy into the HUD-less display picture.
void RendererD3D12::copy_fg_hudless_display(const DisplayTexture& dest) {
    const bool taken = fg_hudless_scene_;
    fg_hudless_scene_ = false;
    if (!taken || fg_hudless_scene_target_.map != live_->map || !dest.texture) {
        return;
    }
    const D3D12_RESOURCE_DESC desc = dest.texture->GetDesc();
    if (!fg_hudless_display_.texture || fg_hudless_display_.texture->GetDesc().Width != desc.Width ||
        fg_hudless_display_.texture->GetDesc().Height != desc.Height || fg_hudless_display_.texture->GetDesc().Format != desc.Format) {
        if (fg_hudless_display_.texture) {
            retire_resource(std::move(fg_hudless_display_.texture));  // P-028: no GPU drain
        }
        fg_hudless_display_.texture.Reset();
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        if (FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &desc,
                                                    gpu::Use::PixelRead, nullptr,
                                                    IID_PPV_ARGS(&fg_hudless_display_.texture)))) {
            return;
        }
        fg_hudless_display_.texture->SetName(L"DLSS-G HUD-less display picture");
    }
    fg_hudless_display_.width = dest.width;
    fg_hudless_display_.height = dest.height;
    fg_hudless_display_.rtv = allocate_conversion_rtv(fg_hudless_display_.texture.Get());
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(fg_hudless_display_.texture.Get(), gpu::Use::PixelRead, gpu::Use::ColorWrite);
    uses.issue();
    const FramePassGeometry sampling =
        frame_pass_geometry(dest.width, dest.height, live_->map);
    swap_scene_with(fg_hudless_scene_target_);
    record_conversion_blit(fg_hudless_display_.texture.Get(), dest.width, dest.height, fg_hudless_display_.rtv, kCopyLayoutDisplay, sampling.src_x, sampling.src_y, sampling.step_x, sampling.step_y);
    swap_scene_with(fg_hudless_scene_target_);
    uses.undo();
    fg_hudless_taken_ = true;
    fg_hudless_slot_ = dest.slot;
}

// The HUD-less display picture of the presented copy, presented as the frame is into a backbuffer-sized
// target that frame generation reads at the present; without one this frame, no HUD-less tag. The target is in the swap
// chain's format and written with its levels (HDR10's encoding, 10-bit SDR's), so it differs from the presented picture only
// by the HUD.
void RendererD3D12::present_fg_hudless(const DisplayTexture& source, const D3D12_VIEWPORT& viewport,
                                       const D3D12_RECT& scissor) {
    if (!frame_generation_running()) {
        return;
    }
    const bool ready = fg_hudless_display_.texture && fg_hudless_taken_ &&
                       fg_hudless_slot_ == source.slot && fg_hudless_display_.width == source.width &&
                       fg_hudless_display_.height == source.height;
    fg_hudless_taken_ = false;
    if (!ready) {
        streamline::tag_hudless(command_list_.Get(), nullptr, 0u, 0u);
        return;
    }
    const DXGI_FORMAT format = swap_chain_format();
    if (!fg_hudless_target_ || fg_hudless_target_->GetDesc().Width != host_window::backbuffer_width ||
        fg_hudless_target_->GetDesc().Height != host_window::backbuffer_height || fg_hudless_target_->GetDesc().Format != format) {
        if (fg_hudless_target_) {
            retire_resource(std::move(fg_hudless_target_));  // P-028: no GPU drain
        }
        fg_hudless_target_.Reset();
        if (!fg_hudless_target_rtv_heap_) {
            D3D12_DESCRIPTOR_HEAP_DESC dhd{};
            dhd.NumDescriptors = 1;
            dhd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            d3d_check(device_->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&fg_hudless_target_rtv_heap_)),
                      "HUD-less RTV heap");
        }
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = host_window::backbuffer_width;
        rd.Height = host_window::backbuffer_height;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = format;
        rd.SampleDesc.Count = 1;
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE cv{};
        cv.Format = format;
        cv.Color[3] = 1.0f;
        if (FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                    gpu::Use::ColorWrite, &cv,
                                                    IID_PPV_ARGS(&fg_hudless_target_)))) {
            streamline::tag_hudless(command_list_.Get(), nullptr, 0u, 0u);
            return;
        }
        fg_hudless_common_ = false;
        fg_hudless_target_->SetName(L"DLSS-G HUD-less");
        device_->CreateRenderTargetView(fg_hudless_target_.Get(), nullptr,
                                        fg_hudless_target_rtv_heap_->GetCPUDescriptorHandleForHeapStart());
    }
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = fg_hudless_target_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    // The SDKs (FSR 3, Streamline) record legacy barriers on it: on the enhanced path it is handed to them in the common
    // layout, as the depth and motion are (record_temporal_upscale), and taken back here.
    BarriersD3D12 taken{command_list_.Get()};
    if (fg_hudless_common_) {
        taken.texture(fg_hudless_target_.Get(), gpu::Use::Common, gpu::Use::ColorWrite);
        taken.issue();
        fg_hudless_common_ = false;
    }
    constexpr float kBlack[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    command_list_->ClearRenderTargetView(rtv, kBlack, 0, nullptr);
    command_list_->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    srv_ring_.bind(command_list_.Get());
    if (post_process_.ready()) {
        const D3D12_RESOURCE_DESC desc = fg_hudless_display_.texture->GetDesc();
        PostOutput shown = hdr_active_ ? hdr_output_ : PostOutput{};
        shown.ten_bit = ten_bit_active_;
        post_process_.record(command_list_.Get(), srv_ring_, fg_hudless_display_.texture.Get(),
                             static_cast<unsigned>(desc.Width), desc.Height, rtv, viewport, frame_index_,
                             kFramesInFlight, shown);
    } else {
        const DescriptorRing::Table tbl = srv_ring_.allocate(1);
        D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = fg_hudless_display_.texture->GetDesc().Format;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2D.MipLevels = 1;
        srv_ring_.write_view(tbl.cpu, fg_hudless_display_.texture.Get(), sd);
        command_list_->SetGraphicsRootSignature(s_blit_root_sig.Get());
        command_list_->SetPipelineState(blit_pipeline_.Get());
        srv_ring_.bind(command_list_.Get());
        command_list_->SetGraphicsRootDescriptorTable(0, tbl.gpu);
        command_list_->RSSetViewports(1, &viewport);
        command_list_->RSSetScissorRects(1, &scissor);
        command_list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        command_list_->DrawInstanced(3, 1, 0, 0);
    }
    invalidate_draw_bindings();
    if (BarrierPath::enhanced()) {
        BarriersD3D12 handed{command_list_.Get()};
        handed.texture(fg_hudless_target_.Get(), gpu::Use::ColorWrite, gpu::Use::Common);
        handed.issue();
        fg_hudless_common_ = true;
    }
    streamline::tag_hudless(command_list_.Get(), fg_hudless_target_.Get(), host_window::backbuffer_width, host_window::backbuffer_height,
                            fg_hudless_common_);
    fg_hudless_ready_ = true;
    // Back to the backbuffer for the overlays.
    const UINT buf_idx = swap_chain_->GetCurrentBackBufferIndex();
    D3D12_CPU_DESCRIPTOR_HANDLE back_rtv = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    back_rtv.ptr += static_cast<SIZE_T>(buf_idx) * device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    command_list_->OMSetRenderTargets(1, &back_rtv, FALSE, nullptr);
}

void RendererD3D12::record_scene_aa() {
    const GpuPassScope pass{*this, GpuPass::SceneAa};
    if (!post_process_.ready() || scene_temporal_ || !live_->color ||
        post_process_.settings().aa == PostProcessSettings::Aa::kOff) {
        return;
    }
    resolve_scene(false, true);
    // The picture the display copy takes decides AUTO.
    const auto aspect = galaxy::drawn_display_aspect();
    galaxy::ContentViewport content = galaxy::fit_content_viewport(
        static_cast<int>(host_window::backbuffer_width), static_cast<int>(host_window::backbuffer_height),
        aspect ? aspect->content_aspect : galaxy::kDesignContentAspect);
    if (display_in_) {
        content = {0, 0, static_cast<int>(content_output_.width), static_cast<int>(content_output_.height)};
    }
    const D3D12_RESOURCE_DESC desc = live_->color->GetDesc();
    // A scene target whose image may change hands (take_scene's) trades it to the passes instead of copying it.
    PostProcessor::SceneTrade trade;
    if (can_trade_scene()) {
        trade = [this](gpu::TextureRef spare) { return swap_scene_color(std::move(spare)); };
    }
    static_cast<void>(post_process_.record_scene_aa(
        command_list_.Get(), srv_ring_, live_->color.Get(), live_->rtv, static_cast<unsigned>(desc.Width),
        desc.Height, live_->map.width, live_->map.height,
        static_cast<unsigned>(std::max(content.width, 1)), static_cast<unsigned>(std::max(content.height, 1)),
        frame_index_, kFramesInFlight, live_->msaa.samples, trade));
    if (live_->msaa.samples > 1u) {
        live_->msaa.color_dirty = true;
    }
    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    invalidate_draw_bindings();
    bound_rt_aux_ = 0xFFu;
}

// The wide colour targets for the live scene target's size and samples, over its depth. False when the device cannot
// make them: the scene then stays in the scene target.
bool RendererD3D12::ensure_wide_set(SceneTargetSet& set, ComPtr<ID3D12DescriptorHeap>& rtv_heap, DXGI_FORMAT format) {
    const D3D12_RESOURCE_DESC desc = live_->color->GetDesc();
    const unsigned samples = live_->msaa.samples;
    const bool same = set.color && set.color->GetDesc().Width == desc.Width &&
                      set.color->GetDesc().Height == desc.Height && set.color->GetDesc().Format == format &&
                      set.msaa.samples == samples;
    if (!same) {
        retire_scene_set(set, false);  // P-028: no GPU drain
        if (!rtv_heap) {
            D3D12_DESCRIPTOR_HEAP_DESC heap{};
            heap.NumDescriptors = 2;
            heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            d3d_check(device_->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&rtv_heap)), "wide scene RTV heap");
        }
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = desc.Width;
        rd.Height = desc.Height;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = format;
        rd.SampleDesc.Count = 1;
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE cv{};
        cv.Format = format;
        cv.Color[3] = 1.0f;
        if (FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::ColorWrite, &cv,
                                                    IID_PPV_ARGS(&set.color)))) {
            return false;
        }
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtv_heap->GetCPUDescriptorHandleForHeapStart();
        device_->CreateRenderTargetView(set.color.Get(), nullptr, rtv);
        set.rtv = rtv;
        if (samples > 1u) {
            rd.SampleDesc.Count = samples;
            if (FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::ColorWrite,
                                                        &cv, IID_PPV_ARGS(&set.msaa.color)))) {
                set.color.Reset();
                return false;
            }
            rtv.ptr += device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
            device_->CreateRenderTargetView(set.msaa.color.Get(), nullptr, rtv);
            set.rtv = rtv;
        }
        set.msaa.samples = samples;
        set.depth.Reset();
    }
    if (samples > 1u && !live_->msaa.depth_srv) {
        write_msaa_depth_view(live_->msaa);
    }
    set.hdr = format == kSceneHdrColorFormat;
    set.map = live_->map;
    set.extent = live_->extent;
    set.dsv = live_->dsv;
    set.msaa.depth = live_->msaa.depth;
    set.msaa.dsv_heap = live_->msaa.dsv_heap;
    set.msaa.depth_srv = live_->msaa.depth_srv;
    set.msaa.color_dirty = false;
    set.msaa.depth_dirty = live_->msaa.depth_dirty;
    if (set.depth != live_->depth) {
        set.depth = live_->depth;
        write_scene_set_views(set, set.conv_table ? *set.conv_table : fresh_persistent(2u));
    }
    return true;
}

bool RendererD3D12::begin_wide_scene(bool wanted, const SceneClearValues* initial_clear) {
    end_layer_2d();  // a scene begins: the 2D layer before it goes back into the float scene
    if (!wanted || wide_live_ || float_scene_ || !live_->color || output_scene_active_ || target_pass_active_ ||
        !camera_pass_.can_show(live_->msaa.samples)) {
        return false;
    }
    SceneTargetSet& set = hdr_scene_scene_;
    wide_scene_used_step_ = idle_clock();
    if (!ensure_wide_set(set, hdr_scene_rtv_heap_)) {
        return false;
    }
    if (initial_clear != nullptr) {
        const GpuPassScope pass{*this, GpuPass::Camera};
        swap_scene_with(set);
        wide_live_ = true;
        command_list_->ClearRenderTargetView(live_->rtv, initial_clear->color.data(), 0u, nullptr);
        command_list_->ClearDepthStencilView(live_->dsv, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL,
                                             initial_clear->reversed_depth, 0u, 0u, nullptr);
        live_->msaa.color_dirty = live_->msaa.samples > 1u;
        live_->msaa.depth_dirty = live_->msaa.samples > 1u;
        invalidate_draw_bindings();
        bound_rt_aux_ = 0xFFu;
        bind_scene();
        return true;
    }
    record_hdr_begin();
    return true;
}

void RendererD3D12::record_hdr_begin() {
    const GpuPassScope pass{*this, GpuPass::Camera};
    SceneTargetSet& set = hdr_scene_scene_;
    // What the scene target holds goes on under the scene.
    resolve_scene(false, true);
    SceneCamera::WidenInputs in{};
    in.picture = live_->color.Get();
    in.rtv = set.rtv;
    // The drawn part (dynamic resolution's rectangle; the whole target without it): the wide set is made at the same
    // extent and the scene goes on in the same part of it (ensure_wide_set gave it this map).
    in.width = live_->map.width;
    in.height = live_->map.height;
    in.samples = live_->msaa.samples;
    static_cast<void>(camera_pass_.widen(command_list_.Get(), srv_ring_, in));
    set.msaa.color_dirty = live_->msaa.samples > 1u;
    set.msaa.depth_dirty = live_->msaa.depth_dirty;
    swap_scene_with(set);
    wide_live_ = true;
    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    bound_rt_aux_ = 0xFFu;
    bind_scene();
}

void RendererD3D12::end_wide_scene() {
    if (!wide_live_) {
        return;
    }
    record_hdr_end();
}

void RendererD3D12::record_hdr_end() {
    if (!wide_live_) {
        return;
    }
    const GpuPassScope pass{*this, GpuPass::Camera};
    resolve_scene(true, true);
    SceneTargetSet& set = hdr_scene_scene_;
    swap_scene_with(set);
    wide_live_ = false;
    live_->msaa.depth_dirty = set.msaa.depth_dirty;
    const bool resolve_output = set.msaa.samples > 1u && output_frame_for_window() == live_->map &&
                                ensure_output_scene(live_->map);
    if (resolve_output) {
        swap_scene_sets();
        const auto far_values = make_scene_clear_values(0x000000FFu);
        command_list_->ClearDepthStencilView(live_->dsv, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL,
                                             far_values.reversed_depth, 0u, 0u, nullptr);
    }
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const float seconds =
        camera_clock_.since(frame_index_, now, (::galaxy::extensions::flags() & NEBULA_EXT_FIXED_STEPS) != 0u);
    SceneCamera::Inputs in{};
    in.wide = set.color.Get();
    in.wide_ms = set.msaa.samples > 1u ? set.msaa.color.Get() : nullptr;
    in.depth = set.depth.Get();
    in.rtv = live_->rtv;
    // The drawn part of the wide set (its map, the rectangle): what the camera meters and writes.
    in.width = set.map.width;
    in.height = set.map.height;
    in.samples = set.msaa.samples;
    in.resolve = resolve_output;
    in.seconds = seconds;
    static_cast<void>(camera_pass_.record(command_list_.Get(), srv_ring_, in));
    if (live_->msaa.samples > 1u) {
        live_->msaa.color_dirty = true;
    }
    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    invalidate_draw_bindings();
    bound_rt_aux_ = 0xFFu;
    bind_scene();
}

ID3D12PipelineState* RendererD3D12::layer_pipeline(bool merge, unsigned samples) {
    const unsigned index = std::min(static_cast<unsigned>(std::countr_zero(samples)), 3u);
    ComPtr<ID3D12PipelineState>& slot = merge ? layer2d_merge_pipelines_[index] : layer2d_start_pipelines_[index];
    if (slot) {
        return slot.Get();
    }
    if (merge && !layer2d_merge_root_) {
        // t0 the layer as drawn, t1 as it started (one table); Load only, no sampler.
        D3D12_DESCRIPTOR_RANGE range{};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.NumDescriptors = 2;
        D3D12_ROOT_PARAMETER param{};
        param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        param.DescriptorTable.NumDescriptorRanges = 1;
        param.DescriptorTable.pDescriptorRanges = &range;
        param.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC rsd{};
        rsd.NumParameters = 1;
        rsd.pParameters = &param;
        ComPtr<ID3DBlob> blob, err;
        if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err)) ||
            FAILED(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                IID_PPV_ARGS(&layer2d_merge_root_)))) {
            return nullptr;
        }
    }
    const UtilityShaderBytes vs = utility_shader(UtilityShader::BlitVs);
    const UtilityShaderBytes ps = utility_shader(merge ? UtilityShader::LayerMergePs : UtilityShader::SceneConversionPs);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = merge ? layer2d_merge_root_.Get() : s_conv_root_sig.Get();
    pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.SampleMask = UINT_MAX;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.DepthStencilState.DepthEnable = FALSE;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = merge ? kSceneHdrColorFormat : kSceneColorFormat;
    pd.SampleDesc.Count = samples;
    if (FAILED(core::utility_pipeline(device_.Get(), pd, &slot))) {
        slot.Reset();
        return nullptr;
    }
    return slot.Get();
}

ID3D12PipelineState* RendererD3D12::layer_start_pair_pipeline() {
    if (layer2d_start_pair_) {
        return layer2d_start_pair_.Get();
    }
    const UtilityShaderBytes vs = utility_shader(UtilityShader::BlitVs);
    const UtilityShaderBytes ps = utility_shader(UtilityShader::LayerStartPs);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = s_conv_root_sig.Get();
    pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;  // both targets: no independent blend
    pd.SampleMask = UINT_MAX;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.DepthStencilState.DepthEnable = FALSE;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 2;
    pd.RTVFormats[0] = kSceneColorFormat;
    pd.RTVFormats[1] = kSceneColorFormat;
    pd.SampleDesc.Count = 1;
    if (FAILED(core::utility_pipeline(device_.Get(), pd, &layer2d_start_pair_))) {
        layer2d_start_pair_.Reset();
        return nullptr;
    }
    return layer2d_start_pair_.Get();
}

void RendererD3D12::record_layer_draw(ID3D12PipelineState* pipeline, ID3D12RootSignature* root,
                                      const D3D12_CPU_DESCRIPTOR_HANDLE* rtvs, unsigned count, unsigned width,
                                      unsigned height, D3D12_GPU_DESCRIPTOR_HANDLE table, bool constants) {
    command_list_->OMSetRenderTargets(count, rtvs, FALSE, nullptr);
    bound_rt_aux_ = 0u;
    const D3D12_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
    const D3D12_RECT scissor{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    command_list_->RSSetViewports(1, &viewport);
    command_list_->RSSetScissorRects(1, &scissor);
    command_list_->SetGraphicsRootSignature(root);
    command_list_->SetPipelineState(pipeline);
    srv_ring_.bind(command_list_.Get());
    if (constants) {
        // Every channel, one source pixel to one: the scene as it is, its light past white ended at white.
        const SceneConversionShaderConstants c = make_scene_conversion_constants(0u, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f);
        command_list_->SetGraphicsRoot32BitConstants(0, kSceneConversionConstantCount, &c, 0);
        command_list_->SetGraphicsRootDescriptorTable(1, table);
    } else {
        command_list_->SetGraphicsRootDescriptorTable(0, table);
    }
    command_list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    command_list_->DrawInstanced(3, 1, 0, 0);
}

void RendererD3D12::begin_layer_2d() {
    if (!float_scene_ || !live_->hdr || layer2d_live_ || layer2d_failed_ || wide_live_ || target_pass_active_ ||
        !live_->color) {
        return;
    }
    layer2d_used_step_ = idle_clock();
    const unsigned samples = live_->msaa.samples;
    // Without MSAA the layer and its kept start have the same samples and format: one draw writes both. With MSAA the
    // layer takes every sample and the start one: two draws.
    ID3D12PipelineState* const start = samples > 1u ? layer_pipeline(false, samples) : layer_start_pair_pipeline();
    ID3D12PipelineState* const start_base = samples > 1u ? layer_pipeline(false, 1u) : start;
    if (start == nullptr || start_base == nullptr || layer_pipeline(true, samples) == nullptr) {
        layer2d_failed_ = true;
        std::cerr << "[hdr] 2D layer pipelines failed: the HUD is drawn in the float scene\n";
        return;
    }
    if (!ensure_wide_set(layer2d_set_, layer2d_rtv_heap_, kSceneColorFormat)) {
        return;
    }
    const D3D12_RESOURCE_DESC desc = live_->color->GetDesc();
    if (!layer2d_base_ || layer2d_base_->GetDesc().Width != desc.Width || layer2d_base_->GetDesc().Height != desc.Height) {
        if (layer2d_base_) {
            retire_resource(std::move(layer2d_base_));
        }
        if (!layer2d_base_rtv_heap_) {
            D3D12_DESCRIPTOR_HEAP_DESC heap{};
            heap.NumDescriptors = 1;
            heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            d3d_check(device_->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&layer2d_base_rtv_heap_)), "2D layer start RTV heap");
        }
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = desc.Width;
        rd.Height = desc.Height;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = kSceneColorFormat;
        rd.SampleDesc.Count = 1;
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE cv{};
        cv.Format = kSceneColorFormat;
        cv.Color[3] = 1.0f;
        if (FAILED(create_texture(device_.Get(), &hp, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::ColorWrite, &cv,
                                  IID_PPV_ARGS(&layer2d_base_)))) {
            return;
        }
        device_->CreateRenderTargetView(layer2d_base_.Get(), nullptr,
                                        layer2d_base_rtv_heap_->GetCPUDescriptorHandleForHeapStart());
    }
    const GpuPassScope pass{*this, GpuPass::FramePass};
    // The float scene in one sample a pixel, read by both starts: the layer's target (each sample) and its copy.
    resolve_scene(false);
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(live_->color.Get(), gpu::Use::ColorWrite, gpu::Use::PixelRead);
    uses.issue();
    const D3D12_GPU_DESCRIPTOR_HANDLE source = srv_ring_.gpu_at(live_->conv_color_index);
    const unsigned width = static_cast<unsigned>(desc.Width);
    const unsigned height = desc.Height;
    const D3D12_CPU_DESCRIPTOR_HANDLE targets[2] = {layer2d_set_.rtv,
                                                    layer2d_base_rtv_heap_->GetCPUDescriptorHandleForHeapStart()};
    if (samples > 1u) {
        record_layer_draw(start, s_conv_root_sig.Get(), &targets[0], 1u, width, height, source, true);
        record_layer_draw(start_base, s_conv_root_sig.Get(), &targets[1], 1u, width, height, source, true);
    } else {
        record_layer_draw(start, s_conv_root_sig.Get(), targets, 2u, width, height, source, true);
    }
    uses.undo();
    layer2d_set_.msaa.color_dirty = samples > 1u;
    swap_scene_with(layer2d_set_);
    layer2d_live_ = true;
    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    invalidate_draw_bindings();
    bound_rt_aux_ = 0xFFu;
    bind_scene();
}

void RendererD3D12::end_layer_2d() {
    if (!layer2d_live_) {
        return;
    }
    const GpuPassScope pass{*this, GpuPass::FramePass};
    // The layer as drawn, one sample a pixel (what the merge compares with its start).
    resolve_scene(false);
    swap_scene_with(layer2d_set_);
    layer2d_live_ = false;
    live_->msaa.depth_dirty = layer2d_set_.msaa.depth_dirty;
    const D3D12_RESOURCE_DESC desc = live_->color->GetDesc();
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(layer2d_set_.color.Get(), gpu::Use::ColorWrite, gpu::Use::PixelRead);
    uses.texture(layer2d_base_.Get(), gpu::Use::ColorWrite, gpu::Use::PixelRead);
    uses.issue();
    const DescriptorRing::Table table = srv_ring_.allocate(2);
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Texture2D.MipLevels = 1;
    view.Format = kSceneColorFormat;
    srv_ring_.write_view(table.cpu, layer2d_set_.color.Get(), view);
    D3D12_CPU_DESCRIPTOR_HANDLE second = table.cpu;
    second.ptr += device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    srv_ring_.write_view(second, layer2d_base_.Get(), view);
    // Into the float set's target (each sample with MSAA, resolved again when next read).
    record_layer_draw(layer_pipeline(true, live_->msaa.samples), layer2d_merge_root_.Get(), &live_->rtv, 1u,
                      static_cast<unsigned>(desc.Width), desc.Height, table.gpu, false);
    uses.undo();
    if (live_->msaa.samples > 1u) {
        live_->msaa.color_dirty = true;
    }
    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    invalidate_draw_bindings();
    bound_rt_aux_ = 0xFFu;
    bind_scene();
}

// The scene target's depth, single-sample (MSAA resolves it, sample 0), read by the occlusion; the product lands on the
// scene target's own colour target, every sample of a multisampled one.
// Ray tracing's hooks (core/rt_walk.h): the frame's commands and descriptors for the tracer's passes, and the scene's depth as
// a pass reads it. The tracer's passes leave their own pipeline bound: the next draw binds the scene's again.
RendererD3D12::RtCommands RendererD3D12::rt_commands_begin() { return {command_list_.Get(), &srv_ring_, queue_.Get()}; }

bool RendererD3D12::rt_reactive_begin(rt::TextureView& reactive) {
    if (!reactive_scene_ || !reactive_target_ ||
        (reactive_target_->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) == D3D12_RESOURCE_FLAG_NONE) {
        return false;
    }
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(reactive_target_.Get(), gpu::Use::ColorWrite, gpu::Use::ComputeWrite);
    uses.issue();
    reactive = {reactive_target_.Get(), static_cast<std::uint32_t>(kReactiveMaskFormat)};
    return true;
}

void RendererD3D12::rt_reactive_end() {
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(reactive_target_.Get(), gpu::Use::ComputeWrite, gpu::Use::ColorWrite);
    uses.issue();
}

bool RendererD3D12::rt_scene_color_begin(rt::ScenePicture& scene) {
    if (!scene_temporal_ || !live_->color || live_->msaa.samples > 1u || output_scene_active_ || wide_live_ || temporal_output_w_ == 0u) {
        return false;
    }
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(live_->color.Get(), gpu::Use::ColorWrite, gpu::Use::ComputeRead);
    uses.issue();
    const D3D12_RESOURCE_DESC desc = live_->color->GetDesc();
    scene.picture = {live_->color.Get(), static_cast<std::uint32_t>(desc.Format)};
    scene.width = live_->map.width;
    scene.height = live_->map.height;
    scene.image_width = static_cast<unsigned>(desc.Width);
    scene.image_height = desc.Height;
    scene.output_width = temporal_output_w_;
    scene.output_height = temporal_output_h_;
    scene.wide = float_scene_;
    return true;
}

void RendererD3D12::rt_scene_color_end() {
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(live_->color.Get(), gpu::Use::ComputeRead, gpu::Use::ColorWrite);
    uses.issue();
}

void* RendererD3D12::rt_commands_submit() {
    // A pipeline statistics query begins and ends on one list (parallel_record_begin keeps such frames on one too).
    if (device_gone_ || stats_query_heap_) {
        return nullptr;
    }
    const HRESULT close_hr = command_list_->Close();
    if (FAILED(close_hr)) {
        dump_device_removal(device_.Get());
        d3d_check(close_hr, "CommandList Close (sent before the async wait)");
    }
    // The frame's tables go into the heap before the GPU reads them, as at the frame's end (DescriptorRing::flush): the
    // end copies them again with what follows.
    srv_ring_.flush();
    submit_lists_.clear();
    if (mirrored_store_ != nullptr) {
        if (ID3D12CommandList* const acquire = mirrored_store_->backend().submit_uploads(queue_.Get())) {
            submit_lists_.push_back(acquire);
        }
    }
    submit_lists_.insert(submit_lists_.end(), frame_lists_.begin(), frame_lists_.end());
    submit_lists_.push_back(command_list_.Get());
    {
        const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::Submit);
        queue_->ExecuteCommandLists(static_cast<UINT>(submit_lists_.size()), submit_lists_.data());
    }
    frame_lists_.clear();
    submit_lists_.clear();
    // The frame goes on in another list on its allocator, as after a recorded pass (parallel_record_end).
    if (segment_lists_.size() <= segments_used_) {
        Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> made;
        d3d_check(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators_[frame_slot_].Get(), nullptr,
                                             IID_PPV_ARGS(&made)),
                  "CreateCommandList (frame continues after the async wait)");
        d3d_check(made->Close(), "CommandList Close (frame continues after the async wait)");
        segment_lists_.push_back(std::move(made));
    }
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList>& next = segment_lists_[segments_used_++];
    d3d_check(next->Reset(allocators_[frame_slot_].Get(), nullptr), "CommandList Reset (frame continues after the async wait)");
    std::swap(command_list_, next);  // `next` keeps the sent list alive until the frame's fence passes
    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    const unsigned aux = bound_rt_aux_ == 0xFFu ? 0u : bound_rt_aux_;
    set_render_targets(command_list_.Get(), aux);
    bound_rt_aux_ = static_cast<std::uint8_t>(aux);
    srv_ring_.bind(command_list_.Get());
    invalidate_draw_bindings();
    encoder_.attach(command_list_.Get());
    if (mirrored_store_ != nullptr) {
        mirrored_store_->backend().set_upload_list(command_list_.Get());
    }
    return command_list_.Get();
}

void RendererD3D12::rt_commands_end() {
    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    invalidate_draw_bindings();
    bound_rt_aux_ = 0xFFu;
}

bool RendererD3D12::rt_depth_begin(rt::TextureView& depth, unsigned& width, unsigned& height) {
    if (!live_->depth || !live_->color || live_->msaa.samples > 1u) {
        return false;
    }
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(live_->depth.Get(), gpu::Use::DepthWrite, gpu::Use::ShaderRead);
    uses.issue();
    const D3D12_RESOURCE_DESC desc = live_->depth->GetDesc();
    depth = {live_->depth.Get(), static_cast<std::uint32_t>(kSceneDepthSrvFormat)};
    width = std::min(live_->map.width, static_cast<unsigned>(desc.Width));
    height = std::min(live_->map.height, desc.Height);
    return true;
}

void RendererD3D12::rt_depth_end() {
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(live_->depth.Get(), gpu::Use::ShaderRead, gpu::Use::DepthWrite);
    uses.issue();
}

bool RendererD3D12::rt_target_read_begin(std::uint64_t key, rt::TextureView& view) {
    const auto found = target_slots_.find(key);
    if (found == target_slots_.end() || !found->second.set.color || (target_pass_active_ && target_key_ == key)) {
        return false;
    }
    ID3D12Resource* const color = found->second.set.color.Get();
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(color, gpu::Use::PixelRead, gpu::Use::ShaderRead);  // as end_target_pass left it
    uses.issue();
    view = {color, static_cast<std::uint32_t>(color->GetDesc().Format)};
    return true;
}

void RendererD3D12::rt_target_read_end(std::uint64_t key) noexcept {
    const auto found = target_slots_.find(key);
    if (found == target_slots_.end() || !found->second.set.color) {
        return;
    }
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(found->second.set.color.Get(), gpu::Use::ShaderRead, gpu::Use::PixelRead);  // as its next pass takes it
    uses.issue();
}

bool RendererD3D12::rt_over_ready() const noexcept {
    return live_->color && live_->msaa.samples <= 1u && s_blit_root_sig;
}

void RendererD3D12::rt_blit(void* image, unsigned width, unsigned height, RtBlit mode) {
    if (image == nullptr || !rt_over_ready() || width == 0u || height == 0u) {
        return;
    }
    auto* const texture = static_cast<ID3D12Resource*>(image);
    const DXGI_FORMAT format = live_->color->GetDesc().Format;
    auto& pipelines = rt_apply_pipelines_[static_cast<unsigned>(mode)];
    auto& formats = rt_apply_formats_[static_cast<unsigned>(mode)];
    ID3D12PipelineState* pipeline = nullptr;
    for (std::size_t i = 0; i < std::size(pipelines) && pipeline == nullptr; ++i) {
        if (pipelines[i] && formats[i] == format) {
            pipeline = pipelines[i].Get();
        } else if (!pipelines[i]) {
            // The tracer's words, one pixel to one, under a multiply blend (the colour becomes colour x factor) or an add (colour + the
            // traced light), or a picture, one pixel to one as well, over the colour by its alpha (the clear layer's); the target's
            // alpha stays.
            const UtilityShaderBytes vs = utility_shader(UtilityShader::BlitVs);
            const UtilityShaderBytes ps = utility_shader(mode == RtBlit::Over ? UtilityShader::OverPs : UtilityShader::TracedPs);
            D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
            pd.pRootSignature = s_blit_root_sig.Get();
            pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
            pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
            D3D12_RENDER_TARGET_BLEND_DESC& blend = pd.BlendState.RenderTarget[0];
            blend.BlendEnable = TRUE;
            blend.SrcBlend = mode == RtBlit::Multiply ? D3D12_BLEND_ZERO : mode == RtBlit::Add ? D3D12_BLEND_ONE : D3D12_BLEND_SRC_ALPHA;
            blend.DestBlend = mode == RtBlit::Multiply ? D3D12_BLEND_SRC_COLOR
                              : mode == RtBlit::Add    ? D3D12_BLEND_ONE
                                                       : D3D12_BLEND_INV_SRC_ALPHA;
            blend.BlendOp = D3D12_BLEND_OP_ADD;
            blend.SrcBlendAlpha = D3D12_BLEND_ZERO;
            blend.DestBlendAlpha = D3D12_BLEND_ONE;
            blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            blend.LogicOp = D3D12_LOGIC_OP_NOOP;
            blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
            pd.SampleMask = UINT_MAX;
            pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            pd.RasterizerState.DepthClipEnable = TRUE;
            pd.DepthStencilState.DepthEnable = FALSE;
            pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            pd.NumRenderTargets = 1;
            pd.RTVFormats[0] = format;
            pd.SampleDesc.Count = 1;
            if (FAILED(core::utility_pipeline(device_.Get(), pd, &pipelines[i]))) {
                std::fprintf(stderr, "[rt] the driver refused the traced light's blend: the scene keeps its own light\n");
                return;
            }
            formats[i] = format;
            pipeline = pipelines[i].Get();
        }
    }
    if (pipeline == nullptr) {
        return;
    }
    const DescriptorRing::Table table = srv_ring_.allocate(1);
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = texture->GetDesc().Format;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Texture2D.MipLevels = 1;
    srv_ring_.write_view(table.cpu, texture, view);
    command_list_->OMSetRenderTargets(1, &live_->rtv, FALSE, nullptr);
    command_list_->SetGraphicsRootSignature(s_blit_root_sig.Get());
    command_list_->SetPipelineState(pipeline);
    srv_ring_.bind(command_list_.Get());
    command_list_->SetGraphicsRootDescriptorTable(0, table.gpu);
    const D3D12_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
    const D3D12_RECT scissor{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    command_list_->RSSetViewports(1, &viewport);
    command_list_->RSSetScissorRects(1, &scissor);
    command_list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    command_list_->DrawInstanced(3, 1, 0, 0);
    // The draws' root signature again: rt_over draws in the middle of a pass, whose next draw sets only its arguments.
    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    invalidate_draw_bindings();
    bind_scene();
}

void RendererD3D12::record_scene_ao() {
    const GpuPassScope pass{*this, GpuPass::SceneAo};
    if (!ambient_occlusion_.ready()) {
        return;
    }
    if (!live_->depth || !live_->color) {
        ao_misses_.note(false, frame_index_, "d3d12", "no scene target");
        return;
    }
    resolve_scene(true, false);
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(live_->depth.Get(), gpu::Use::DepthWrite, gpu::Use::ShaderRead);
    uses.issue();
    const D3D12_RESOURCE_DESC desc = live_->depth->GetDesc();
    AmbientOcclusion::Inputs in{};
    in.depth = live_->depth.Get();
    in.width = std::min(live_->map.width, static_cast<unsigned>(desc.Width));
    in.height = std::min(live_->map.height, desc.Height);
    in.extent_width = static_cast<unsigned>(desc.Width);
    in.extent_height = desc.Height;
    in.lowest_sixteenths = live_->extent == scene_extent_ ? dynamic_resolution_.lowest_sixteenths() : 16u;
    in.color_rtv = live_->rtv;
    in.samples = live_->msaa.samples;
    in.hdr = live_->hdr;
    in.view = scene_ao_view_;
    in.ssao = get_render_config().ambient_occlusion_ssao;
    in.objects = &scene_ao_objects_;
    // Read in this frame alone: the constant ring, whose chunks take any count of occluders (the matrix ring holds the
    // walk's rows, sized before the walk, and throws past its spill).
    in.ring = &constant_ring_;
    // A frame it could not draw (its pipeline, targets or upload memory) is noted: the game's own shade comes back after a few.
    ao_misses_.note(ambient_occlusion_.record(command_list_.Get(), srv_ring_, in, frame_index_, kFramesInFlight), frame_index_, "d3d12",
                    "its pipeline, targets or upload memory");
    uses.undo();
    if (live_->msaa.samples > 1u) {
        live_->msaa.color_dirty = true;
    }
    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    invalidate_draw_bindings();
    bound_rt_aux_ = 0xFFu;
}


// The game's bloom on the scene target's single-sample colour (MSAA resolves it first); the composite lands on every sample of
// a multisampled scene target.
void RendererD3D12::game_bloom(std::uint32_t kind, const bloom::Values& v) {
    if (!game_bloom_.ready() || !live_->color) {
        return;
    }
    const GpuPassScope pass{*this, GpuPass::Bloom};
    // The bloom's hold over MSAA resolves the scene straight into its kept scene (P-025); every other use reads the
    // resolved scene.
    const bool hold_samples = kind == NEBULA_PASS_BLOOM_HOLD && live_->msaa.samples > 1u && live_->msaa.color;
    if (!hold_samples) {
        resolve_scene(false, true);
    }
    const D3D12_RESOURCE_DESC desc = live_->color->GetDesc();
    GameBloom::Inputs in{};
    in.scene_target = live_->color.Get();
    in.rtv = live_->rtv;
    in.samples = live_->msaa.samples;
    in.hdr = live_->hdr;
    // HDR output's float scene: the bloom from the real brightness (P-289). The wide scene of SDR output keeps the
    // 8-bit target's clamp.
    in.unclamped = float_scene_;
    in.traced = rt::rt_active();
    in.scale = static_cast<float>(live_->map.height / kAuthoredLines);
    in.frame_width = std::min(live_->map.width, static_cast<unsigned>(desc.Width));
    in.frame_height = std::min(live_->map.height, static_cast<unsigned>(desc.Height));
    in.extent_width = std::min(live_->extent.width, static_cast<unsigned>(desc.Width));
    in.extent_height = std::min(live_->extent.height, static_cast<unsigned>(desc.Height));
    in.lowest_sixteenths = live_->extent == scene_extent_ ? dynamic_resolution_.lowest_sixteenths() : 16u;
    if (kind == NEBULA_PASS_BLOOM_HOLD) {
        if (live_->msaa.samples <= 1u) {
            // The scene and the bloom's image trade places instead of the scene being copied (the wide scene's too: its
            // set keeps its own conversion table). The hold leaves the new target black for the bloom's objects, over the
            // same depth.
            gpu::TextureRef picture =
                swap_scene_color(game_bloom_.take_kept_image(command_list_.Get(), in, frame_index_, kFramesInFlight));
            game_bloom_.keep_picture(std::move(picture), in);
            clear_scene(0x000000FFu, true, false);
            return;
        }
        if (!game_bloom_.keep_resolved(command_list_.Get(), in, live_->msaa.color.Get(), frame_index_, kFramesInFlight)) {
            resolve_scene(false, true);
            static_cast<void>(game_bloom_.keep(command_list_.Get(), in, frame_index_, kFramesInFlight));
        }
        clear_scene(0x000000FFu, true, false);  // kept: the frame black for the bloom's objects
        return;
    }
    {
        GameBloom::Params p{};
        p.threshold = v.threshold;
        p.intensity = v.intensity;
        if (kind == NEBULA_PASS_BLOOM_NORMAL) {
            p.kind = GameBloom::Kind::Normal;
            p.tap1 = v.tap1;
            p.tap2 = v.tap2;
            p.ring_x = v.ring;
        } else {
            p.kind = GameBloom::Kind::Simple;
            p.channel = v.channel;
            p.tap1 = v.tap1;
            p.ring_y = v.ring;
        }
        if (!(p.ring_x > 0.0f && p.ring_x < 16.0f) || !(p.ring_y > 0.0f && p.ring_y < 16.0f)) {
            p.ring_x = p.ring_y = 1.0f;
        }
        p.strength = static_cast<float>(std::min(get_render_config().bloom, kMaxBloom)) / 100.0f;
        if (kind == NEBULA_PASS_BLOOM_SIMPLE &&
            bloom::adds_nothing(p.threshold, p.channel, p.tap1, p.intensity, p.strength)) {
            return;  // simple bloom adds nothing: leave live scene untouched
        }
        // R8.6: single-sample normal bloom trades the untouched kept scene back into place before apply() reads the
        // glow target and adds only the bloom onto it.
        if (kind == NEBULA_PASS_BLOOM_NORMAL && live_->msaa.samples <= 1u && game_bloom_.kept_by_trade(in)) {
            if (bloom::adds_nothing(p.threshold, 0u, p.tap1, p.intensity, p.strength)) {
                game_bloom_.set_aside(swap_scene_color(game_bloom_.take_kept_back(command_list_.Get())), in);
                return;
            }
            game_bloom_.give_glow(swap_scene_color(game_bloom_.take_kept_back(command_list_.Get())), in);
            in.scene_target = live_->color.Get();
            in.rtv = live_->rtv;
        }
        if (!game_bloom_.apply(command_list_.Get(), srv_ring_, in, p, frame_index_, kFramesInFlight)) {
            return;
        }
    }
    if (live_->msaa.samples > 1u) {
        live_->msaa.color_dirty = true;
    }
    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    invalidate_draw_bindings();
    bound_rt_aux_ = 0xFFu;
}

void RendererD3D12::begin_screenshot_frame() {
    use_shot_set(false);
    shot_output_ = {};
    shot_due_ = screenshot::frame_begins();
    if (!shot_due_) {
        return;
    }
    const screenshot::Size size = screenshot::compose_size({content_output_.width, content_output_.height},
                                                           {upscale_output_.width, upscale_output_.height});
    if (content_output_.empty() || size.width == 0u) {
        return;
    }
    std::uint64_t usage = 0u;
    std::uint64_t budget = 0u;
    if (memory_.read_now(usage, budget)) {
        if (const std::uint64_t asked = galaxy::extensions::vram_budget_bytes(); asked != 0u) {
            budget = asked;
        }
        if (usage + std::uint64_t{size.width} * size.height * screenshot::kBytesPerPixel > budget) {
            std::cerr << "[screenshot] no video memory for " << size.width << "x" << size.height << ": the window's size\n";
            return;
        }
    }
    shot_output_ = FrameMap(size.width, size.height);
}

void RendererD3D12::use_shot_set(bool use) {
    if (use == shot_set_in_) {
        return;
    }
    std::swap(alt_scene_, shot_scene_);
    std::swap(alt_scene_rtv_heap_, shot_rtv_heap_);
    std::swap(alt_scene_dsv_heap_, shot_dsv_heap_);
    shot_set_in_ = use;
    if (!use && shot_scene_.color) {
        // Frames in flight and this frame's list may still name them.
        retire_resource(std::move(shot_scene_.color));
        retire_resource(std::move(shot_scene_.depth));
        shot_scene_.color.Reset();
        shot_scene_.depth.Reset();
        shot_scene_.map = shot_scene_.extent = FrameMap{};
        release_conv_table(shot_scene_.conv_ring);
    }
}

bool RendererD3D12::begin_output_scene(bool resolve_msaa_only) {
    const RenderConfig cfg = get_render_config();
    // The 2D layer's size (hud_extent) in the output's place; a screenshot and Nebula's menus keep the output's own.
    const auto layer = [&](const FrameMap& full_size) {
        if (display_in_ || !shot_output_.empty() || sharp_2d_requested()) return full_size;  // a display's 2D is its own pixels
        const Extent made = hud_extent(cfg, {full_size.width, full_size.height},
                                       upscale_output_.empty() ? Extent{full_size.width, full_size.height}
                                                               : Extent{upscale_output_.width, upscale_output_.height});
        return FrameMap(made.first, made.second);
    };
    if (resolve_msaa_only && (output_scene_active_ || scene_temporal_ || live_->msaa.samples <= 1u ||
                             (shot_output_.empty() ? layer(output_frame_for_window()) : shot_output_) != live_->map)) {
        return false;
    }
    const bool temporal = scene_temporal_;
    scene_temporal_ = false;
    // Nebula's screens with small text are drawn at the window's resolution whatever the HUD's (sharp_2d): at the
    // internal scale their letters would lose strokes on a wide or large window. Otherwise the game's layouts keep at
    // least the design's density on a window wider than 16:9 or narrower than 4:3, never above the window's.
    // Dynamic resolution's rectangle: the rest of the frame (post AA's result, the 2D layer, the display picture) at the
    // output's size, whatever the step (the HUD never follows it).
    const bool rectangle = live_->map != live_->extent;
    const FrameMap output = !shot_output_.empty() ? shot_output_
                              : layer(resolve_msaa_only || content_output_.empty() ? output_frame_for_window()
                                                                                   : content_output_);
    const FrameMap target = upscale_output_.empty() ? output : upscale_output_;
    const SceneExtents sizes{{target.width, target.height}, {live_->map.width, live_->map.height}};
    const bool full = resolve_msaa_only || temporal || rectangle ||
                      (display_in_ ? output != live_->map
                                   : render_hud_at_output(cfg, {output.width, output.height}, sizes) || sharp_2d_requested()) ||
                      (!shot_output_.empty() && output != live_->map);  // a screenshot's size, whatever the upscaler says
    if (output_scene_active_ || !full) {
        return false;
    }
    const bool as_scene = output == live_->map && !temporal && !resolve_msaa_only && !rectangle;
    if (!shot_output_.empty() && !as_scene) {
        use_shot_set(true);
        if (!ensure_output_scene(output)) {
            std::cerr << "[screenshot] no target of " << output.width << "x" << output.height << ": the window's size\n";
            use_shot_set(false);
            shot_output_ = {};
            scene_temporal_ = temporal;
            return begin_output_scene(resolve_msaa_only);
        }
    }
    if (output.empty() || as_scene || !ensure_output_scene(output)) {
        if (!as_scene || shot_output_.empty()) {
            temporal_history_valid_ = false;
        }
        return false;
    }
    // The upscaler makes the internal resolution: in the output target itself where the two are one size, else in a picture
    // of its own, which is fitted to the output before the 2D layer.
    bool upscaled = false;
    if (temporal) {
        const FrameMap made(temporal_output_w_, temporal_output_h_);
        const bool direct = made == output;  // as every frame's
        scene_temporal_ = true;
        upscaled = (direct || ensure_upscaled(made)) &&
                   record_temporal_upscale(direct ? alt_scene_.color.Get() : upscaled_.Get(), made) &&
                   (direct || record_scene_finish(upscaled_.Get(), made));
        scene_temporal_ = false;
        temporal_history_valid_ = temporal_history_valid_ && upscaled;
    } else if (!rectangle && !resolve_msaa_only &&
               (output.width < live_->map.width || output.height < live_->map.height || (display_in_ && output != live_->map) ||
                (cfg.upscaler != 0u && target != (shot_output_.empty() ? output : content_output_)))) {
        // A scene larger than the output is averaged down, and a spatial upscaler makes the internal resolution first.
        resolve_scene(false);
        upscaled = record_scene_finish(live_->color.Get(), live_->map);
    }
    if (upscaled) {
        swap_scene_sets();
        const auto far_values = make_scene_clear_values(0x000000FFu);
        command_list_->ClearDepthStencilView(
            live_->dsv, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL,
            far_values.reversed_depth, 0u, 0u, nullptr);
        if (shot_output_.empty() && !display_in_) {  // that one picture without its in-between (another size than the chain's)
            take_fg_hudless_scene();
        }
        return true;
    }
    // The whole scene scene target, resampled into the output target with the display
    // copy's identity settings (no filter, gamma 1.0, alpha kept).
    const unsigned w = output.width;
    const unsigned h = output.height;
    const FramePassGeometry sampling = frame_pass_geometry(w, h, live_->map);
    record_conversion_blit(alt_scene_.color.Get(), w, h, {}, kCopyLayoutDisplay, sampling.src_x, sampling.src_y, sampling.step_x, sampling.step_y);
    swap_scene_sets();
    const auto far_values = make_scene_clear_values(0x000000FFu);
    command_list_->ClearDepthStencilView(
        live_->dsv, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL,
        far_values.reversed_depth, 0u, 0u, nullptr);
    return true;
}

void RendererD3D12::end_output_scene() {
    end_layer_2d();
    if (output_scene_active_) {
        swap_scene_sets();
        use_shot_set(false);
    }
}

void RendererD3D12::bind_scene() {
    command_list_->OMSetRenderTargets(1, &live_->rtv, FALSE, &live_->dsv);
    bound_rt_aux_ = 0u;
    const D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(live_->map.width), static_cast<float>(live_->map.height), 0.0f, 1.0f};
    const D3D12_RECT sci{0, 0, static_cast<LONG>(live_->map.width), static_cast<LONG>(live_->map.height)};
    command_list_->RSSetViewports(1, &vp);
    command_list_->RSSetScissorRects(1, &sci);
    encoder_.forget_rects();
}

void RendererD3D12::clear_scene(std::uint32_t clear_rgba, bool color, bool depth) {
    if (live_->msaa.samples > 1u) {
        live_->msaa.color_dirty |= color;
        live_->msaa.depth_dirty |= depth;
    }
    // The whole set: nothing past the drawn part is read, and a whole clear is the fast one.
    const SceneClearValues clear = make_scene_clear_values(clear_rgba);
    if (color) {
        command_list_->ClearRenderTargetView(live_->rtv, clear.color.data(), 0u, nullptr);
    }
    if (depth) {
        // Reversed depth: far is 0, which the flipped compares pass.
        command_list_->ClearDepthStencilView(live_->dsv, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL,
                                             clear.reversed_depth, 0, 0u, nullptr);
    }
}

void RendererD3D12::clear_scene_stencil() {
    if (live_->msaa.samples > 1u) {
        live_->msaa.depth_dirty = true;
    }
    command_list_->ClearDepthStencilView(live_->dsv, D3D12_CLEAR_FLAG_STENCIL, 0.0f, 0, 0u, nullptr);
}

D3D12_CPU_DESCRIPTOR_HANDLE RendererD3D12::allocate_conversion_rtv(
    ID3D12Resource* resource) {
    if (resource == nullptr || conv_rtv_heap_ == nullptr || conv_scratch_rtv_.ptr == 0u) {
        throw std::runtime_error(
            "[RendererD3D12] conversion RTV descriptor unavailable");
    }
    // OMSetRenderTargets snapshots this CPU descriptor at recording time.
    // Reuse only if the shared slot still describes this exact resource.
    static_cast<void>(conv_scratch_rtv_slot_.bind(
        device_.Get(), resource, conv_scratch_rtv_));
    return conv_scratch_rtv_;
}

// Records the conversion blit (see kConvPs).  Handles the scene target source
// transitions; the caller transitions `dest` to RENDER_TARGET first and back
// after.  Restores the root signature + scene target binding before returning.
void RendererD3D12::record_conversion_blit(
    ID3D12Resource* dest,
    unsigned dest_w,
    unsigned dest_h,
    D3D12_CPU_DESCRIPTOR_HANDLE dest_rtv,
    std::uint8_t copy_format,
    float src_x,
    float src_y,
    float step_x,
    float step_y,
    ID3D12Resource* source) {
    BarriersD3D12 uses{command_list_.Get()};
    D3D12_GPU_DESCRIPTOR_HANDLE src_srv{};
    if (source != nullptr) {
        const DescriptorRing::Table table = srv_ring_.allocate(1);
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2D.MipLevels = 1;
        view.Format = source->GetDesc().Format;
        srv_ring_.write_view(table.cpu, source, view);
        src_srv = table.gpu;
    } else {
        resolve_scene(false);
        // scene target -> shader resource.
        uses.texture(live_->color.Get(), gpu::Use::ColorWrite, gpu::Use::PixelRead);
        uses.issue();
        src_srv = srv_ring_.gpu_at(live_->conv_color_index);
    }

    // CPU RTVs are consumed at recording time. Empty-handle callers use the
    // same shared slot writer, keeping its cached resource identity coherent.
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = dest_rtv;
    if (rtv.ptr == 0u) {
        rtv = allocate_conversion_rtv(dest);
    }

    command_list_->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    bound_rt_aux_ = 0u;
    const D3D12_VIEWPORT vp{
        0.0f, 0.0f,
        static_cast<float>(dest_w), static_cast<float>(dest_h),
        0.0f, 1.0f};
    const D3D12_RECT sci{
        0, 0, static_cast<LONG>(dest_w), static_cast<LONG>(dest_h)};
    command_list_->RSSetViewports(1, &vp);
    command_list_->RSSetScissorRects(1, &sci);
    command_list_->SetGraphicsRootSignature(s_conv_root_sig.Get());
    // A display copy one scene target pixel to one display picture pixel without gamma: its filter alone (display_filter_shader_source).
    const DXGI_FORMAT dest_format = dest->GetDesc().Format;
    const bool wide = dest_format == kSceneHdrColorFormat;
    const bool display_filter = copy_format == kCopyLayoutDisplay && step_x == 1.0f &&
                                step_y == 1.0f && (dest_format == kSceneColorFormat || wide);
    command_list_->SetPipelineState(display_filter ? (wide ? display_filter_pipeline_wide_ : display_filter_pipeline_).Get()
                                                   : (wide ? conv_pipeline_wide_ : conv_pipeline_).Get());

    // The source is the bound target: its drawn part (dynamic resolution's rectangle) bounds every sample.
    const SceneConversionShaderConstants constants = make_scene_conversion_constants(
        copy_format, src_x, src_y, step_x, step_y, static_cast<float>(live_->map.width), static_cast<float>(live_->map.height));
    command_list_->SetGraphicsRoot32BitConstants(0, kSceneConversionConstantCount, &constants, 0);
    srv_ring_.bind(command_list_.Get());
    command_list_->SetGraphicsRootDescriptorTable(1, src_srv);
    command_list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    command_list_->DrawInstanced(3, 1, 0, 0);

    // scene target back to its steady state.
    ++frame_passes_drawn_;
    uses.undo();

    // Restore the game drawing state (root signature changed; scene target RTV/DSV and full
    // viewport/scissor re-bound; per-draw viewport/scissor follow).
    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    invalidate_draw_bindings();
    bind_scene();
}

bool RendererD3D12::draw_frame_pass(
    const FramePassRequest& params, TextureStore& textures, ID3D12Resource* source) {
    if (params.channels == kCopyLayoutDisplay) {
        end_layer_2d();  // the frame shown: the 2D layer's pixels in the float scene first
    }
    const GpuPassScope pass{*this, GpuPass::FramePass};
    // The picture is the bound target's allocated size whatever part of it the frame is drawn in (dynamic
    // resolution's rectangle, resampled into it below): its texture is not made again at each step.
    const FrameExtent extent = frame_pass_extent(live_->extent);
    const UINT w = extent.width;
    const UINT h = extent.height;
    if (w == 0 || h == 0) {
        return false;
    }
    ++frame_pass_requests_;

    // Keyed by the texture, the frame shown apart.
    const std::uint8_t layout = frame_copy_layout(params.channels);
    const std::uint64_t dest_key = static_cast<std::uint64_t>(params.key) | (static_cast<std::uint64_t>(layout) << 48);

    FramePassTarget& dest = frame_pass_targets_[dest_key];
    // The frame shown keeps the scene's light past white with HDR output (float_scene_); a texture the game reads is
    // levels, as its copies always were.
    const DXGI_FORMAT dest_format =
        params.channels == kCopyLayoutDisplay || params.wide ? scene_color_format() : kSceneColorFormat;
    if (static bool said = false; !said && params.wide && dest_format != kSceneColorFormat) {
        said = true;  // the tests' word that a view's copy keeps the light past white
        std::fprintf(stderr, "[viewport] a view's picture keeps the light past white\n");
    }
    const bool created =
        !dest.texture || dest.width != w || dest.height != h || dest.texture->GetDesc().Format != dest_format;
    if (created) {
        if (dest.texture) {
            retire_resource(
                std::move(dest.texture));
        }
        dest.rtv = {};
        dest.rtv_valid = false;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width            = w;
        rd.Height           = h;
        rd.DepthOrArraySize = 1;
        rd.MipLevels        = 1;
        rd.Format           = dest_format;
        rd.SampleDesc.Count = 1;
        rd.Layout           = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        rd.Flags            = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        std::uint64_t allocation_bytes = 0u;
        const HRESULT create_hr = frame_pass_heap_.create(
            rd, gpu::Use::ColorWrite, nullptr, dest.texture,
            allocation_bytes);
        if (SUCCEEDED(create_hr)) {
            // A placed render target starts with undefined contents and must
            // be cleared, discarded or copied before any other use. The code
            // below expects the shader-resource state.
            command_list_->DiscardResource(dest.texture.Get(), nullptr);
            BarriersD3D12 uses{command_list_.Get()};
            uses.texture(dest.texture.Get(), gpu::Use::ColorWrite, gpu::Use::PixelRead);
            uses.issue();
        }
        if (FAILED(create_hr)) {
            dump_device_removal(device_.Get());
            if (device_->GetDeviceRemovedReason() != S_OK) {
                std::ostringstream message;
                message << "[frame-pass] device removed while allocating a "
                        << w << 'x' << h << " copy destination";
                throw std::runtime_error(message.str());
            }
            // Out of memory: skip this copy (its texture keeps its previous
            // contents) rather than ending the game.
            frame_pass_targets_.erase(dest_key);
            static std::atomic<unsigned> reported{0u};
            if (reported.fetch_add(1u, std::memory_order_relaxed) < 8u) {
                std::cerr << "[frame-pass] dest texture allocation failed hr=0x"
                          << std::hex << static_cast<unsigned long>(create_hr)
                          << " addr=0x" << params.key << std::dec
                          << " size=" << w << 'x' << h << "; copy skipped\n";
            }
            return false;
        }
        dest.width  = w;
        dest.height = h;
    }
    // This descriptor shares its slot with display picture and other texture copies;
    // destination-local validity cannot prove its current contents.
    dest.rtv = allocate_conversion_rtv(dest.texture.Get());

    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(dest.texture.Get(), gpu::Use::PixelRead, gpu::Use::ColorWrite);
    uses.issue();

    const FramePassGeometry sampling =
        frame_pass_geometry(w, h, live_->map);

    record_conversion_blit(dest.texture.Get(), w, h, dest.rtv, layout, sampling.src_x, sampling.src_y, sampling.step_x,
                           sampling.step_y, source);

    uses.undo();

    // The key's picture is the latest copy: format-keyed destinations alternate at one address.
    return publish_frame_pass(params, dest.texture, textures);
}

bool RendererD3D12::draw_shown_frame_pass(const FramePassRequest& params, const DisplayTexture& shown, TextureStore& textures) {
    if (!shown.texture || output_scene_active_ || target_pass_active_ || wide_live_ || layer2d_live_ || live_->msaa.color_dirty) {
        return draw_frame_pass(params, textures);
    }
    const D3D12_RESOURCE_DESC picture = shown.texture->GetDesc();
    const auto fits = [&](ID3D12Resource* color) {
        if (color == nullptr || color == shown.texture.Get()) {
            return false;
        }
        const D3D12_RESOURCE_DESC desc = color->GetDesc();
        return desc.Width == picture.Width && desc.Height == picture.Height && desc.Format == picture.Format;
    };
    // An upscaler's frame is the scene's alone at the render size here: the picture is the output scene target's size.
    const bool output = !fits(live_->color.Get());
    if (output && (alt_scene_.msaa.samples > 1u || !fits(alt_scene_.color.Get()))) {
        return draw_frame_pass(params, textures);
    }
    if (output) {
        swap_scene_sets();
    }
    // The picture stays readable (its display use): the copy reads it where it is.
    const bool made = draw_frame_pass(params, textures, shown.texture.Get());
    if (output) {
        swap_scene_sets();
    }
    return made;
}

// A readback heap may stay mapped while the GPU writes it (D3D12 leaves the
// synchronization to the fences the callers already wait on). The reference
// taken here is never released; the resource's destruction ends the mapping.
const std::uint8_t* RendererD3D12::pin_readback_mapping(ID3D12Resource* readback) {
    if (readback == nullptr) return nullptr;
    void* mapped = nullptr;
    const D3D12_RANGE no_read{0, 0};
    if (FAILED(readback->Map(0, &no_read, &mapped))) return nullptr;
    return static_cast<const std::uint8_t*>(mapped);
}

void RendererD3D12::finish_pictures() {
    gpu_drains::end_play("d3d12");
    if (queue_ && fence_) {
        wait_for_gpu();
    }
    debug_log_backbuffer_readback();
    wait_picture_files();
}

void RendererD3D12::record_plain_blit(ID3D12Resource* source, D3D12_CPU_DESCRIPTOR_HANDLE target,
                                      const D3D12_VIEWPORT& viewport) {
    const DescriptorRing::Table table = srv_ring_.allocate(1);
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = source->GetDesc().Format;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Texture2D.MipLevels = 1;
    srv_ring_.write_view(table.cpu, source, view);
    const D3D12_RECT scissor{static_cast<LONG>(viewport.TopLeftX), static_cast<LONG>(viewport.TopLeftY),
                             static_cast<LONG>(viewport.TopLeftX + viewport.Width),
                             static_cast<LONG>(viewport.TopLeftY + viewport.Height)};
    command_list_->OMSetRenderTargets(1, &target, FALSE, nullptr);
    command_list_->SetGraphicsRootSignature(s_blit_root_sig.Get());
    command_list_->SetPipelineState(blit_pipeline_.Get());
    command_list_->SetGraphicsRootDescriptorTable(0, table.gpu);
    command_list_->RSSetViewports(1, &viewport);
    command_list_->RSSetScissorRects(1, &scissor);
    command_list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    command_list_->DrawInstanced(3, 1, 0, 0);
    invalidate_draw_bindings();
}

void RendererD3D12::set_debug_capture_paths(std::string backbuffer_ppm_path) {
    next_backbuffer_capture_path_ = std::move(backbuffer_ppm_path);
}

bool RendererD3D12::present(
    const DisplayTexture* frame, bool capture_backbuffer, bool black) {
    end_layer_2d();  // a frame that took no picture after its 2D layer
    const bool can_blit =
        frame != nullptr && frame->texture && blit_pipeline_ &&
        s_blit_root_sig;
    ++presented_frames_;
    if (!can_blit) {
        throw std::runtime_error(
            "present requested without a valid display picture blit source");
    }
    const DisplayTexture* source = frame;
    debug_log_backbuffer_readback();
    if (capture_backbuffer) {
        // Each capture has its own readback (P-323): one still in flight neither waits nor drops this one.
        capture_backbuffer = debug_copy_selected_display_to_readback(*source);
    }

    const auto ultrawide =
        galaxy::drawn_display_aspect();
    const UINT buf_idx = swap_chain_->GetCurrentBackBufferIndex();
    const UINT rtv_stride = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE back_rtv = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    back_rtv.ptr += static_cast<SIZE_T>(buf_idx) * rtv_stride;

    // The back buffer is drawn, then presented.
    BarriersD3D12 back{command_list_.Get()};
    back.texture(backbuffers_[buf_idx].Get(), gpu::Use::Present, gpu::Use::ColorWrite);
    back.issue();

    command_list_->OMSetRenderTargets(1, &back_rtv, FALSE, nullptr);
    bound_rt_aux_ = 0u;
    const auto content_aspect=galaxy::presentation_content_aspect(
        ultrawide ? ultrawide->content_aspect : galaxy::kDesignContentAspect,source->prerecorded_movie);
    galaxy::ContentViewport content_viewport = galaxy::fit_content_viewport(
        static_cast<int>(host_window::backbuffer_width),static_cast<int>(host_window::backbuffer_height),
        content_aspect);
    if (content_viewport.width <= 0 || content_viewport.height <= 0) {
        // fit_content_viewport rejects degenerate extents (the swap chain can be
        // 1x1 mid-resize); the picture then fills the backbuffer.
        content_viewport = galaxy::ContentViewport{
            0, 0, static_cast<int>(host_window::backbuffer_width),
            static_cast<int>(host_window::backbuffer_height)};
    }
    (void)galaxy::g_presentation_content.publish(
        static_cast<int>(host_window::backbuffer_width),static_cast<int>(host_window::backbuffer_height),
        content_viewport);
    if (frame_generation_running()) {
        fsr_rect_[0] = static_cast<unsigned>(content_viewport.left);
        fsr_rect_[1] = static_cast<unsigned>(content_viewport.top);
        fsr_rect_[2] = static_cast<unsigned>(content_viewport.width);
        fsr_rect_[3] = static_cast<unsigned>(content_viewport.height);
        streamline::tag_backbuffer_region(command_list_.Get(), static_cast<unsigned>(content_viewport.left),
                                          static_cast<unsigned>(content_viewport.top),
                                          static_cast<unsigned>(content_viewport.width),
                                          static_cast<unsigned>(content_viewport.height));
    }
    const bool content_has_borders =
        content_viewport.left != 0 || content_viewport.top != 0 ||
        content_viewport.width != static_cast<int>(host_window::backbuffer_width) ||
        content_viewport.height != static_cast<int>(host_window::backbuffer_height);

    if (black || content_has_borders) {
        constexpr float kBlack[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        command_list_->ClearRenderTargetView(back_rtv, kBlack, 0, nullptr);
    }

    const D3D12_VIEWPORT vp{
        static_cast<float>(content_viewport.left),
        static_cast<float>(content_viewport.top),
        static_cast<float>(content_viewport.width),
        static_cast<float>(content_viewport.height),
        0.0f,
        1.0f};
    const D3D12_RECT sci{
        static_cast<LONG>(content_viewport.left),
        static_cast<LONG>(content_viewport.top),
        static_cast<LONG>(content_viewport.left + content_viewport.width),
        static_cast<LONG>(content_viewport.top + content_viewport.height)};

    // Both shader-visible heaps stay bound: the blit uses static samplers, but
    // the overlays and game recording expect the sampler heap.
    const GpuPassScope present_pass{*this, GpuPass::Present};
    srv_ring_.bind(command_list_.Get());
    if (black) {
        // The frame shows black : the display picture is not scanned out.
    } else if (post_process_.ready()) {
        // The picture: an display picture copy's whole texture, or the top rows of a handed-over scene target.
        PostOutput shown = hdr_active_ ? hdr_output_ : PostOutput{};
        shown.ten_bit = ten_bit_active_;
        post_process_.record(command_list_.Get(), srv_ring_, source->texture.Get(), source->width, source->height, back_rtv, vp,
                             frame_index_, kFramesInFlight, shown);
        // The overlay reads a copy: publish when what it shows changes.
        const PostProcessStatus& post = post_process_.status();
        static PostProcessStatus published{};
        if (post.last_run != published.last_run || post.last_wanted != published.last_wanted ||
            post.last_supersampled != published.last_supersampled || post.live_aa != published.live_aa ||
            post.live_quality != published.live_quality || published.frames == 0u ||
            post.aa_skipped_frames != published.aa_skipped_frames) {
            published = post;
            set_post_process_status(post);
        }
    } else {
        // One-slot SRV in the frame's ring for the display picture texture.
        const DescriptorRing::Table tbl = srv_ring_.allocate(1);
        D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format                    = source->texture->GetDesc().Format;
        sd.ViewDimension             = D3D12_SRV_DIMENSION_TEXTURE2D;
        sd.Shader4ComponentMapping   = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2D.MipLevels       = 1;
        srv_ring_.write_view(tbl.cpu, source->texture.Get(), sd);
        command_list_->SetGraphicsRootSignature(s_blit_root_sig.Get());
        command_list_->SetPipelineState(blit_pipeline_.Get());
        srv_ring_.bind(command_list_.Get());
        command_list_->SetGraphicsRootDescriptorTable(0, tbl.gpu);
        command_list_->RSSetViewports(1, &vp);
        command_list_->RSSetScissorRects(1, &sci);
        command_list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        command_list_->DrawInstanced(3, 1, 0, 0);
    }
    invalidate_draw_bindings();
    if (!black) {
        present_fg_hudless(*frame, vp, sci);
    }

    host_window::native_settings_present();

    // A capture is the 8-bit SDR picture whatever the swap chain is: neither the HDR10 buffer nor a 10-bit one is a picture
    // the gates compare.
    ID3D12Resource* capture_from = nullptr;
    if (capture_backbuffer) {
        capture_from = hdr_active_ || ten_bit_active_ ? hdr_capture_picture(*source, vp) : backbuffers_[buf_idx].Get();
        if (capture_from == nullptr) {
            std::cerr << "[backbuffer-dump] skipped=no-sdr-picture-for-hdr\n";
            capture_backbuffer = false;
        }
    }
    if (capture_backbuffer) {
        const UINT w = host_window::backbuffer_width;
        const UINT h = host_window::backbuffer_height;
        const UINT row_pitch =
            (w * 4u + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u) &
            ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u);
        CaptureReadback readback = capture_readback(static_cast<UINT64>(row_pitch) * h, L"backbuffer capture");

        BarriersD3D12 capture{command_list_.Get()};
        capture.texture(capture_from, gpu::Use::ColorWrite, gpu::Use::CopySource);
        capture.issue();

        D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
        src.pResource = capture_from;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.pResource = readback.buffer.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Footprint.Format = kBackbufferFormat;
        dst.PlacedFootprint.Footprint.Width = w;
        dst.PlacedFootprint.Footprint.Height = h;
        dst.PlacedFootprint.Footprint.Depth = 1;
        dst.PlacedFootprint.Footprint.RowPitch = row_pitch;
        command_list_->CopyTextureRegion(
            &dst, 0, 0, 0, &src, nullptr);

        capture.undo();
        // A resize after this copy is recorded leaves its own footprint with it.
        captures_.recorded({std::move(readback), 0u, next_backbuffer_capture_path_, w, h, row_pitch, Captures::Form::Rgba8});
        generated_capture_path_ = next_backbuffer_capture_path_ + ".generated.ppm";
    }

    // The player's screenshot (F2), after everything the window is given: it draws into a target of its own.
    if (!black && screenshot::take(frame->picture_number, frame->for_screenshot)) {
        record_screenshot(*source, content_viewport.width, content_viewport.height);
    }

    back.undo();
    return capture_backbuffer;
}

// The picture at the size the game renders it (screenshot::picture_size), in SDR colours whatever the swap chain is: the
// window's own last write (post chain or blit) run into an 8-bit target of that size, without the window's black bars.
void RendererD3D12::record_screenshot(const DisplayTexture& source, int view_width, int view_height) {
    const screenshot::Size size = screenshot::picture_size(
        {source.width, source.height}, {static_cast<std::uint32_t>(view_width), static_cast<std::uint32_t>(view_height)});
    if (!screenshot_rtv_heap_) {
        D3D12_DESCRIPTOR_HEAP_DESC dhd{};
        dhd.NumDescriptors = 1;
        dhd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        if (FAILED(device_->CreateDescriptorHeap(&dhd, IID_PPV_ARGS(&screenshot_rtv_heap_)))) {
            screenshot::abandon();
            return;
        }
    }
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = size.width;
    desc.Height = size.height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = kBackbufferFormat;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE black{};
    black.Format = kBackbufferFormat;
    black.Color[3] = 1.0f;
    Microsoft::WRL::ComPtr<ID3D12Resource> target;
    if (size.width == 0u || size.height == 0u || size.width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
        size.height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
        FAILED(create_texture(device_.Get(), &heap, D3D12_HEAP_FLAG_NONE, &desc, gpu::Use::ColorWrite, &black,
                              IID_PPV_ARGS(&target)))) {
        screenshot::abandon();
        return;
    }
    (void)target->SetName(L"screenshot");
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = screenshot_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    device_->CreateRenderTargetView(target.Get(), nullptr, rtv);
    command_list_->ClearRenderTargetView(rtv, black.Color, 0, nullptr);
    command_list_->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    const D3D12_VIEWPORT whole{0.0f, 0.0f, static_cast<float>(size.width), static_cast<float>(size.height), 0.0f, 1.0f};
    srv_ring_.bind(command_list_.Get());
    if (post_process_.ready()) {
        post_process_.record(command_list_.Get(), srv_ring_, source.texture.Get(), source.width, source.height, rtv, whole,
                             frame_index_, kFramesInFlight, capture_output(hdr_output_));
    } else {
        const DescriptorRing::Table table = srv_ring_.allocate(1);
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = source.texture->GetDesc().Format;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2D.MipLevels = 1;
        srv_ring_.write_view(table.cpu, source.texture.Get(), view);
        const D3D12_RECT scissor{0, 0, static_cast<LONG>(size.width), static_cast<LONG>(size.height)};
        command_list_->SetGraphicsRootSignature(s_blit_root_sig.Get());
        command_list_->SetPipelineState(blit_pipeline_.Get());
        command_list_->SetGraphicsRootDescriptorTable(0, table.gpu);
        command_list_->RSSetViewports(1, &whole);
        command_list_->RSSetScissorRects(1, &scissor);
        command_list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        command_list_->DrawInstanced(3, 1, 0, 0);
    }
    invalidate_draw_bindings();

    const UINT pitch = (size.width * 4u + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u) & ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u);
    CaptureReadback readback = capture_readback(static_cast<UINT64>(pitch) * size.height, L"screenshot readback");
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(target.Get(), gpu::Use::ColorWrite, gpu::Use::CopySource);
    uses.issue();
    D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
    src.pResource = target.Get();
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.pResource = readback.buffer.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Footprint.Format = kBackbufferFormat;
    dst.PlacedFootprint.Footprint.Width = size.width;
    dst.PlacedFootprint.Footprint.Height = size.height;
    dst.PlacedFootprint.Footprint.Depth = 1;
    dst.PlacedFootprint.Footprint.RowPitch = pitch;
    command_list_->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    Captures::Capture capture{std::move(readback), 0u, {}, size.width, size.height, pitch, Captures::Form::Rgba8};
    capture.screenshot = true;
    captures_.recorded(std::move(capture));
    retire_resource(std::move(target));
}

RendererD3D12::CaptureReadback RendererD3D12::capture_readback(UINT64 bytes, const wchar_t* name) {
    CaptureReadback readback =
        captures_.spare([bytes](const CaptureReadback& kept) { return kept.buffer->GetDesc().Width >= bytes; });
    if (readback.buffer) {
        return readback;
    }
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = bytes;
    buffer.Height = 1;
    buffer.DepthOrArraySize = 1;
    buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    d3d_check(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                               IID_PPV_ARGS(&readback.buffer)),
              "Create capture readback");
    (void)readback.buffer->SetName(name);
    return readback;
}

// Captures the presented display picture itself, in the same command list (and fence) as the
// final blit. The source is held until the copy completes; nothing waits here.
bool RendererD3D12::debug_copy_selected_display_to_readback(const DisplayTexture& source) {
    if (next_backbuffer_capture_path_.empty()) {
        return false;
    }
    const auto desc = source.texture->GetDesc();
    // RGBA8, the 10-bit scene format or the float scene's RGBA16F (HDR output).
    const bool wide = desc.Format == kSceneHdrColorFormat;
    if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
        (desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM && desc.Format != DXGI_FORMAT_R10G10B10A2_UNORM && !wide) ||
        desc.Width != source.width || desc.Height < source.height ||
        source.width == 0u || source.height == 0u) {
        throw std::runtime_error("selected display picture capture has inconsistent extent/format");
    }
    const UINT pitch = (source.width * (wide ? 8u : 4u) + 255u) & ~255u;
    CaptureReadback readback = capture_readback(static_cast<UINT64>(pitch) * source.height, L"display picture capture");
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(source.texture.Get(), gpu::Use::PixelRead, gpu::Use::CopySource);
    uses.issue();
    D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
    src.pResource = source.texture.Get();
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.pResource = readback.buffer.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Footprint.Format = desc.Format;
    dst.PlacedFootprint.Footprint.Width = source.width;
    dst.PlacedFootprint.Footprint.Height = source.height;
    dst.PlacedFootprint.Footprint.Depth = 1;
    dst.PlacedFootprint.Footprint.RowPitch = pitch;
    // The picture's rows (a handed-over scene target is taller).
    const D3D12_BOX picture{0u, 0u, 0u, source.width, source.height, 1u};
    command_list_->CopyTextureRegion(&dst, 0, 0, 0, &src, &picture);
    uses.undo();
    readback.held = source.texture;
    say_capture_sizes(live_->map.width, live_->map.height, source.width, source.height, host_window::backbuffer_width,
                      host_window::backbuffer_height);
    captures_.recorded({std::move(readback), 0u, next_backbuffer_capture_path_ + ".display.ppm", source.width, source.height,
                        pitch, wide ? Captures::Form::Half : desc.Format == DXGI_FORMAT_R10G10B10A2_UNORM
                                                                 ? Captures::Form::TenBit
                                                                 : Captures::Form::Rgba8});
    return true;
}

void RendererD3D12::debug_log_backbuffer_readback() {
    captures_.finished(completed_fence_value(), [](Captures::Capture& capture) {
        capture.readback.held.Reset();
        const unsigned width = capture.width;
        const unsigned height = capture.height;
        const D3D12_RANGE range{0, static_cast<SIZE_T>(capture.pitch) * height};
        void* mapped = nullptr;
        d3d_check(capture.readback.buffer->Map(0, &range, &mapped), "Map capture readback");
        const D3D12_RANGE no_write{0, 0};
        const ScopeExit unmap([&]() noexcept { capture.readback.buffer->Unmap(0, &no_write); });
        if (capture.screenshot) {
            screenshot::deliver(width, height, static_cast<const std::uint8_t*>(mapped), capture.pitch);
            return;
        }
        write_capture_rows(std::move(capture.path), static_cast<const std::uint8_t*>(mapped), width, height,
                           capture.pitch, capture.form);
    });
}

}  // namespace galaxy::render
