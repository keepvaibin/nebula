// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// d3d11::Context (d3d11/d3d11_context.h): the device, the frame fence, textures, upload memory and its address space; and
// the gpu:: functions gpu_types.h declares for every back end.
#include "galaxy/render/dxgi_blocks.h"
#include "galaxy/render/gpu_wait.h"
#include "galaxy/render/d3d11/d3d11_context.h"

#include "galaxy/benchmark.h"
#include "galaxy/launch_args.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/renderer_common.h"
#include "galaxy/render/renderer_choice.h"

#include <algorithm>
#include <cstdio>
#include <chrono>
#include <thread>
#include <cstring>
#include <iostream>

namespace galaxy::render::d3d11 {

namespace {

std::string narrow(const wchar_t* text) {
    if (text == nullptr || *text == L'\0') {
        return {};
    }
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    std::string out(bytes > 0 ? static_cast<std::size_t>(bytes - 1) : 0u, '\0');
    if (bytes > 1) {
        WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), bytes, nullptr, nullptr);
    }
    return out;
}

const char* level_name(D3D_FEATURE_LEVEL level) {
    switch (level) {
    case D3D_FEATURE_LEVEL_12_1: return "12_1";
    case D3D_FEATURE_LEVEL_12_0: return "12_0";
    case D3D_FEATURE_LEVEL_11_1: return "11_1";
    case D3D_FEATURE_LEVEL_11_0: return "11_0";
    case D3D_FEATURE_LEVEL_10_1: return "10_1";
    case D3D_FEATURE_LEVEL_10_0: return "10_0";
    default: return "9_x";
    }
}

void set_name(ID3D11DeviceChild* object, const char* name) {
    if (object != nullptr && name != nullptr) {
        object->SetPrivateData(WKPDID_D3DDebugObjectName, static_cast<UINT>(std::strlen(name)), name);
    }
}

// The system's page: the unit of the upload reservation and of its write watch.
constexpr std::uint64_t kUploadPage = 4096u;

std::uint64_t round_up(std::uint64_t value, std::uint64_t step) {
    return (value + step - 1u) / step * step;
}

// The Windows build number (RtlGetVersion: GetVersionEx answers as the program's manifest allows), 0 if not known.
unsigned long windows_build() noexcept {
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto get = ntdll != nullptr ? reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion")))
                                      : nullptr;
    OSVERSIONINFOW version{};
    version.dwOSVersionInfoSize = sizeof(version);
    return get != nullptr && get(&version) == 0 ? version.dwBuildNumber : 0u;
}

// The DXGI factory: CreateDXGIFactory2 (DXGI 1.3, Windows 8.1) where dxgi.dll has it, with the debug layer's when asked,
// else CreateDXGIFactory1 (Windows 7). Looked up, so the program loads on a system without it.
HRESULT make_factory(bool debug_layer, ComPtr<IDXGIFactory1>& out) {
    using CreateFactory2 = HRESULT(WINAPI*)(UINT, REFIID, void**);
    const HMODULE dxgi = GetModuleHandleW(L"dxgi.dll");  // loaded with the program (CreateDXGIFactory1 is imported)
    const auto create2 = dxgi != nullptr ? reinterpret_cast<CreateFactory2>(reinterpret_cast<void*>(
                                               GetProcAddress(dxgi, "CreateDXGIFactory2")))
                                         : nullptr;
    if (create2 != nullptr) {
        if (debug_layer && SUCCEEDED(create2(DXGI_CREATE_FACTORY_DEBUG, IID_PPV_ARGS(&out)))) {
            return S_OK;
        }
        if (SUCCEEDED(create2(0u, IID_PPV_ARGS(&out)))) {
            return S_OK;
        }
    }
    return CreateDXGIFactory1(IID_PPV_ARGS(&out));
}

// The plain path's pool size of `bytes`: buffers of 256 << k bytes; kPlainSizes past 64 KB.
std::size_t plain_size(std::size_t bytes) noexcept {
    std::size_t k = 0u;
    while (k < 9u && (std::size_t{256} << k) < bytes) {
        ++k;
    }
    return k;
}

std::uint32_t read_word(const std::uint8_t* at) noexcept {
    std::uint32_t value = 0u;
    std::memcpy(&value, at, sizeof(value));
    return value;
}

}  // namespace

std::array<std::uint16_t, 4> dxbc_constant_counts(const void* bytes, std::size_t size) noexcept {
    constexpr std::uint16_t kMost = D3D11_REQ_CONSTANT_BUFFER_ELEMENT_COUNT;
    std::array<std::uint16_t, 4> counts{};
    const auto* const data = static_cast<const std::uint8_t*>(bytes);
    if (data == nullptr || size < 32u || std::memcmp(data, "DXBC", 4u) != 0) {
        return {kMost, kMost, kMost, kMost};  // not a program this reads: every buffer shown whole
    }
    const std::uint32_t chunks = read_word(data + 28u);
    bool program = false;
    for (std::uint32_t c = 0u; c < chunks && 32u + 4u * (c + 1u) <= size; ++c) {
        const std::uint32_t chunk = read_word(data + 32u + 4u * c);
        if (chunk > size || size - chunk < 8u) {
            continue;
        }
        const std::uint32_t fourcc = read_word(data + chunk);
        if (fourcc != 0x58454853u /* SHEX */ && fourcc != 0x52444853u /* SHDR */) {
            continue;
        }
        const std::uint32_t chunk_bytes = read_word(data + chunk + 4u);
        if (chunk_bytes > size - chunk - 8u || chunk_bytes < 8u) {
            break;
        }
        const std::uint8_t* const tokens = data + chunk + 8u;
        const std::uint32_t length = std::min(read_word(tokens + 4u), chunk_bytes / 4u);  // in tokens
        program = true;
        // The declarations and instructions after the version and length tokens: an instruction's length is in its
        // opcode token (bits 24-30), custom data's in the token after it.
        for (std::uint32_t i = 2u; i < length;) {
            const std::uint32_t token = read_word(tokens + 4u * i);
            const std::uint32_t opcode = token & 0x7FFu;
            std::uint32_t words = (token >> 24u) & 0x7Fu;
            if (opcode == 35u /* D3D10_SB_OPCODE_CUSTOMDATA */) {
                words = i + 1u < length ? read_word(tokens + 4u * (i + 1u)) : 0u;
            }
            if (words == 0u || words > length - i) {
                break;
            }
            if (opcode == 89u /* D3D10_SB_OPCODE_DCL_CONSTANT_BUFFER */ && words >= 4u) {
                const std::uint32_t operand = read_word(tokens + 4u * (i + 1u));
                const std::uint32_t at = i + 2u + (operand >> 31u);  // past an extended operand token
                const std::uint32_t dimension = (operand >> 20u) & 3u;
                if (dimension == 2u && at + 1u < i + words) {
                    const std::uint32_t slot = read_word(tokens + 4u * at);
                    const std::uint32_t count = std::min<std::uint32_t>(read_word(tokens + 4u * (at + 1u)), kMost);
                    if (slot < counts.size()) {
                        counts[slot] = std::max(counts[slot], static_cast<std::uint16_t>(count));
                    }
                } else {
                    counts = {kMost, kMost, kMost, kMost};  // shader model 5.1 ranges: every buffer shown whole
                }
            }
            i += words;
        }
        break;
    }
    if (!program) {
        return {kMost, kMost, kMost, kMost};
    }
    return counts;
}

