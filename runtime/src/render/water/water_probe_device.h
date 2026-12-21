// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// galaxy_water_probe's device: water_gpu_pass.h WaterGpuDevice on a headless Direct3D 12 device, the shaders read from a
// folder of compiled .dxil files. It runs the programs a ripple passes through (the falls' plunge, the ripple step, the
// clipmap's displacement) and skips the rest, whose images keep the zeros they were made with. One queue, each flush
// waited for: what is measured is the pass's logic, not its pace.

#include "galaxy/render/water/water_gpu_pass.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace galaxy::render::water {

template <class T>
using Com = Microsoft::WRL::ComPtr<T>;

inline void need(HRESULT hr, const char* what) {
    if (FAILED(hr)) {
        char text[200];
        std::snprintf(text, sizeof text, "%s: 0x%08lX", what, static_cast<unsigned long>(hr));
        throw std::runtime_error(text);
    }
}

// No device to run on (no DXGI, no adapter, no D3D12 device at 12_0): the probe exits 77, skipped, never a pass or a
// failure; a fault of its own past the device (a missing shader, a pipeline refused) stays 2.
struct ProbeNoDevice final : std::runtime_error {
    using std::runtime_error::runtime_error;
};

inline void need_device(HRESULT hr, const char* what) {
    if (FAILED(hr)) {
        char text[200];
        std::snprintf(text, sizeof text, "%s: 0x%08lX", what, static_cast<unsigned long>(hr));
        throw ProbeNoDevice(text);
    }
}

inline DXGI_FORMAT dxgi(WaterFormat f) {
    switch (f) {
    case WaterFormat::Rgba16f: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case WaterFormat::Rg16f: return DXGI_FORMAT_R16G16_FLOAT;
    case WaterFormat::Rg32f: return DXGI_FORMAT_R32G32_FLOAT;
    case WaterFormat::R32ui: return DXGI_FORMAT_R32_UINT;
    case WaterFormat::Rgba32f: return DXGI_FORMAT_R32G32B32A32_FLOAT;
    case WaterFormat::R16ui: return DXGI_FORMAT_R16_UINT;
    }
    return DXGI_FORMAT_UNKNOWN;
}

