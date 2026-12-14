// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/pbr/sky_post_d3d12.h"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace galaxy::pbr {
namespace {

using Microsoft::WRL::ComPtr;

// The tables' slots, by register. A program of the scene has t4 to t20 (t20 the decals) and t30, the others t0 to t5.
constexpr std::uint32_t kPlainReads = 6, kPlainWrites = 2, kSceneFirst = 4, kSceneReads = 17, kSceneWrites = 5;
constexpr std::uint32_t kPlainViews = kPlainReads + kPlainWrites, kSceneViews = kSceneReads + 1 + kSceneWrites;
enum PlainParameter : UINT { kFrameWords, kPassWords, kPlainTable, kPlainParameters };
enum SceneParameter : UINT { kSceneFrame, kScenePass, kSceneItems, kSceneMeshes, kSceneTable = kSceneMeshes + 9, kSceneTextures, kSceneParameters };
enum CasterParameter : UINT { kCasterFrame, kCasterDraw, kCasterItems, kCasterMeshes, kCasterTextures = kCasterMeshes + 9, kCasterParameters };

struct Formats {
    DXGI_FORMAT resource, read, write;
};
Formats formats(GpuFormat format) {
    switch (format) {
        case GpuFormat::R8: return {DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R8_UNORM};
        case GpuFormat::Rg8: return {DXGI_FORMAT_R8G8_UNORM, DXGI_FORMAT_R8G8_UNORM, DXGI_FORMAT_R8G8_UNORM};
        case GpuFormat::R16: return {DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_R16_UNORM};
        case GpuFormat::R32f: return {DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32_FLOAT};
        case GpuFormat::R32ui: return {DXGI_FORMAT_R32_UINT, DXGI_FORMAT_R32_UINT, DXGI_FORMAT_R32_UINT};
        case GpuFormat::D16: return {DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_D16_UNORM};
        case GpuFormat::D32: return {DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_D32_FLOAT};
        case GpuFormat::Rgba8: return {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM};
        case GpuFormat::Rg11b10f: return {DXGI_FORMAT_R11G11B10_FLOAT, DXGI_FORMAT_R11G11B10_FLOAT, DXGI_FORMAT_R11G11B10_FLOAT};
        case GpuFormat::Rgb9e5: return {DXGI_FORMAT_R9G9B9E5_SHAREDEXP, DXGI_FORMAT_R9G9B9E5_SHAREDEXP, DXGI_FORMAT_UNKNOWN};
        case GpuFormat::Rg32f: return {DXGI_FORMAT_R32G32_FLOAT, DXGI_FORMAT_R32G32_FLOAT, DXGI_FORMAT_R32G32_FLOAT};
        case GpuFormat::Rgba16f: return {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT};
        case GpuFormat::Buffer: break;
    }
    return {DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN};
}
bool depth(GpuFormat format) { return format == GpuFormat::D16 || format == GpuFormat::D32; }

// A pass reads one image as its neighbour in the list does, so a read is ready for every shader.
D3D12_RESOURCE_STATES state_of(GpuState state) {
    switch (state) {
        case GpuState::New: return D3D12_RESOURCE_STATE_COMMON;
        case GpuState::Read: return D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        case GpuState::Write: return D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        case GpuState::Target: return D3D12_RESOURCE_STATE_DEPTH_WRITE;
        case GpuState::Copy: return D3D12_RESOURCE_STATE_COPY_DEST;
    }
    return D3D12_RESOURCE_STATE_COMMON;
}

D3D12_STATIC_SAMPLER_DESC sampler(UINT number, GpuSampler kind) {
    D3D12_STATIC_SAMPLER_DESC s{};
    s.Filter = kind == GpuSampler::NoNearer ? D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    s.AddressU = s.AddressV = s.AddressW = kind == GpuSampler::LinearWrap ? D3D12_TEXTURE_ADDRESS_MODE_WRAP : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    s.ComparisonFunc = kind == GpuSampler::NoNearer ? D3D12_COMPARISON_FUNC_LESS_EQUAL : D3D12_COMPARISON_FUNC_NEVER;
    s.MaxLOD = D3D12_FLOAT32_MAX;
    s.ShaderRegister = number;
    s.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    return s;
}

ComPtr<ID3D12RootSignature> signature(ID3D12Device* device, std::span<const D3D12_ROOT_PARAMETER> parameters, std::span<const D3D12_STATIC_SAMPLER_DESC> samplers,
                                      std::string& why) {
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = static_cast<UINT>(parameters.size());
    desc.pParameters = parameters.data();
    desc.NumStaticSamplers = static_cast<UINT>(samplers.size());
    desc.pStaticSamplers = samplers.data();
    ComPtr<ID3DBlob> blob, errors;
    ComPtr<ID3D12RootSignature> out;
    if (FAILED(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) ||
        FAILED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&out)))) {
        why = "the passes' root signature was refused";
        return {};
    }
    return out;
}
D3D12_ROOT_PARAMETER words(D3D12_ROOT_PARAMETER_TYPE type, UINT number) {
    D3D12_ROOT_PARAMETER p{};
    p.ParameterType = type;
    p.Descriptor.ShaderRegister = number;
    return p;
}
D3D12_ROOT_PARAMETER table(std::span<const D3D12_DESCRIPTOR_RANGE> ranges) {
    D3D12_ROOT_PARAMETER p{};
    p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    p.DescriptorTable.NumDescriptorRanges = static_cast<UINT>(ranges.size());
    p.DescriptorTable.pDescriptorRanges = ranges.data();
    return p;
}