Context& Context::get() noexcept {
    static Context context;
    return context;
}

bool Context::initialize(const std::string& chosen_gpu, bool debug_layer) {
    if (device_ != nullptr) {
        return true;
    }
    failure_.clear();
    if (FAILED(make_factory(debug_layer, factory_))) {
        failure_ = "No DXGI factory";
        return false;
    }
    // Adapters in the system's order for performance where DXGI 1.6 gives it, else its plain order; software ones never.
    std::vector<ComPtr<IDXGIAdapter1>> adapters;
    ComPtr<IDXGIFactory6> factory6;
    if (SUCCEEDED(factory_.As(&factory6))) {
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; factory6->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                             IID_PPV_ARGS(&adapter)) != DXGI_ERROR_NOT_FOUND;
             ++i) {
            adapters.push_back(adapter);
            adapter.Reset();
        }
    } else {
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; factory_->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            adapters.push_back(adapter);
            adapter.Reset();
        }
    }
    {
        // Every hardware adapter, in that order, for the System page's GRAPHICS CARD choice.
        std::vector<GpuChoice> choices;
        for (const ComPtr<IDXGIAdapter1>& adapter : adapters) {
            DXGI_ADAPTER_DESC1 d{};
            if (SUCCEEDED(adapter->GetDesc1(&d)) && (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0u) {
                choices.push_back(GpuChoice{gpu_identity(d.VendorId, d.DeviceId, d.SubSysId), narrow(d.Description)});
            }
        }
        record_gpu_choices(std::move(choices));
    }
    // The chosen adapter first, when the settings name one (config.ini gpu=, as gpu_identity writes it: Direct3D 12's
    // and Vulkan's rule).
    if (!chosen_gpu.empty()) {
        const auto chosen = [&](const ComPtr<IDXGIAdapter1>& a) {
            DXGI_ADAPTER_DESC1 d{};
            return SUCCEEDED(a->GetDesc1(&d)) && gpu_identity(d.VendorId, d.DeviceId, d.SubSysId) == chosen_gpu;
        };
        const bool present = std::any_of(adapters.begin(), adapters.end(), chosen);
        std::stable_partition(adapters.begin(), adapters.end(), chosen);
        std::cout << "[gpu] chosen " << chosen_gpu << (present ? " first" : " not present; choosing automatically") << '\n';
    }
    // What tells a system apart in a report (P-367): its Windows build and the DXGI factories that answer. With
    // IDXGIFactory4 (DXGI 1.4, Windows 10) the swap chain is a flip-model IDXGISwapChain3; without it (Windows 7 and 8, or
    // --diagnostics no-dxgi14 or d3d11-0) a bit-block-transfer one (renderer_d3d11.cpp create_swap_chain).
    // --diagnostics d3d11-0 takes the system for a Direct3D 11.0 one besides: no ID3D11Device1, no constant buffer
    // offsets, no ID3D11Fence (the plain path, d3d11_context.h).
    const bool plain = ::galaxy::diagnosing(::galaxy::kDiagnoseD3D11Level0);
    ComPtr<IDXGIFactory4> factory4;
    ComPtr<IDXGIFactory5> factory5;
    factory2_.Reset();
    const bool dxgi12 = SUCCEEDED(factory_.As(&factory2_));
    if (!dxgi12) {
        factory2_.Reset();
    }
    const bool dxgi14 = SUCCEEDED(factory_.As(&factory4)) && !::galaxy::diagnosing(::galaxy::kDiagnoseNoDxgi14) && !plain;
    const bool dxgi15 = dxgi14 && SUCCEEDED(factory_.As(&factory5));
    std::cout << "[gpu] d3d11 windows-build=" << windows_build() << " factories: IDXGIFactory2=" << (dxgi12 ? 1 : 0)
              << " IDXGIFactory4=" << (dxgi14 ? 1 : 0) << " IDXGIFactory5=" << (dxgi15 ? 1 : 0) << '\n';
    std::string refused;
    for (const ComPtr<IDXGIAdapter1>& adapter : adapters) {
        DXGI_ADAPTER_DESC1 desc{};
        // A software adapter is taken only by the start check (launch_args.h start_check), after every hardware one, or by
        // --software-device, which takes no other (renderer_choice.h adapter_allowed).
        if (FAILED(adapter->GetDesc1(&desc)) ||
            !adapter_allowed((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0u, ::galaxy::launch_args().software_device,
                             ::galaxy::launch_args().start_check != 0u)) {
            continue;
        }
        const std::string name = narrow(desc.Description);
        static constexpr D3D_FEATURE_LEVEL kLevels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                                        D3D_FEATURE_LEVEL_10_0};
        UINT flags = debug_layer ? D3D11_CREATE_DEVICE_DEBUG : 0u;
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        D3D_FEATURE_LEVEL level{};
        // A Direct3D 11.0 runtime (Windows 7 without its platform update) refuses a list that names 11_1
        // (E_INVALIDARG): the list from 11_0 then.
        const auto create = [&](UINT with) {
            HRESULT made = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, with, kLevels,
                                             static_cast<UINT>(std::size(kLevels)), D3D11_SDK_VERSION, &device, &level, &context);
            if (made == E_INVALIDARG) {
                made = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, with, kLevels + 1,
                                         static_cast<UINT>(std::size(kLevels) - 1u), D3D11_SDK_VERSION, &device, &level, &context);
            }
            return made;
        };
        HRESULT hr = create(flags);
        if (FAILED(hr) && debug_layer) {
            // The debug layer is not installed (Graphics Tools): the device without it.
            flags &= ~static_cast<UINT>(D3D11_CREATE_DEVICE_DEBUG);
            hr = create(flags);
        }
        std::cout << "[gpu] " << name << ": driver " << dxgi_driver_version(adapter.Get()) << ", D3D11CreateDevice hr=0x"
                  << std::hex << static_cast<unsigned long>(hr) << std::dec << '\n';
        if (FAILED(hr)) {
            continue;
        }
        // What the renderer needs (d3d11_refusal: feature level 11_0); the renderer check judges every card by the same
        // rule. The 11.1 interfaces with constant buffers bound at an offset and written in part take the constant ring,
        // else the plain path (d3d11_context.h).
        D3D11Facts facts;
        facts.dxgi14 = dxgi14;
        facts.device = true;
        facts.feature_level = static_cast<unsigned>(level);
        ComPtr<ID3D11Device1> device1;
        ComPtr<ID3D11DeviceContext1> context1;
        facts.device1 = !plain && SUCCEEDED(device.As(&device1)) && SUCCEEDED(context.As(&context1));
        if (!facts.device1) {
            device1.Reset();
            context1.Reset();
        }
        D3D11_FEATURE_DATA_D3D11_OPTIONS options{};
        facts.constant_buffer_offsets =
            facts.device1 && SUCCEEDED(device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &options, sizeof(options))) &&
            options.ConstantBufferOffsetting && options.ConstantBufferPartialUpdate;
        if (const RendererRefusal refusal = d3d11_refusal(facts); refusal != RendererRefusal::kNone) {
            refused = name + ": " + (refusal == RendererRefusal::kFeatureLevel
                                         ? "feature level " + std::string(level_name(level)) + ", 11_0 needed"
                                         : std::string(refusal_reason(refusal)));
            std::cout << "[gpu] passed over " << refused << '\n';
            continue;
        }
        adapter_ = adapter;
        device_ = device;
        immediate_ = context;
        device1_ = device1;
        immediate1_ = context1;
        constant_offsets_ = facts.constant_buffer_offsets;
        flip_model_ = dxgi14;
        device_name_ = name;
        caps_ = DeviceCaps{};
        caps_.level = level;
        caps_.vendor = desc.VendorId;
        caps_.dedicated_bytes = desc.DedicatedVideoMemory;
        caps_.unified_memory = unified_memory(desc.DedicatedVideoMemory);
        caps_.no_overwrite_constants = constant_offsets_ && options.MapNoOverwriteOnDynamicConstantBuffer != FALSE;
        // The debug layer's messages, read back each frame (report_messages): Direct3D 11 has no callback.
        if ((flags & D3D11_CREATE_DEVICE_DEBUG) != 0u && SUCCEEDED(device.As(&info_queue_))) {
            info_queue_->SetMessageCountLimit(4096u);
        }
        std::cout << "[gpu] d3d11 debug-layer=" << (info_queue_ != nullptr ? 1 : 0) << '\n';
        break;
    }
    if (device_ == nullptr && ::galaxy::launch_args().software_device) {
        // Said at the start, and no other renderer is tried in its place.
        const std::string missing = software_device_missing_line(RendererKind::kD3D11);
        std::cout << missing << '\n';
        failure_ = missing.substr(std::string("[gpu] ").size());
        factory_.Reset();
        return false;
    }
    if (device_ == nullptr) {
        note_no_device();
        failure_ = refused.empty() ? "No hardware Direct3D 11 adapter supports feature level 11_0"
                                   : "No hardware Direct3D 11 adapter can run the renderer (" + refused + ")";
        factory_.Reset();
        return false;
    }
    BOOL tearing = FALSE;
    caps_.tearing = dxgi15 &&
                    SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing))) &&
                    tearing != FALSE;
    // The most samples every scene format takes.
    caps_.max_samples = 1u;
    for (const unsigned samples : {2u, 4u, 8u}) {
        bool all = true;
        for (const DXGI_FORMAT format : {DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT,
                                         DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_D32_FLOAT_S8X24_UINT}) {
            UINT quality = 0u;
            all = all && SUCCEEDED(device_->CheckMultisampleQualityLevels(format, samples, &quality)) && quality > 0u;
        }
        if (all) {
            caps_.max_samples = samples;
        }
    }
    // The frame fence: ID3D11Fence where the runtime and driver have it (Direct3D 11.4), else event queries (as on a
    // Direct3D 11.0 runtime, and under d3d11-0).
    ComPtr<ID3D11Device5> device5;
    if (device1_ != nullptr && SUCCEEDED(device_.As(&device5)) &&
        SUCCEEDED(device5->CreateFence(0u, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)))) {
        fence_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (fence_event_ == nullptr) {
            std::fprintf(stderr, "[d3d11] the fence's event could not be made (error %lu): event queries instead\n",
                         static_cast<unsigned long>(GetLastError()));
            fence_.Reset();
        }
    }
    if (fence_ == nullptr) {
        fence_queries_.resize(kFenceQueries);
        D3D11_QUERY_DESC query{D3D11_QUERY_EVENT, 0u};
        for (ComPtr<ID3D11Query>& q : fence_queries_) {
            if (FAILED(device_->CreateQuery(&query, &q))) {
                failure_ = "No event queries";
                shutdown();
                return false;
            }
        }
    }
    submitted_ = completed_ = 0u;
    // The constant ring (d3d11_context.h): written in place where the device maps it NO_OVERWRITE. The plain path has
    // none (a constant buffer past 64 KB is Direct3D 11.1's).
    ring_mapped_writes_ = caps_.no_overwrite_constants;
    if (constant_offsets_ && !make_constant_ring(kConstantRingBytes)) {
        failure_ = "No constant buffer for the draws' constants";
        shutdown();
        return false;
    }
    std::cout << "[gpu] Direct3D 11 on " << device_name_ << ", feature level " << level_name(caps_.level)
              << (fence_ != nullptr ? ", fence" : ", event queries") << (caps_.tearing ? ", tearing" : "")
              << (constant_offsets_ ? ", constant ring" : ", plain constant buffers")
              << (flip_model_ ? ", flip model" : ", bit-block-transfer swap chain") << '\n';
    return true;
}