class ProbeDevice final : public WaterGpuDevice {
public:
    ProbeDevice(const std::string& shaders, bool hardware) : shaders_(shaders) {
        Com<IDXGIFactory6> factory;
        need_device(CreateDXGIFactory2(0u, IID_PPV_ARGS(&factory)), "the DXGI factory");
        Com<IDXGIAdapter1> adapter;
        need_device(hardware ? factory->EnumAdapterByGpuPreference(0u, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))
                      : factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)),
             "the adapter");
        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);
        std::printf("adapter: %ls\n", desc.Description);
        need_device(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device_)), "the device");
        D3D12_COMMAND_QUEUE_DESC q{};
        need(device_->CreateCommandQueue(&q, IID_PPV_ARGS(&queue_)), "the queue");
        need(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator_)), "the allocator");
        need(device_->CreateCommandList(0u, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator_.Get(), nullptr, IID_PPV_ARGS(&list_)), "the list");
        need(device_->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "the fence");
        D3D12_DESCRIPTOR_HEAP_DESC h{};
        h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        h.NumDescriptors = kDescriptors;
        h.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        need(device_->CreateDescriptorHeap(&h, IID_PPV_ARGS(&heap_)), "the descriptor heap");
        step_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }

    bool async_compute() const noexcept override { return false; }
    bool separate_families() const noexcept override { return false; }
    WaterHandle make_image(const WaterImageDesc& d) override {
        D3D12_RESOURCE_DESC r{};
        r.Dimension = d.dim == WaterDim::Tex3D ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        r.Width = d.width;
        r.Height = d.height;
        r.DepthOrArraySize = static_cast<UINT16>(d.dim == WaterDim::Tex3D ? d.depth : d.layers);
        r.MipLevels = static_cast<UINT16>(d.mips);
        r.Format = dxgi(d.format);
        r.SampleDesc.Count = 1u;
        r.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        Held held;
        held.image = d;
        held.is_image = true;
        held.resource = make(r, D3D12_HEAP_TYPE_DEFAULT);
        held_[next_] = held;
        return next_++;
    }
    WaterHandle make_filled_image(const WaterImageDesc& d, std::span<const std::uint8_t> texels) override {
        const std::uint64_t row = std::uint64_t{d.width} * water_format_bytes(d.format);
        const std::uint64_t pitch = (row + 255u) & ~255ull;
        if (texels.size() != row * d.height * d.layers) {
            return kNoWaterHandle;
        }
        const WaterHandle h = make_image(d);
        Held& held = held_[h];
        const Upload up = upload(pitch * d.height * d.layers);
        move(held, D3D12_RESOURCE_STATE_COPY_DEST);
        for (std::uint32_t layer = 0; layer < d.layers; ++layer) {
            for (std::uint32_t y = 0; y < d.height; ++y) {
                const std::uint64_t at = std::uint64_t{layer} * d.height + y;
                std::memcpy(up.cpu + pitch * at, texels.data() + row * at, row);
            }
            D3D12_TEXTURE_COPY_LOCATION to{held.resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
            to.SubresourceIndex = layer * d.mips;
            D3D12_TEXTURE_COPY_LOCATION from{up.resource, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
            from.PlacedFootprint = {pitch * d.height * layer, {dxgi(d.format), d.width, d.height, 1u, static_cast<UINT>(pitch)}};
            list_->CopyTextureRegion(&to, 0u, 0u, 0u, &from, nullptr);
        }
        return h;
    }
    WaterHandle make_buffer(std::uint64_t bytes, const char*) override {
        Held held;
        held.bytes = std::max<std::uint64_t>(bytes, 4u);
        held.resource = make(buffer_desc(held.bytes, true), D3D12_HEAP_TYPE_DEFAULT);
        held_[next_] = held;
        return next_++;
    }
    WaterHandle make_filled_buffer(std::span<const std::uint8_t> bytes, const char* name) override {
        const WaterHandle h = make_buffer(bytes.size(), name);
        const Upload up = upload(bytes.size());
        std::memcpy(up.cpu, bytes.data(), bytes.size());
        move(held_[h], D3D12_RESOURCE_STATE_COPY_DEST);
        list_->CopyBufferRegion(held_[h].resource.Get(), 0u, up.resource, 0u, bytes.size());
        return h;
    }
    void free(WaterHandle h) noexcept override {
        const auto it = held_.find(h);
        if (it != held_.end()) {
            going_.push_back(it->second.resource);
            held_.erase(it);
        }
    }
    const void* view_of(WaterHandle, std::uint32_t& format) override {
        format = 0u;
        return nullptr;
    }
    bool dispatch(WaterQueue, WaterProgram program, const WaterBinds& given, std::array<std::uint32_t, 3> groups) override {
        WaterBinds binds = given;
        if (program != WaterProgram::RippleFused && program != WaterProgram::RibbonPlunge && program != WaterProgram::DisplaceClipmap) {
            return true;
        }
        if (putting_in && program == WaterProgram::RippleFused) {
            RippleConstantsC c;
            std::memcpy(&c, binds.constants[0].data(), sizeof c);
            c.splashes = static_cast<std::uint32_t>(put_in.size());
            std::memcpy(binds.constants[0].data(), &c, sizeof c);
            if (!put_in.empty()) {
                const WaterHandle records = make_filled_buffer(
                    {reinterpret_cast<const std::uint8_t*>(put_in.data()), put_in.size() * sizeof put_in[0]}, "probe splashes");
                binds.refs[*water_binding(program, "g_splashes")] = WaterRef::buffer(records);
                given_.push_back(records);
            }
        }
        const Made& made = pipeline(program);
        const WaterLayout& layout = water_layout_of(program);
        if (at_ + layout.bindings.size() > kDescriptors) {
            flush();
        }
        ID3D12DescriptorHeap* heaps[] = {heap_.Get()};
        list_->SetDescriptorHeaps(1u, heaps);
        list_->SetComputeRootSignature(made.root.Get());
        list_->SetPipelineState(made.state.Get());
        const UINT first = at_;
        for (std::uint32_t i = 0; i < layout.bindings.size(); ++i) {
            const WaterBinding& b = layout.bindings[i];
            if (b.kind == WaterBind::Constants) {
                const std::vector<std::uint8_t>& bytes = binds.constants[b.reg];
                if (!bytes.empty()) {
                    const Upload up = upload(bytes.size());
                    std::memcpy(up.cpu, bytes.data(), bytes.size());
                    list_->SetComputeRootConstantBufferView(b.reg, up.resource->GetGPUVirtualAddress());
                }
            } else if (b.kind != WaterBind::Sampler) {
                view(b, binds.refs[i], {heap_->GetCPUDescriptorHandleForHeapStart().ptr + SIZE_T{at_++} * step_});
            }
        }
        list_->SetComputeRootDescriptorTable(2u, {heap_->GetGPUDescriptorHandleForHeapStart().ptr + UINT64{first} * step_});
        list_->Dispatch(groups[0], groups[1], groups[2]);
        D3D12_RESOURCE_BARRIER all{};
        all.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        list_->ResourceBarrier(1u, &all);
        if (program == WaterProgram::DisplaceClipmap) {
            displaced.push_back(binds.refs[*water_binding(program, "g_out")].handle);
        }
        return true;
    }
    void signal(std::uint64_t) override {}
    void wait(std::uint64_t, GraphicsPhase) override {}
    void acquire(std::span<const WaterHandle>) override {}
    void uav_to_read(std::span<const WaterHandle>, GraphicsPhase) override {}

    // Test only: the ripple step's splash records put in by the probe itself (32 bytes each, water_common.hlsli Splash), in
    // place of what the pass gave the step: the step's own answer, apart from how the pass feeds it. None: as the pass
    // gave it.
    std::vector<std::array<float, 8>> put_in;
    bool putting_in = false;

    std::vector<WaterHandle> displaced;  // the rings' streams since the caller cleared it, the innermost first

    void flush() {
        need(list_->Close(), "the commands");
        ID3D12CommandList* lists[] = {list_.Get()};
        queue_->ExecuteCommandLists(1u, lists);
        need(queue_->Signal(fence_.Get(), ++fenced_), "the signal");
        if (fence_->GetCompletedValue() < fenced_) {
            need(fence_->SetEventOnCompletion(fenced_, nullptr), "the wait");
        }
        need(device_->GetDeviceRemovedReason(), "the device after a frame");
        need(allocator_->Reset(), "the allocator's reset");
        need(list_->Reset(allocator_.Get(), nullptr), "the list's reset");
        going_.clear();
        for (const WaterHandle h : given_) {
            held_.erase(h);
        }
        given_.clear();
        at_ = 0u;
    }
    // Layer `layer` of an image's first mip, or a buffer, its rows tightly packed.
    [[nodiscard]] std::vector<std::uint8_t> read(WaterHandle h, std::uint32_t layer = 0u) {
        Held& held = held_.at(h);
        const std::uint64_t row = held.is_image ? std::uint64_t{held.image.width} * water_format_bytes(held.image.format) : held.bytes;
        const std::uint64_t pitch = held.is_image ? (row + 255u) & ~255ull : row;
        const std::uint64_t rows = held.is_image ? held.image.height : 1u;
        const Com<ID3D12Resource> back = make(buffer_desc(pitch * rows, false), D3D12_HEAP_TYPE_READBACK);
        move(held, D3D12_RESOURCE_STATE_COPY_SOURCE);
        if (held.is_image) {
            D3D12_TEXTURE_COPY_LOCATION to{back.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
            to.PlacedFootprint = {0u, {dxgi(held.image.format), held.image.width, held.image.height, 1u, static_cast<UINT>(pitch)}};
            D3D12_TEXTURE_COPY_LOCATION from{held.resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
            from.SubresourceIndex = layer * held.image.mips;
            list_->CopyTextureRegion(&to, 0u, 0u, 0u, &from, nullptr);
        } else {
            list_->CopyBufferRegion(back.Get(), 0u, held.resource.Get(), 0u, held.bytes);
        }
        flush();
        std::uint8_t* p = nullptr;
        need(back->Map(0u, nullptr, reinterpret_cast<void**>(&p)), "the readback");
        std::vector<std::uint8_t> out(row * rows);
        for (std::uint64_t y = 0; y < rows; ++y) {
            std::memcpy(out.data() + y * row, p + y * pitch, row);
        }
        back->Unmap(0u, nullptr);
        return out;
    }

private:
    static constexpr UINT kDescriptors = 4096u;
    struct Held {
        Com<ID3D12Resource> resource;
        WaterImageDesc image{};
        std::uint64_t bytes = 0u;
        bool is_image = false;
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
    };
    struct Made {
        Com<ID3D12RootSignature> root;
        Com<ID3D12PipelineState> state;
    };
    struct Upload {
        ID3D12Resource* resource = nullptr;
        std::uint8_t* cpu = nullptr;
    };

    static D3D12_RESOURCE_DESC buffer_desc(std::uint64_t bytes, bool written) {
        D3D12_RESOURCE_DESC r{};
        r.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        r.Width = std::max<std::uint64_t>(bytes, 4u);
        r.Height = 1u;
        r.DepthOrArraySize = 1u;
        r.MipLevels = 1u;
        r.SampleDesc.Count = 1u;
        r.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        r.Flags = written ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
        return r;
    }
    Com<ID3D12Resource> make(const D3D12_RESOURCE_DESC& desc, D3D12_HEAP_TYPE type) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = type;
        const D3D12_RESOURCE_STATES state = type == D3D12_HEAP_TYPE_UPLOAD     ? D3D12_RESOURCE_STATE_GENERIC_READ
                                            : type == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST
                                                                               : D3D12_RESOURCE_STATE_COMMON;
        Com<ID3D12Resource> out;
        need(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&out)), "a resource");
        return out;
    }
    Upload upload(std::uint64_t bytes) {
        Upload up;
        const Com<ID3D12Resource> r = make(buffer_desc((bytes + 255u) & ~255ull, false), D3D12_HEAP_TYPE_UPLOAD);
        need(r->Map(0u, nullptr, reinterpret_cast<void**>(&up.cpu)), "an upload");
        up.resource = r.Get();
        going_.push_back(r);
        return up;
    }
    void move(Held& held, D3D12_RESOURCE_STATES to) {
        if (held.state != to) {
            D3D12_RESOURCE_BARRIER b{};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition = {held.resource.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, held.state, to};
            list_->ResourceBarrier(1u, &b);
            held.state = to;
        }
    }
    void view(const WaterBinding& b, const WaterRef& ref, D3D12_CPU_DESCRIPTOR_HANDLE to) {
        const auto it = held_.find(ref.handle);
        const bool given = ref.bound() && it != held_.end();
        const bool written = b.kind == WaterBind::RwBuffer || b.kind == WaterBind::RwTexture;
        const bool image = b.kind == WaterBind::Texture || b.kind == WaterBind::RwTexture;
        ID3D12Resource* const resource = given ? it->second.resource.Get() : nullptr;
        if (given) {
            move(it->second, written ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        const bool raw = !image && b.stride == 0u;
        const DXGI_FORMAT format = image ? (given ? dxgi(it->second.image.format) : DXGI_FORMAT_R32_FLOAT)
                                         : (raw ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_UNKNOWN);
        const UINT elements = image ? 0u : static_cast<UINT>((given ? it->second.bytes : 256u) / (raw ? 4u : b.stride));
        const UINT layers = given && image ? it->second.image.layers : 1u;
        if (written) {
            D3D12_UNORDERED_ACCESS_VIEW_DESC v{};
            v.Format = format;
            if (!image) {
                v.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
                v.Buffer = {0u, elements, raw ? 0u : b.stride, 0u, raw ? D3D12_BUFFER_UAV_FLAG_RAW : D3D12_BUFFER_UAV_FLAG_NONE};
            } else if (b.dim == WaterDim::Tex2DArray) {
                v.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
                v.Texture2DArray = {ref.mip, 0u, layers, 0u};
            } else {
                v.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            }
            device_->CreateUnorderedAccessView(resource, nullptr, &v, to);
            return;
        }
        D3D12_SHADER_RESOURCE_VIEW_DESC v{};
        v.Format = format;
        v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if (!image) {
            v.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
            v.Buffer = {0u, elements, raw ? 0u : b.stride, raw ? D3D12_BUFFER_SRV_FLAG_RAW : D3D12_BUFFER_SRV_FLAG_NONE};
        } else if (b.dim == WaterDim::Tex2DArray) {
            v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            v.Texture2DArray = {0u, ~0u, 0u, layers, 0u, 0.0f};
        } else {
            v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            v.Texture2D = {0u, ~0u, 0u, 0.0f};
        }
        device_->CreateShaderResourceView(resource, &v, to);
    }
    const Made& pipeline(WaterProgram program) {
        Made& made = made_[program];
        if (made.state) {
            return made;
        }
        // b0 and b1 as root views, every image and buffer in one table in the layout's order, the samplers static.
        const WaterLayout& layout = water_layout_of(program);
        std::vector<D3D12_DESCRIPTOR_RANGE> ranges;
        std::vector<D3D12_STATIC_SAMPLER_DESC> samplers;
        for (const WaterBinding& b : layout.bindings) {
            if (b.kind == WaterBind::Sampler) {
                D3D12_STATIC_SAMPLER_DESC s{};
                s.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
                s.AddressU = s.AddressV = s.AddressW = b.sampler == WaterSampler::Wrap ? D3D12_TEXTURE_ADDRESS_MODE_WRAP : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                s.MaxLOD = D3D12_FLOAT32_MAX;
                s.ShaderRegister = b.reg;
                s.RegisterSpace = b.space;
                samplers.push_back(s);
            } else if (b.kind != WaterBind::Constants) {
                const bool written = b.kind == WaterBind::RwBuffer || b.kind == WaterBind::RwTexture;
                ranges.push_back({written ? D3D12_DESCRIPTOR_RANGE_TYPE_UAV : D3D12_DESCRIPTOR_RANGE_TYPE_SRV, b.count, b.reg, b.space,
                                  D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND});
            }
        }
        D3D12_ROOT_PARAMETER p[3]{};
        for (UINT i = 0; i < 2u; ++i) {
            p[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            p[i].Descriptor = {i, 0u};
        }
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[2].DescriptorTable = {static_cast<UINT>(ranges.size()), ranges.data()};
        const D3D12_ROOT_SIGNATURE_DESC d{3u, p, static_cast<UINT>(samplers.size()), samplers.data(), D3D12_ROOT_SIGNATURE_FLAG_NONE};
        Com<ID3DBlob> blob, error;
        need(D3D12SerializeRootSignature(&d, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error), "a root signature's form");
        need(device_->CreateRootSignature(0u, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&made.root)), "a root signature");
        const std::string path = shaders_ + "/" + water_program(program).table_name + ".dxil";
        std::ifstream file(path, std::ios::binary);
        const std::vector<char> code((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        if (code.empty()) {
            throw std::runtime_error("no shader at " + path);
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC c{};
        c.pRootSignature = made.root.Get();
        c.CS = {code.data(), code.size()};
        need(device_->CreateComputePipelineState(&c, IID_PPV_ARGS(&made.state)), path.c_str());
        return made;
    }

    std::string shaders_;
    Com<ID3D12Device> device_;
    Com<ID3D12CommandQueue> queue_;
    Com<ID3D12CommandAllocator> allocator_;
    Com<ID3D12GraphicsCommandList> list_;
    Com<ID3D12Fence> fence_;
    Com<ID3D12DescriptorHeap> heap_;
    std::uint64_t fenced_ = 0u;
    UINT step_ = 0u, at_ = 0u;
    std::map<WaterHandle, Held> held_;
    std::map<WaterProgram, Made> made_;
    std::vector<Com<ID3D12Resource>> going_;
    std::vector<WaterHandle> given_;
    WaterHandle next_ = 1u;
};

}  // namespace galaxy::render::water