// Where a register's view lies in its program's table.
std::uint32_t slot_of(const GpuBind& b, bool scene) {
    if (b.use == GpuUse::Write) {
        return (scene ? kSceneReads + 1 : kPlainReads) + b.number;
    }
    return !scene ? b.number : b.number == 30 ? kSceneReads : b.number - kSceneFirst;
}

}  // namespace

bool SkyPostD3D12::start(ID3D12Device* device, const ShaderBytes& shaders, std::string& why) {
    const D3D12_DESCRIPTOR_RANGE plain[2]{{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, kPlainReads, 0, 0, 0}, {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, kPlainWrites, 0, 0, kPlainReads}};
    const D3D12_DESCRIPTOR_RANGE scene[3]{{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, kSceneReads, kSceneFirst, 0, 0},
                                          {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 30, 0, kSceneReads},
                                          {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, kSceneWrites, 0, 0, kSceneReads + 1}};
    const D3D12_DESCRIPTOR_RANGE textures[1]{{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT_MAX, 0, 1, 0}};

    D3D12_ROOT_PARAMETER a[kPlainParameters]{words(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), words(D3D12_ROOT_PARAMETER_TYPE_CBV, 1), table(plain)};
    const D3D12_STATIC_SAMPLER_DESC one[]{sampler(0, GpuSampler::LinearClamp), sampler(1, GpuSampler::NoNearer)};
    plain_ = signature(device, a, one, why);

    D3D12_ROOT_PARAMETER b[kSceneParameters]{};
    b[kSceneFrame] = words(D3D12_ROOT_PARAMETER_TYPE_CBV, 0);
    b[kScenePass] = words(D3D12_ROOT_PARAMETER_TYPE_CBV, 1);
    b[kSceneItems] = words(D3D12_ROOT_PARAMETER_TYPE_SRV, 1);
    for (UINT n = 0; n < 9; ++n) {
        b[kSceneMeshes + n] = words(D3D12_ROOT_PARAMETER_TYPE_SRV, 21 + n);
    }
    b[kSceneTable] = table(scene);
    b[kSceneTextures] = table(textures);
    const D3D12_STATIC_SAMPLER_DESC two[]{sampler(0, GpuSampler::LinearWrap), sampler(1, GpuSampler::LinearClamp), sampler(2, GpuSampler::NoNearer)};
    scene_ = signature(device, b, two, why);

    D3D12_ROOT_PARAMETER c[kCasterParameters]{};
    c[kCasterFrame] = words(D3D12_ROOT_PARAMETER_TYPE_CBV, 0);
    c[kCasterDraw].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    c[kCasterDraw].Constants = {2, 0, sizeof(GpuCasterDraw) / 4};
    c[kCasterItems] = words(D3D12_ROOT_PARAMETER_TYPE_SRV, 1);
    for (UINT n = 0; n < 9; ++n) {
        c[kCasterMeshes + n] = words(D3D12_ROOT_PARAMETER_TYPE_SRV, 21 + n);
    }
    c[kCasterTextures] = table(textures);
    casts_ = signature(device, c, two, why);

    D3D12_DESCRIPTOR_HEAP_DESC heap{};
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    heap.NumDescriptors = kPbrSunMaps + 1;
    if (plain_ == nullptr || scene_ == nullptr || casts_ == nullptr) {
        return false;
    }
    if (FAILED(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&depths_)))) {
        why = "no heap for the maps' views";
        return false;
    }
    for (const GpuProgram& p : gpu_programs()) {
        const std::span<const std::byte> bytes = shaders(p.file, p.entry);
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = p.scene ? scene_.Get() : plain_.Get();
        desc.CS = {bytes.data(), bytes.size()};
        ComPtr<ID3D12PipelineState> made;
        if (bytes.empty() || FAILED(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&made)))) {
            why = std::string(p.file) + " " + p.entry + (bytes.empty() ? " is not in this build" : " was refused");
            return false;
        }
        programs_[{p.file, p.entry}] = std::move(made);
    }
    const auto [corner, holes] = std::array{gpu_caster_programs()[0], gpu_caster_programs()[1]};
    const std::span<const std::byte> vs = shaders(corner.file, corner.entry), ps = shaders(holes.file, holes.entry);
    for (int n = 0; n < 4; ++n) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = casts_.Get();
        d.VS = {vs.data(), vs.size()};
        if (n % 2 == 1) {
            d.PS = {ps.data(), ps.size()};
        }
        d.SampleMask = 0xFFFFFFFFu;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable = FALSE;   // what stands nearer the light than the map is held at its edge
        d.DepthStencilState.DepthEnable = TRUE;
        d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.DSVFormat = n / 2 == 1 ? DXGI_FORMAT_D16_UNORM : DXGI_FORMAT_D32_FLOAT;
        d.SampleDesc.Count = 1;
        if (vs.empty() || ps.empty() || FAILED(device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&casters_[n / 2][n % 2])))) {
            why = std::string(corner.file) + (vs.empty() || ps.empty() ? " is not in this build" : " was refused");
            return false;
        }
    }
    step_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    depth_step_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    device_ = device;
    return true;
}