void Context::shutdown() noexcept {
    if (immediate_ != nullptr) {
        immediate_->ClearState();
        immediate_->Flush();
    }
    report_messages();
    ring_.Reset();
    ring_bytes_ = 0u;
    ring_written_ = ring_done_ = 0u;
    ring_marks_.clear();
    ring_copy_ = {};
    plain_pool_ = {};
    plain_next_ = {};
    plain_made_ = 0u;
    plain_open_ = nullptr;
    info_queue_.Reset();
    fence_queries_.clear();
    fence_.Reset();
    if (fence_event_ != nullptr) {
        CloseHandle(fence_event_);
        fence_event_ = nullptr;
    }
    immediate1_.Reset();
    device1_.Reset();
    immediate_.Reset();
    device_.Reset();
    adapter_.Reset();
    factory2_.Reset();
    factory_.Reset();
    constant_offsets_ = flip_model_ = false;
    submitted_ = completed_ = 0u;
}

unsigned Context::report_messages() noexcept {
    if (info_queue_ == nullptr) {
        return 0u;
    }
    // The tags the smoke scripts count (as [D3D12-LIVE-ERR] / [D3D12-LIVE-WARN] on Direct3D 12).
    const UINT64 count = info_queue_->GetNumStoredMessages();
    std::vector<std::byte> storage;
    for (UINT64 i = 0u; i < count; ++i) {
        SIZE_T bytes = 0u;
        if (FAILED(info_queue_->GetMessage(i, nullptr, &bytes)) || bytes == 0u) {
            continue;
        }
        storage.resize(bytes);
        auto* message = reinterpret_cast<D3D11_MESSAGE*>(storage.data());
        if (FAILED(info_queue_->GetMessage(i, message, &bytes))) {
            continue;
        }
        const bool error = message->Severity == D3D11_MESSAGE_SEVERITY_CORRUPTION ||
                           message->Severity == D3D11_MESSAGE_SEVERITY_ERROR;
        if (error || message->Severity == D3D11_MESSAGE_SEVERITY_WARNING) {
            std::fprintf(stderr, "[%s] id=%d %.*s\n", error ? "D3D11-LIVE-ERR" : "D3D11-LIVE-WARN",
                         static_cast<int>(message->ID), static_cast<int>(message->DescriptionByteLength),
                         message->pDescription);
        }
    }
    info_queue_->ClearStoredMessages();
    return static_cast<unsigned>(count);
}