void SkyPostD3D12::forget(D3D12Host& host) {
    for (auto& [image, made] : made_) {
        host.release(made.resource);
    }
    made_.clear();
}

void SkyPostD3D12::stop(D3D12Host& host) {
    forget(host);
    for (auto& [name, program] : programs_) {
        host.release(program);
    }
    programs_.clear();
    for (auto& kind : casters_) {
        for (auto& pipeline : kind) {
            host.release(std::exchange(pipeline, nullptr));
        }
    }
    plain_.Reset();
    scene_.Reset();
    casts_.Reset();
    depths_.Reset();
    device_ = nullptr;
}

ID3D12Resource* SkyPostD3D12::image(GpuImage image) const {
    const auto at = made_.find(image);
    return at == made_.end() ? nullptr : at->second.resource.Get();
}

bool SkyPostD3D12::make(const GpuTarget& t, Made& out) const {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = t.shape == GpuShape::Buffer ? D3D12_RESOURCE_DIMENSION_BUFFER : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = t.width;
    desc.Height = t.height;
    desc.DepthOrArraySize = static_cast<UINT16>(t.layers);
    desc.MipLevels = static_cast<UINT16>(t.levels);
    desc.Format = formats(t.format).resource;
    desc.SampleDesc.Count = 1;
    desc.Layout = t.shape == GpuShape::Buffer ? D3D12_TEXTURE_LAYOUT_ROW_MAJOR : D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = depth(t.format) ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL
                 : t.format == GpuFormat::Rgb9e5 ? D3D12_RESOURCE_FLAG_NONE
                                                 : D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    const D3D12_CLEAR_VALUE clear{formats(t.format).write, {.DepthStencil = {1.0f, 0}}};
    if (FAILED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, depth(t.format) ? &clear : nullptr,
                                                IID_PPV_ARGS(&out.resource)))) {
        return false;
    }
    const std::string name = std::string("enhanced: ") + gpu_image_name(t.image);
    out.resource->SetName(std::wstring(name.begin(), name.end()).c_str());
    out.target = t;
    if (depth(t.format)) {
        D3D12_DEPTH_STENCIL_VIEW_DESC view{};
        view.Format = formats(t.format).write;
        const bool sun = t.image == GpuImage::SunMaps;
        for (UINT n = 0; n < t.layers; ++n) {
            view.ViewDimension = sun ? D3D12_DSV_DIMENSION_TEXTURE2DARRAY : D3D12_DSV_DIMENSION_TEXTURE2D;
            if (sun) {
                view.Texture2DArray = {0, n, 1};
            }
            D3D12_CPU_DESCRIPTOR_HANDLE at = depths_->GetCPUDescriptorHandleForHeapStart();
            at.ptr += SIZE_T{sun ? n : kPbrSunMaps} * depth_step_;
            device_->CreateDepthStencilView(out.resource.Get(), &view, at);
        }
    }
    return true;
}