std::uint64_t Context::signal() {
    const std::uint64_t value = ++submitted_;
    // The fence's signal hands the frame over: the runtime holds the thread there until its own thread has taken the commands
    // (0.09 ms of a 0.8 ms frame on an RTX 5090); the flush after it finds nothing left.
    const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::Submit);
    if (fence_ != nullptr) {
        ComPtr<ID3D11DeviceContext4> context4;
        if (SUCCEEDED(immediate_.As(&context4))) {
            context4->Signal(fence_.Get(), value);
        }
    } else if (!fence_queries_.empty()) {
        // A query's slot is used again only after its value was passed (wait keeps fewer in flight than slots).
        if (value > fence_queries_.size()) {
            wait(value - fence_queries_.size());
        }
        immediate_->End(fence_queries_[value % fence_queries_.size()].Get());
    }
    immediate_->Flush();
    return value;
}

std::uint64_t Context::completed_value() noexcept {
    if (fence_ != nullptr) {
        completed_ = std::max(completed_, fence_->GetCompletedValue());
        return completed_;
    }
    while (completed_ < submitted_) {
        BOOL done = FALSE;
        if (immediate_->GetData(fence_queries_[(completed_ + 1u) % fence_queries_.size()].Get(), &done, sizeof(done),
                                D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
            done == FALSE) {
            break;
        }
        ++completed_;
    }
    return completed_;
}

bool Context::wait(std::uint64_t value) {
    if (value > submitted_) {
        value = submitted_;
    }
    if (completed_value() >= value) {
        return true;
    }
    if (fence_ != nullptr) {
        if (FAILED(fence_->SetEventOnCompletion(value, fence_event_))) {
            return false;
        }
        // In slices: a removed device never signals, so each expiry asks whether it is still there.
        for (std::uint32_t waited_ms = 0u;; waited_ms += kWaitSliceMs) {
            if (waited_ms >= kGpuLostAfterMs) {
                throw std::runtime_error("device lost: the GPU never finished a frame's work");
            }
            const DWORD waited = WaitForSingleObject(fence_event_, kWaitSliceMs);
            if (waited == WAIT_OBJECT_0) {
                break;
            }
            if (waited != WAIT_TIMEOUT || device_->GetDeviceRemovedReason() != S_OK) {
                return false;
            }
            if (completed_value() >= value) {
                return true;
            }
        }
        (void)completed_value();
        return true;
    }
    const auto lost_after = std::chrono::steady_clock::now() + std::chrono::milliseconds(kGpuLostAfterMs);
    while (completed_ < value) {
        BOOL done = FALSE;
        const HRESULT hr =
            immediate_->GetData(fence_queries_[(completed_ + 1u) % fence_queries_.size()].Get(), &done, sizeof(done), 0u);
        if (FAILED(hr)) {
            return false;
        }
        if (hr == S_OK && done != FALSE) {
            ++completed_;
        } else if (std::chrono::steady_clock::now() >= lost_after) {
            throw std::runtime_error("device lost: the GPU never finished a frame's work");
        } else {
            // A short sleep between reads: the thread gives its core up instead of turning on it.
            std::this_thread::sleep_for(std::chrono::microseconds(kQuerySleepUs));
        }
    }
    return true;
}

std::shared_ptr<Texture> Context::create_texture(std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                                                 DXGI_FORMAT format, std::uint32_t bind, const char* name,
                                                 std::uint32_t samples, const D3D11_SUBRESOURCE_DATA* initial,
                                                 bool* no_memory) {
    if (no_memory != nullptr) {
        *no_memory = false;
    }
    if (device_ == nullptr || width == 0u || height == 0u) {
        return {};
    }
    const bool depth = format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT || format == DXGI_FORMAT_D24_UNORM_S8_UINT ||
                       format == DXGI_FORMAT_D32_FLOAT;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = std::max(1u, levels);
    desc.ArraySize = 1u;
    // A sampled depth texture is made typeless so that it can have both views.
    desc.Format = depth && (bind & D3D11_BIND_SHADER_RESOURCE) != 0u
                      ? (format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT ? DXGI_FORMAT_R32G8X24_TYPELESS
                         : format == DXGI_FORMAT_D24_UNORM_S8_UINT  ? DXGI_FORMAT_R24G8_TYPELESS
                                                                    : DXGI_FORMAT_R32_TYPELESS)
                      : format;
    desc.SampleDesc.Count = std::max(1u, samples);
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = bind;
    auto texture = std::make_shared<Texture>();
    if (const HRESULT hr = device_->CreateTexture2D(&desc, initial, &texture->texture); FAILED(hr)) {
        if (no_memory != nullptr) {
            *no_memory = hr == E_OUTOFMEMORY;
        }
        return {};
    }
    set_name(texture->texture.Get(), name);
    const bool ms = desc.SampleDesc.Count > 1u;
    if ((bind & D3D11_BIND_SHADER_RESOURCE) != 0u) {
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = !depth ? format
                      : format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT ? DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS
                      : format == DXGI_FORMAT_D24_UNORM_S8_UINT    ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS
                                                                   : DXGI_FORMAT_R32_FLOAT;
        view.ViewDimension = ms ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
        view.Texture2D.MipLevels = desc.MipLevels;
        if (FAILED(device_->CreateShaderResourceView(texture->texture.Get(), &view, &texture->view))) {
            return {};
        }
        if (depth && format != DXGI_FORMAT_D32_FLOAT) {
            view.Format = format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT ? DXGI_FORMAT_X32_TYPELESS_G8X24_UINT
                                                                     : DXGI_FORMAT_X24_TYPELESS_G8_UINT;
            device_->CreateShaderResourceView(texture->texture.Get(), &view, &texture->stencil);
        }
    }
    if ((bind & D3D11_BIND_RENDER_TARGET) != 0u) {
        D3D11_RENDER_TARGET_VIEW_DESC view{};
        view.Format = format;
        view.ViewDimension = ms ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
        if (FAILED(device_->CreateRenderTargetView(texture->texture.Get(), &view, &texture->target))) {
            return {};
        }
    }
    if ((bind & D3D11_BIND_DEPTH_STENCIL) != 0u) {
        D3D11_DEPTH_STENCIL_VIEW_DESC view{};
        view.Format = format;
        view.ViewDimension = ms ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
        if (FAILED(device_->CreateDepthStencilView(texture->texture.Get(), &view, &texture->depth))) {
            return {};
        }
        if ((bind & D3D11_BIND_SHADER_RESOURCE) != 0u) {
            view.Flags = D3D11_DSV_READ_ONLY_DEPTH | D3D11_DSV_READ_ONLY_STENCIL;
            device_->CreateDepthStencilView(texture->texture.Get(), &view, &texture->depth_read);
        }
    }
    if ((bind & D3D11_BIND_UNORDERED_ACCESS) != 0u) {
        D3D11_UNORDERED_ACCESS_VIEW_DESC view{};
        view.Format = format;
        view.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
        if (FAILED(device_->CreateUnorderedAccessView(texture->texture.Get(), &view, &texture->storage))) {
            return {};
        }
    }
    texture->format = format;
    texture->width = width;
    texture->height = height;
    texture->levels = desc.MipLevels;
    texture->samples = desc.SampleDesc.Count;
    // The allocation's size as the levels' bytes (Direct3D 11 does not report it).
    std::uint64_t bytes = 0u;
    const std::uint32_t block = dxgi_block_bytes(format);
    const std::uint32_t texel = format == DXGI_FORMAT_R16G16B16A16_FLOAT || format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT ? 8u
                                : format == DXGI_FORMAT_R8_UNORM                                                       ? 1u
                                : format == DXGI_FORMAT_R8G8_UNORM                                                     ? 2u
                                                                                                                       : 4u;
    for (std::uint32_t level = 0; level < desc.MipLevels; ++level) {
        const std::uint64_t w = std::max(1u, width >> level), h = std::max(1u, height >> level);
        bytes += block != 0u ? (w + 3u) / 4u * ((h + 3u) / 4u) * block : w * h * texel;
    }
    texture->allocation_bytes = bytes * desc.SampleDesc.Count;
    return texture;
}

std::shared_ptr<Buffer> Context::create_buffer(std::uint64_t size, const char*, std::optional<BufferUse> use) {
    if (device_ == nullptr || size == 0u) {
        return {};
    }
    auto buffer = std::make_shared<Buffer>();
    buffer->size = round_up(size, 256u);
    {
        std::lock_guard guard(buffers_mutex_);
        buffer->shadow = arena_take(round_up(buffer->size, kUploadPage));
    }
    if (buffer->shadow == nullptr) {
        return {};
    }
    buffer->address = register_address(buffer.get());
    if (buffer->address == 0u) {
        return {};
    }
    // Its copy made from the zeroed system copy, by this thread alone: upload_written reads `gpu` once it is listed. The
    // plain path makes no copy for constants.
    if (use && !(*use == BufferUse::Constants && !constant_offsets_) && buffer->bound(*use, false) == nullptr) {
        return {};
    }
    std::lock_guard guard(buffers_mutex_);
    const auto at = std::upper_bound(upload_buffers_.begin(), upload_buffers_.end(), buffer->shadow,
                                     [](const std::byte* p, const Buffer* b) { return p < b->shadow; });
    upload_buffers_.insert(at, buffer.get());
    return buffer;
}

std::byte* Context::arena_take(std::uint64_t bytes) {
    if (upload_arena_ == nullptr) {
        upload_arena_ = static_cast<std::byte*>(VirtualAlloc(nullptr, kUploadArenaBytes, MEM_RESERVE | MEM_WRITE_WATCH,
                                                              PAGE_READWRITE));
        if (upload_arena_ == nullptr) {
            return nullptr;
        }
    }
    std::uint64_t offset = arena_high_;
    const auto fit = std::find_if(arena_free_.begin(), arena_free_.end(), [bytes](const auto& r) { return r.second >= bytes; });
    if (fit != arena_free_.end()) {
        offset = fit->first;
        const std::uint64_t left = fit->second - bytes;
        arena_free_.erase(fit);
        if (left != 0u) {
            arena_free_.emplace(offset + bytes, left);
        }
    } else if (kUploadArenaBytes - arena_high_ < bytes) {
        return nullptr;
    }
    // Committed pages read as zero, as a new buffer's must.
    if (VirtualAlloc(upload_arena_ + offset, bytes, MEM_COMMIT, PAGE_READWRITE) == nullptr) {
        if (offset != arena_high_) {
            arena_give(upload_arena_ + offset, bytes);
        }
        return nullptr;
    }
    if (offset == arena_high_) {
        arena_high_ += bytes;
    }
    return upload_arena_ + offset;
}

void Context::arena_give(std::byte* at, std::uint64_t bytes) {
    // Decommitted, and its pages' written state reset: the next buffer here is not told of this one's writes.
    VirtualFree(at, bytes, MEM_DECOMMIT);
    ResetWriteWatch(at, bytes);
    std::uint64_t offset = static_cast<std::uint64_t>(at - upload_arena_);
    auto next = arena_free_.lower_bound(offset);
    if (next != arena_free_.end() && next->first == offset + bytes) {
        bytes += next->second;
        next = arena_free_.erase(next);
    }
    if (next != arena_free_.begin()) {
        const auto before = std::prev(next);
        if (before->first + before->second == offset) {
            offset = before->first;
            bytes += before->second;
            arena_free_.erase(before);
        }
    }
    arena_free_.emplace(offset, bytes);
}

ID3D11Buffer* Buffer::bound(BufferUse use, bool late) {
    ComPtr<ID3D11Buffer>& made = gpu[static_cast<std::size_t>(use)];
    if (use == BufferUse::Constants && !Context::get().constant_offsets()) {
        return nullptr;  // the plain path copies what draws read (Context::plain_constants)
    }
    if (made == nullptr) {
        if (late) {
            Context::get().count_late_buffer();
        }
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = static_cast<UINT>(size);
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = use == BufferUse::Geometry    ? D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER
                         : use == BufferUse::Constants ? D3D11_BIND_CONSTANT_BUFFER
                                                       : D3D11_BIND_SHADER_RESOURCE;
        if (use == BufferUse::Rows) {
            desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            desc.StructureByteStride = 16u;
            desc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;  // the compose pass writes rows (rows_storage)
        }
        D3D11_SUBRESOURCE_DATA data{shadow, 0u, 0u};
        if (FAILED(Context::get().device()->CreateBuffer(&desc, &data, &made))) {
            made.Reset();
            // A device that refuses the writable buffer (below feature level 11) has the read-only one.
            desc.BindFlags &= ~static_cast<UINT>(D3D11_BIND_UNORDERED_ACCESS);
            if (use != BufferUse::Rows || FAILED(Context::get().device()->CreateBuffer(&desc, &data, &made))) {
                made.Reset();
            }
        }
    }
    return made.Get();
}

ID3D11ShaderResourceView* Buffer::rows_view(std::uint64_t offset) {
    for (const auto& [at, view] : row_views) {
        if (at == offset) {
            return view.Get();
        }
    }
    ID3D11Buffer* rows = bound(BufferUse::Rows);
    if (rows == nullptr || offset >= size) {
        return nullptr;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
    desc.Format = DXGI_FORMAT_UNKNOWN;
    desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    desc.Buffer.FirstElement = static_cast<UINT>(offset / 16u);
    desc.Buffer.NumElements = static_cast<UINT>((size - offset) / 16u);
    ComPtr<ID3D11ShaderResourceView> view;
    if (FAILED(Context::get().device()->CreateShaderResourceView(rows, &desc, &view))) {
        return nullptr;
    }
    if (row_views.size() >= kRowViews) {
        row_views.erase(row_views.begin());  // Direct3D 11 keeps a released view while bound or in flight
    }
    row_views.emplace_back(offset, view);
    return view.Get();
}

ID3D11UnorderedAccessView* Buffer::rows_storage() {
    if (rows_uav != nullptr) {
        return rows_uav.Get();
    }
    ID3D11Buffer* rows = bound(BufferUse::Rows);
    if (rows == nullptr) {
        return nullptr;
    }
    D3D11_BUFFER_DESC made{};
    rows->GetDesc(&made);
    if ((made.BindFlags & D3D11_BIND_UNORDERED_ACCESS) == 0u) {
        return nullptr;
    }
    D3D11_UNORDERED_ACCESS_VIEW_DESC desc{};
    desc.Format = DXGI_FORMAT_UNKNOWN;
    desc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    desc.Buffer.FirstElement = 0u;
    desc.Buffer.NumElements = static_cast<UINT>(size / 16u);
    if (FAILED(Context::get().device()->CreateUnorderedAccessView(rows, &desc, &rows_uav))) {
        rows_uav.Reset();
    }
    return rows_uav.Get();
}

Buffer::~Buffer() {
    Context& context = Context::get();
    context.release_address(address);
    std::lock_guard guard(context.buffers_mutex_);
    std::erase(context.upload_buffers_, this);
    if (shadow != nullptr) {
        context.arena_give(shadow, round_up(size, kUploadPage));
    }
}

void Context::upload_written() {
    std::lock_guard guard(buffers_mutex_);
    ++upload_counts_.calls;
    if (upload_arena_ == nullptr || arena_high_ == 0u) {
        return;
    }
    std::vector<void*>& pages = written_pages_;
    if (pages.size() < 4096u) {
        pages.resize(4096u);
    }
    // A run [begin, end) of the reservation's written bytes into every video-memory copy of each buffer it covers. A
    // buffer with no copy yet takes none: Buffer::bound makes its copy from the whole system copy.
    const auto copy_run = [this](const std::byte* begin, const std::byte* end) {
        auto it = std::upper_bound(upload_buffers_.begin(), upload_buffers_.end(), begin,
                                   [](const std::byte* p, const Buffer* b) { return p < b->shadow; });
        if (it != upload_buffers_.begin()) {
            --it;
        }
        for (; it != upload_buffers_.end() && (*it)->shadow < end; ++it) {
            Buffer* const buffer = *it;
            const std::byte* const from = std::max<const std::byte*>(begin, buffer->shadow);
            const std::byte* const to = std::min<const std::byte*>(end, buffer->shadow + buffer->size);
            if (from >= to) {
                continue;
            }
            const auto first = static_cast<UINT>(from - buffer->shadow);
            const auto last = static_cast<UINT>(to - buffer->shadow);
            for (const ComPtr<ID3D11Buffer>& made : buffer->gpu) {
                if (made == nullptr) {
                    continue;
                }
                // Constant buffers are written in 16-byte steps (ConstantBufferPartialUpdate); pages are aligned. The
                // plain path has no constant buffer here and promises nothing of the range (Direct3D 11.0).
                const D3D11_BOX box{first, 0u, 0u, last, 1u, 1u};
                if (constant_offsets_) {
                    immediate1_->UpdateSubresource1(made.Get(), 0u, &box, from, 0u, 0u, D3D11_COPY_NO_OVERWRITE);
                } else {
                    immediate_->UpdateSubresource(made.Get(), 0u, &box, from, 0u, 0u);
                }
                ++upload_counts_.copies;
                upload_counts_.copy_bytes += last - first;
            }
        }
    };
    ULONG_PTR count = pages.size();
    DWORD page_bytes = static_cast<DWORD>(kUploadPage);
    // Every page of the reservation written since the last call; read and reset in one call, so a write after it is
    // seen next time.
    while (GetWriteWatch(WRITE_WATCH_FLAG_RESET, upload_arena_, static_cast<SIZE_T>(arena_high_), pages.data(), &count,
                         &page_bytes) == 0u) {
        ++upload_counts_.watch_calls;
        upload_counts_.pages += count;
        std::size_t i = 0;
        while (i < count) {
            const auto* first = static_cast<const std::byte*>(pages[i]);
            std::size_t j = i + 1u;
            while (j < count && static_cast<const std::byte*>(pages[j]) == static_cast<const std::byte*>(pages[j - 1u]) + page_bytes) {
                ++j;
            }
            copy_run(first, first + (j - i) * page_bytes);
            i = j;
        }
        if (count < pages.size()) {
            break;
        }
        // More pages than the array holds: the rest after a second call (the first reset only those it returned).
        count = pages.size();
    }
}

bool Context::make_constant_ring(std::size_t bytes) {
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = static_cast<UINT>(bytes);
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    desc.Usage = ring_mapped_writes_ ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
    desc.CPUAccessFlags = ring_mapped_writes_ ? D3D11_CPU_ACCESS_WRITE : 0u;
    ComPtr<ID3D11Buffer> ring;
    if (FAILED(device_->CreateBuffer(&desc, nullptr, &ring))) {
        return false;
    }
    // The old ring lives on while recorded commands or bindings name it (the runtime holds it until then): every
    // place in the new one is free.
    ring_ = std::move(ring);
    ring_bytes_ = bytes;
    ++ring_generation_;
    ring_fresh_ = true;
    ring_written_ = 0u;
    ring_done_ = 0u;
    ring_marks_.clear();
    return true;
}

ID3D11Buffer* Context::plain_take(std::size_t bytes, std::byte*& mapped) {
    mapped = nullptr;
    const std::size_t k = plain_size(bytes);
    if (device_ == nullptr || k >= kPlainSizes) {
        return nullptr;
    }
    std::vector<PlainBuffer>& pool = plain_pool_[k];
    std::size_t& oldest = plain_next_[k];
    const std::uint64_t fence = submitted_ + 1u;  // the commands recorded until the next signal read it
    ID3D11Buffer* taken = nullptr;
    if (!pool.empty() && (pool[oldest].fence <= completed_ || pool[oldest].fence <= completed_value())) {
        pool[oldest].fence = fence;
        taken = pool[oldest].buffer.Get();
        oldest = (oldest + 1u) % pool.size();
    } else {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = static_cast<UINT>(std::size_t{256} << k);
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        ComPtr<ID3D11Buffer> made;
        if (FAILED(device_->CreateBuffer(&desc, nullptr, &made))) {
            return nullptr;
        }
        // The newest: just before the oldest, which stays next.
        pool.insert(pool.begin() + static_cast<std::ptrdiff_t>(oldest), PlainBuffer{made, fence});
        taken = made.Get();
        oldest = (oldest + 1u) % pool.size();
        ++plain_made_;
    }
    // No command still waiting reads it: the discard renames nothing.
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(immediate_->Map(taken, 0u, D3D11_MAP_WRITE_DISCARD, 0u, &map))) {
        return nullptr;
    }
    mapped = static_cast<std::byte*>(map.pData);
    return taken;
}

ID3D11Buffer* Context::plain_constants(const void* data, std::size_t bytes, std::size_t shown) {
    shown = std::max(shown, bytes);
    std::byte* mapped = nullptr;
    ID3D11Buffer* const buffer = plain_take(shown, mapped);
    if (buffer == nullptr) {
        return nullptr;
    }
    std::memcpy(mapped, data, bytes);
    std::memset(mapped + bytes, 0, shown - bytes);  // read past the range as a bound window's end reads: zero
    immediate_->Unmap(buffer, 0u);
    return buffer;
}

std::byte* Context::begin_constants(std::size_t bytes, ConstantPlace& place) {
    place = {};
    if (!constant_offsets_) {
        // The plain path: a buffer of its own, bound whole (bind_place), its bytes past the piece zero.
        const std::size_t size = (bytes + 255u) & ~std::size_t{255u};
        std::byte* mapped = nullptr;
        ID3D11Buffer* const buffer = bytes != 0u ? plain_take(size, mapped) : nullptr;
        if (buffer == nullptr) {
            return nullptr;
        }
        std::memset(mapped + size, 0, (std::size_t{256} << plain_size(size)) - size);
        plain_open_ = buffer;
        place.buffer = buffer;
        place.first = 0u;
        place.count = static_cast<UINT>(size / 16u);
        return mapped;
    }
    if (ring_ == nullptr || bytes == 0u) {
        return nullptr;
    }
    const std::size_t size = (bytes + 255u) & ~std::size_t{255u};
    while (size > ring_bytes_ / 4u) {
        if (ring_bytes_ >= kConstantRingMostBytes || !make_constant_ring(ring_bytes_ * 2u)) {
            return nullptr;
        }
    }
    // The piece in one run: a tail too short for it stays unused this time round.
    std::uint64_t start = ring_written_;
    if (start % ring_bytes_ + size > ring_bytes_) {
        start += ring_bytes_ - start % ring_bytes_;
    }
    // Last time round these bytes held pieces up to `needed`: the commands that read them must have run.
    if (start + size > ring_bytes_) {
        const std::uint64_t needed = start + size - ring_bytes_;
        const auto retire = [this] {
            const std::uint64_t completed = completed_value();
            std::size_t passed = 0u;
            for (; passed < ring_marks_.size() && ring_marks_[passed].fence <= completed; ++passed) {
                ring_done_ = std::max(ring_done_, ring_marks_[passed].written);
            }
            ring_marks_.erase(ring_marks_.begin(), ring_marks_.begin() + static_cast<std::ptrdiff_t>(passed));
        };
        if (ring_done_ < needed) {
            retire();
        }
        if (ring_done_ < needed) {
            if (ring_bytes_ < kConstantRingMostBytes) {
                // Commands still waiting read the whole ring: a larger one holds every frame in flight.
                if (!make_constant_ring(ring_bytes_ * 2u)) {
                    return nullptr;
                }
                start = 0u;
            } else {
                // The first mark past `needed`; its commands not yet submitted (this frame's own): submitted now.
                std::uint64_t fence = submitted_ + 1u;
                for (const RingMark& mark : ring_marks_) {
                    if (mark.written >= needed) {
                        fence = mark.fence;
                        break;
                    }
                }
                if (fence > submitted_) {
                    fence = signal();
                }
                if (!wait(fence)) {
                    return nullptr;
                }
                retire();
                if (ring_done_ < needed) {
                    return nullptr;
                }
            }
        }
    }
    const std::size_t at = static_cast<std::size_t>(start % ring_bytes_);
    std::byte* data = nullptr;
    if (ring_mapped_writes_) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(immediate_->Map(ring_.Get(), 0u, ring_fresh_ ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0u,
                                   &mapped))) {
            return nullptr;
        }
        data = static_cast<std::byte*>(mapped.pData) + at;
    } else {
        ring_copy_.resize(size);
        data = ring_copy_.data();
    }
    ring_fresh_ = false;
    ring_piece_at_ = at;
    ring_piece_bytes_ = size;
    ring_written_ = start + size;
    // The commands that read the piece are recorded from here until the next signal: its value covers them.
    const std::uint64_t fence = submitted_ + 1u;
    if (!ring_marks_.empty() && ring_marks_.back().fence == fence) {
        ring_marks_.back().written = ring_written_;
    } else {
        ring_marks_.push_back({fence, ring_written_});
    }
    place.buffer = ring_.Get();
    place.first = static_cast<UINT>(at / 16u);
    place.count = static_cast<UINT>(size / 16u);
    return data;
}