void SkyPostD3D12::view(D3D12_CPU_DESCRIPTOR_HANDLE at, const GpuBind& b, D3D12Host& host) const {
    const auto own = made_.find(b.image);
    const GpuTarget* t = own != made_.end() ? &own->second.target : nullptr;
    ID3D12Resource* resource = t != nullptr ? own->second.resource.Get() : nullptr;
    DXGI_FORMAT format = t != nullptr ? (b.use == GpuUse::Read ? formats(t->format).read : formats(t->format).write) : DXGI_FORMAT_UNKNOWN;
    if (t == nullptr) {
        const D3D12Image theirs = host.image(b.image);
        resource = theirs.resource;
        format = theirs.format;
    }
    const bool buffer = t != nullptr && t->shape == GpuShape::Buffer;
    const UINT stride = buffer ? t->stride : 0u;
    if (b.use == GpuUse::Read) {
        D3D12_SHADER_RESOURCE_VIEW_DESC d{};
        d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        d.Format = format;
        const UINT levels = b.levels == 0 ? UINT_MAX : b.levels;
        if (buffer) {
            d.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
            d.Format = stride == 0 ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_UNKNOWN;
            d.Buffer = {0, t->width / std::max(stride, 4u), stride, stride == 0 ? D3D12_BUFFER_SRV_FLAG_RAW : D3D12_BUFFER_SRV_FLAG_NONE};
        } else if (t != nullptr && t->shape == GpuShape::Cube) {
            d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
            d.TextureCube = {b.level, levels, 0.0f};
        } else if (t != nullptr && t->shape == GpuShape::Array) {
            d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            d.Texture2DArray = {b.level, levels, 0, t->layers, 0, 0.0f};
        } else {
            d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            d.Texture2D = {b.level, levels, 0, 0.0f};
        }
        device_->CreateShaderResourceView(resource, &d, at);
    } else {
        D3D12_UNORDERED_ACCESS_VIEW_DESC d{};
        d.Format = format;
        if (buffer) {
            d.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
            d.Format = DXGI_FORMAT_UNKNOWN;
            d.Buffer = {0, t->width / std::max(stride, 4u), stride, 0, D3D12_BUFFER_UAV_FLAG_NONE};
        } else {
            d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            d.Texture2D = {b.level, 0};
        }
        device_->CreateUnorderedAccessView(resource, nullptr, &d, at);
    }
}

void SkyPostD3D12::change(ID3D12GraphicsCommandList* list, const GpuPass& pass) const {
    std::vector<D3D12_RESOURCE_BARRIER> out;
    for (const GpuChange& c : pass.changes) {
        ID3D12Resource* resource = image(c.image);
        const GpuTarget& t = made_.at(c.image).target;
        const D3D12_RESOURCE_STATES from = state_of(c.from), to = state_of(c.to);
        D3D12_RESOURCE_BARRIER b{};
        if (from == to) {
            if (c.to != GpuState::Write) {
                continue;
            }
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            b.UAV.pResource = resource;
            out.push_back(b);
            continue;
        }
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
        if (c.level == kEveryLevel) {
            out.push_back(b);
        } else {
            for (UINT layer = 0; layer < t.layers; ++layer) {
                b.Transition.Subresource = c.level + layer * t.levels;
                out.push_back(b);
            }
        }
    }
    if (!out.empty()) {
        list->ResourceBarrier(static_cast<UINT>(out.size()), out.data());
    }
}