void Context::end_constants() {
    if (!constant_offsets_) {
        if (plain_open_ != nullptr) {
            immediate_->Unmap(plain_open_, 0u);
            plain_open_ = nullptr;
        }
        return;
    }
    if (ring_mapped_writes_) {
        immediate_->Unmap(ring_.Get(), 0u);
        return;
    }
    const D3D11_BOX box{static_cast<UINT>(ring_piece_at_), 0u, 0u, static_cast<UINT>(ring_piece_at_ + ring_piece_bytes_), 1u,
                        1u};
    immediate1_->UpdateSubresource1(ring_.Get(), 0u, &box, ring_copy_.data(), 0u, 0u, D3D11_COPY_NO_OVERWRITE);
}

Context::ConstantPlace Context::put_constants(const void* data, std::size_t bytes) {
    ConstantPlace place;
    if (bytes > 65536u) {
        return place;
    }
    std::byte* const at = begin_constants(bytes, place);
    if (at == nullptr) {
        return {};
    }
    std::memcpy(at, data, bytes);
    std::memset(at + bytes, 0, static_cast<std::size_t>(place.count) * 16u - bytes);
    end_constants();
    return place;
}

std::uint64_t Context::register_address(Buffer* buffer) {
    std::lock_guard guard(address_mutex_);
    std::uint32_t id = 0u;
    if (!free_address_ids_.empty()) {
        id = free_address_ids_.back();
        free_address_ids_.pop_back();
    } else if (next_address_id_ < kAddressIds) {
        id = next_address_id_++;
    } else {
        return 0u;
    }
    std::atomic<AddressPage*>& slot = address_pages_[id >> kAddressPageBits];
    AddressPage* page = slot.load(std::memory_order_acquire);
    if (page == nullptr) {
        page = new AddressPage();
        slot.store(page, std::memory_order_release);
    }
    page->slots[id & (kAddressPageSize - 1u)].store(buffer, std::memory_order_release);
    return std::uint64_t{id} << kAddressShift;
}

void Context::release_address(std::uint64_t address) noexcept {
    const std::uint64_t id = address >> kAddressShift;
    if (id == 0u) {
        return;
    }
    std::lock_guard guard(address_mutex_);
    AddressPage* page = address_pages_[id >> kAddressPageBits].load(std::memory_order_acquire);
    if (page != nullptr) {
        page->slots[id & (kAddressPageSize - 1u)].store(nullptr, std::memory_order_release);
    }
    free_address_ids_.push_back(static_cast<std::uint32_t>(id));
}

}  // namespace galaxy::render::d3d11

namespace galaxy::render::gpu {

TextureRef texture_ref(TextureObject* texture) {
    return texture != nullptr ? texture->shared_from_this() : TextureRef{};
}

TextureRef create_render_texture(Device*, std::uint32_t width, std::uint32_t height) {
    return d3d11::Context::get().create_texture(width, height, 1u, DXGI_FORMAT_R8G8B8A8_UNORM,
                                                D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, "render texture");
}

UploadMemory create_upload_memory(Device*, std::size_t bytes, const char* name, UploadPlace, UploadUse use) {
    UploadMemory memory;
    std::shared_ptr<d3d11::Buffer> buffer = d3d11::Context::get().create_buffer(
        bytes, name, use == UploadUse::Geometry    ? std::optional{d3d11::BufferUse::Geometry}
                     : use == UploadUse::Constants ? std::optional{d3d11::BufferUse::Constants}
                     : use == UploadUse::Rows      ? std::optional{d3d11::BufferUse::Rows}
                                                   : std::nullopt);
    if (buffer == nullptr) {
        return memory;
    }
    memory.cpu = buffer->shadow;
    memory.gpu = buffer->address;
    memory.local = false;
    memory.buffer = std::move(buffer);
    return memory;
}

bool device_removed(Device* device) noexcept {
    return device != nullptr && device->GetDeviceRemovedReason() != S_OK;
}

}  // namespace galaxy::render::gpu