bool SkyPostD3D12::fill(ID3D12GraphicsCommandList* list, const GpuFill& f, D3D12Host& host) const {
    const Made& to = made_.at(f.image);
    if (to.target.shape == GpuShape::Buffer) {
        const D3D12Host::Room room = host.upload(f.bytes.size(), 16);
        if (room.cpu == nullptr) {
            return false;
        }
        std::memcpy(room.cpu, f.bytes.data(), f.bytes.size());
        list->CopyBufferRegion(to.resource.Get(), 0, room.resource, room.offset, f.bytes.size());
        return true;
    }
    const D3D12_RESOURCE_DESC desc = to.resource->GetDesc();
    const UINT which = f.level + f.layer * to.target.levels;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT foot{};
    UINT rows = 0;
    UINT64 row = 0, all = 0;
    device_->GetCopyableFootprints(&desc, which, 1, 0, &foot, &rows, &row, &all);
    const D3D12Host::Room room = host.upload(static_cast<std::size_t>(all), D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    if (room.cpu == nullptr) {
        return false;
    }
    for (UINT y = 0; y < rows; ++y) {
        std::memcpy(room.cpu + std::size_t{y} * foot.Footprint.RowPitch, f.bytes.data() + std::size_t{y} * f.row, static_cast<std::size_t>(row));
    }
    foot.Offset = room.offset;
    D3D12_TEXTURE_COPY_LOCATION from{room.resource, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}}, into{to.resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
    from.PlacedFootprint = foot;
    into.SubresourceIndex = which;
    list->CopyTextureRegion(&into, 0, 0, 0, &from, nullptr);
    return true;
}

void SkyPostD3D12::shadows(ID3D12GraphicsCommandList* list, const float4 (&clip)[4], GpuFormat format, D3D12Host& host) const {
    const D3D12Host::Scene scene = host.scene();
    list->SetGraphicsRootSignature(casts_.Get());
    list->SetGraphicsRootConstantBufferView(kCasterFrame, scene.frame);
    list->SetGraphicsRootShaderResourceView(kCasterItems, scene.items);
    for (UINT n = 0; n < scene.meshes.size(); ++n) {
        if (scene.meshes[n] != 0) {
            list->SetGraphicsRootShaderResourceView(kCasterMeshes + n, scene.meshes[n]);
        }
    }
    list->SetGraphicsRootDescriptorTable(kCasterTextures, scene.textures);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    GpuCasterDraw draw{{clip[0], clip[1], clip[2], clip[3]}, 0};
    ID3D12PipelineState* bound = nullptr;
    for (const GpuCaster& c : host.casters()) {
        if (c.triangles == 0 || !gpu_caster_in(clip, c)) {
            continue;
        }
        ID3D12PipelineState* pipeline = casters_[format == GpuFormat::D16 ? 1 : 0][c.holes ? 1 : 0].Get();
        if (pipeline != bound) {
            list->SetPipelineState(bound = pipeline);
        }
        draw.item = c.item;
        list->SetGraphicsRoot32BitConstants(kCasterDraw, sizeof draw / 4, &draw, 0);
        list->DrawInstanced(c.triangles * 3, 1, 0, 0);
    }
}

bool SkyPostD3D12::begin(const GpuPlan& plan, D3D12Host& host, std::string& why) {
    plan_ = nullptr;
    // Its images: those that stay stay, and what changed goes once the GPU is past it.
    for (auto at = made_.begin(); at != made_.end();) {
        const bool stays = std::find(plan.targets.begin(), plan.targets.end(), at->second.target) != plan.targets.end() &&
                           std::find(plan.fresh.begin(), plan.fresh.end(), at->first) == plan.fresh.end();
        if (!stays) {
            host.release(at->second.resource);
        }
        at = stays ? std::next(at) : made_.erase(at);
    }
    for (const GpuTarget& t : plan.targets) {
        if (!made_.contains(t.image) && !make(t, made_[t.image])) {
            why = std::string("no memory for the ") + gpu_image_name(t.image);
            made_.erase(t.image);
            return false;
        }
    }
    constants_ = host.upload(plan.constants.size(), D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
    if (constants_.cpu == nullptr) {
        why = "no memory for the passes' constants";
        return false;
    }
    std::memcpy(constants_.cpu, plan.constants.data(), plan.constants.size());
    plan_ = &plan;
    at_ = 0;
    return true;
}

bool SkyPostD3D12::next(ID3D12GraphicsCommandList* list, D3D12Host& host, const GpuPass*& step, std::string& why) {
    step = nullptr;
    if (plan_ == nullptr) {
        why = "no list was begun";
        return false;
    }
    const GpuPlan& plan = *plan_;
    while (at_ < plan.passes.size()) {
        const GpuPass& p = plan.passes[at_++];
        change(list, p);
        if (p.work == GpuWork::Renderer) {
            step = &p;
            return true;
        }
        host.mark(list, p.part, false);
        switch (p.work) {
            case GpuWork::Fill:
                if (!fill(list, plan.fills[p.index], host)) {
                    why = std::string("no memory to fill the ") + gpu_image_name(p.image);
                    return false;
                }
                break;
            case GpuWork::Clear: {
                const std::vector<std::byte> zeros(made_.at(p.image).target.width);
                if (!fill(list, {p.image, 0, 0, 0, zeros}, host)) {
                    why = std::string("no memory to clear the ") + gpu_image_name(p.image);
                    return false;
                }
                break;
            }
            case GpuWork::SunMap:
            case GpuWork::LampFace: {
                const bool sun = p.work == GpuWork::SunMap;
                D3D12_CPU_DESCRIPTOR_HANDLE to = depths_->GetCPUDescriptorHandleForHeapStart();
                to.ptr += SIZE_T{sun ? plan.enhanced.sun[p.index].map : kPbrSunMaps} * depth_step_;
                UINT x = 0, y = 0, side = made_.at(p.image).target.width;
                if (!sun) {
                    const LampDraw& d = plan.enhanced.faces[p.index];
                    x = d.x, y = d.y, side = d.side;
                }
                const D3D12_RECT square{static_cast<LONG>(x), static_cast<LONG>(y), static_cast<LONG>(x + side), static_cast<LONG>(y + side)};
                const D3D12_VIEWPORT port{static_cast<float>(x), static_cast<float>(y), static_cast<float>(side), static_cast<float>(side), 0.0f, 1.0f};
                list->OMSetRenderTargets(0, nullptr, FALSE, &to);
                list->ClearDepthStencilView(to, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 1, &square);
                list->RSSetViewports(1, &port);
                list->RSSetScissorRects(1, &square);
                shadows(list, sun ? plan.enhanced.sun[p.index].clip : plan.enhanced.faces[p.index].clip, made_.at(p.image).target.format, host);
                break;
            }
            case GpuWork::Renderer: break;
            case GpuWork::Compute: {
                const std::uint32_t count = p.scene ? kSceneViews : kPlainViews;
                const D3D12Host::Views views = host.views(count);
                list->SetComputeRootSignature(p.scene ? scene_.Get() : plain_.Get());
                list->SetPipelineState(programs_.find(std::pair<std::string, std::string>(p.file, p.entry))->second.Get());
                for (std::uint32_t n = 0; n < count; ++n) {
                    // A register the program has not is a view of nothing.
                    const bool writes = n >= count - (p.scene ? kSceneWrites : kPlainWrites);
                    const D3D12_CPU_DESCRIPTOR_HANDLE at{views.cpu.ptr + SIZE_T{n} * step_};
                    if (writes) {
                        const D3D12_UNORDERED_ACCESS_VIEW_DESC d{DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_UAV_DIMENSION_TEXTURE2D, {}};
                        device_->CreateUnorderedAccessView(nullptr, nullptr, &d, at);
                    } else {
                        const D3D12_SHADER_RESOURCE_VIEW_DESC d{DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_SRV_DIMENSION_TEXTURE2D, D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING, {}};
                        device_->CreateShaderResourceView(nullptr, &d, at);
                    }
                }
                for (const GpuBind& b : p.binds) {
                    if (b.use == GpuUse::Constants) {
                        list->SetComputeRootConstantBufferView(b.number == 0 ? UINT{kFrameWords} : UINT{kPassWords}, constants_.gpu + b.at);
                    } else if (b.use != GpuUse::Sampler) {
                        view({views.cpu.ptr + SIZE_T{slot_of(b, p.scene)} * step_}, b, host);
                    }
                }
                list->SetComputeRootDescriptorTable(p.scene ? UINT{kSceneTable} : UINT{kPlainTable}, views.gpu);
                if (p.scene) {
                    const D3D12Host::Scene scene = host.scene();
                    list->SetComputeRootConstantBufferView(kSceneFrame, scene.frame);
                    list->SetComputeRootShaderResourceView(kSceneItems, scene.items);
                    for (UINT n = 0; n < scene.meshes.size(); ++n) {
                        if (scene.meshes[n] != 0) {
                            list->SetComputeRootShaderResourceView(kSceneMeshes + n, scene.meshes[n]);
                        }
                    }
                    list->SetComputeRootDescriptorTable(kSceneTextures, scene.textures);
                }
                list->Dispatch(p.groups[0], p.groups[1], p.groups[2]);
                break;
            }
        }
        host.mark(list, p.part, true);
    }
    plan_ = nullptr;
    return true;
}

}  // namespace galaxy::pbr
