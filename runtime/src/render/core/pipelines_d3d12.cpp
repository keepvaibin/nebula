// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "render/core/pipelines.h"

#include "render/core/fade_stencil.h"
#include "render/core/pipeline_cache_file.h"
#include "render/core/present_gate.h"
#include "render/core/utility_pipeline_d3d12.h"
#include "galaxy/benchmark.h"
#include "galaxy/render/program_table.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/renderer_d3d12.h"

#include <chrono>
#include <nebula_model.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <shared_mutex>
#include <system_error>
#include <type_traits>
#include <vector>

namespace galaxy::render::core {
namespace {

// The cache file: a header (pipeline_cache_file.h: the adapter's vendor, device, revision and driver version, and the size and
// hash of the library blob), then the blob. A file whose header or hash does not fit is never handed to the runtime. The runtime
// itself also refuses a blob from another driver version or adapter (D3D12_ERROR_DRIVER_VERSION_MISMATCH,
// D3D12_ERROR_ADAPTER_NOT_FOUND) and the cache starts empty; the file's name carries the adapter's identity, so two cards do not
// take turns replacing one file.
std::uint64_t blob_hash(const void* data, std::size_t size) noexcept {
    return cache_bytes_hash(data, size);
}

using Microsoft::WRL::ComPtr;

ComPtr<IDXGIAdapter1> adapter_of(ID3D12Device* device) {
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter1> adapter;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        (void)factory->EnumAdapterByLuid(device->GetAdapterLuid(), IID_PPV_ARGS(&adapter));
    }
    return adapter;
}

// What the cache is good for: the adapter's vendor, device and revision and its user-mode driver's version.
D3d12CacheIdentity adapter_identity(gpu::Device* device) {
    const ComPtr<IDXGIAdapter1> adapter = adapter_of(device);
    DXGI_ADAPTER_DESC1 desc{};
    LARGE_INTEGER driver{};
    if (adapter == nullptr || FAILED(adapter->GetDesc1(&desc)) || FAILED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driver))) {
        return {};
    }
    D3d12CacheIdentity identity;
    identity.known = true;
    identity.vendor_id = desc.VendorId;
    identity.device_id = desc.DeviceId;
    identity.revision = desc.Revision;
    identity.driver_version = static_cast<std::uint64_t>(driver.QuadPart);
    return identity;
}

// The driver's compiled pipelines, kept between runs. A blob from another driver or device fails to open and starts over.
struct DriverCache {
    Microsoft::WRL::ComPtr<ID3D12PipelineLibrary> library;
    std::vector<char> blob;  // the library reads it for as long as it lives
    std::filesystem::path file;
    D3d12CacheIdentity identity;
    // The device the library was made on (a device child holds its device, so no other device takes this address while the
    // library lives).
    gpu::Device* device = nullptr;
    std::mutex lock;
    // The library itself: loads hold it shared, so they run side by side; StorePipeline, GetSerializedSize, Serialize and
    // the release hold it alone. Taken after a name's stripe and before `lock`.
    std::shared_mutex use;
    bool opened = false;
    bool changed = false;
    std::uint64_t accepted = 0u;  // the hash of the data the library was made from at the start (0: none, or refused)
    std::uint64_t on_disk = 0u;   // the hash of the data the file holds; kept when the cache is released
    bool stale = false;           // the last write failed: the file lacks pipelines the library has
};
DriverCache gCache;
// The library synchronizes itself except when two threads load the same pipeline, which can change that pipeline's state
// in it unsafely (CreatePipelineLibrary, Thread Safety). A draw can ask for a pipeline while a worker loads its prepared
// job, and two ids with one description share a name, so a name's load and store hold its hash's stripe; other names
// load side by side, and a miss compiles outside the stripe (a duplicate store of one name fails harmlessly).
// A store or a serialization running beside other names' loads crashed inside one driver's library (an access violation
// in StorePipeline while other workers loaded, on a cold start), so those take the library alone (DriverCache::use) and
// loads share it.
std::array<std::mutex, 256> gNameLocks;

ID3D12PipelineLibrary* driver_cache(gpu::Device* device) {
    std::lock_guard guard(gCache.lock);
    if (gCache.opened) {
        return gCache.library.Get();
    }
    gCache.opened = true;
    gCache.device = device;
    Microsoft::WRL::ComPtr<ID3D12Device1> device1;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&device1)))) {
        return nullptr;
    }
    gCache.identity = adapter_identity(device);
    gCache.file = shader_cache_directory() / d3d12_cache_file_name(gCache.identity);
    std::uint64_t file_hash = 0u;
    if (std::ifstream in(gCache.file, std::ios::binary | std::ios::ate); in) {
        std::vector<char> file(static_cast<std::size_t>(in.tellg()));
        in.seekg(0);
        in.read(file.data(), static_cast<std::streamsize>(file.size()));
        gCache.blob = unwrap_d3d12_cache(gCache.identity, file);
        if (!gCache.blob.empty()) {
            D3d12CacheHeader header{};  // unwrap checked it: its hash is the blob's
            std::memcpy(&header, file.data(), sizeof(header));
            file_hash = header.hash;
        }
    }
    gCache.on_disk = file_hash;
    gCache.stale = false;
    gCache.accepted = 0u;
    if (gCache.blob.empty() || FAILED(device1->CreatePipelineLibrary(gCache.blob.data(), gCache.blob.size(), IID_PPV_ARGS(&gCache.library)))) {
        gCache.blob.clear();
        if (FAILED(device1->CreatePipelineLibrary(nullptr, 0u, IID_PPV_ARGS(&gCache.library)))) {
            gCache.library.Reset();
        }
    } else {
        gCache.accepted = file_hash;
    }
    return gCache.library.Get();
}

// Serializing needs no name lock (only loads of one name do), but it takes the library alone: loads and stores wait for
// the copy, and the file is written after; one writer at a time.
std::size_t write_driver_cache() noexcept {
    static std::mutex writing;
    std::lock_guard one(writing);
    const auto began = std::chrono::steady_clock::now();
    std::vector<char> bytes;
    std::filesystem::path file;
    {
        const std::unique_lock alone(gCache.use);
        std::lock_guard guard(gCache.lock);
        if (gCache.library == nullptr || !gCache.changed) {
            return 0u;
        }
        const std::size_t blob_size = gCache.library->GetSerializedSize();
        std::vector<char> blob(blob_size);
        if (blob_size == 0u || FAILED(gCache.library->Serialize(blob.data(), blob_size))) {
            gCache.stale = true;
            return 0u;
        }
        bytes = wrap_d3d12_cache(gCache.identity, blob.data(), blob.size());
        gCache.changed = false;
        file = gCache.file;
    }
    const auto taken = std::chrono::steady_clock::now();
    const bool replaced = replace_file(file, bytes.data(), bytes.size());
    const auto ms = [](auto from, auto to) { return static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(to - from).count()); };
    if (const auto done = std::chrono::steady_clock::now(); done - began > std::chrono::milliseconds(250)) {
        std::fprintf(stderr, "[pipelines] the cache took %lld ms out of the driver and %lld ms to the disk (%zu bytes)\n", ms(began, taken), ms(taken, done),
                     bytes.size());
    }
    if (!replaced) {
        std::lock_guard guard(gCache.lock);
        gCache.changed = true;
        gCache.stale = true;
        return 0u;
    }
    D3d12CacheHeader header{};
    std::memcpy(&header, bytes.data(), sizeof(header));
    std::lock_guard guard(gCache.lock);
    gCache.on_disk = header.hash;
    gCache.stale = false;
    return bytes.size();
}

void release_driver_cache() noexcept {
    write_driver_cache();
    const std::unique_lock alone(gCache.use);
    std::lock_guard guard(gCache.lock);
    gCache.library.Reset();
    gCache.blob.clear();
    gCache.device = nullptr;
    gCache.opened = false;
    gCache.changed = false;
}

// The second device (utility_pipeline_d3d12.h) hangs on the presenting one, a root signature's serialized form and its twin
// there on it: they go with the objects they serve, a lost device's too.
constexpr GUID kRootBlob = {0x5d1c8a52, 0x3f0b, 0x4c61, {0x9b, 0x7e, 0x21, 0x4a, 0x6f, 0x0c, 0x5e, 0x02}};
constexpr GUID kCompileDevice = {0x5d1c8a52, 0x3f0b, 0x4c61, {0x9b, 0x7e, 0x21, 0x4a, 0x6f, 0x0c, 0x5e, 0x03}};
constexpr GUID kCompileRoot = {0x5d1c8a52, 0x3f0b, 0x4c61, {0x9b, 0x7e, 0x21, 0x4a, 0x6f, 0x0c, 0x5e, 0x04}};

template <typename T>
ComPtr<T> held_by(ID3D12Object* object, const GUID& name) {
    ComPtr<T> held;
    UINT size = sizeof(T*);
    (void)object->GetPrivateData(name, &size, held.GetAddressOf());
    return held;
}

// The serialized form make_root_signature kept on `root`; empty for any other.
std::vector<char> root_blob(ID3D12RootSignature* root) {
    UINT size = 0u;
    (void)root->GetPrivateData(kRootBlob, &size, nullptr);
    std::vector<char> blob(size);
    (void)root->GetPrivateData(kRootBlob, &size, blob.data());
    return blob;
}

// `root` on the second device, made with it at the first compile; null without what they need.
ComPtr<ID3D12RootSignature> compile_root(ID3D12Device* device, ID3D12RootSignature* root) {
    static std::mutex making;
    const std::lock_guard one(making);
    ComPtr<ID3D12RootSignature> twin = held_by<ID3D12RootSignature>(root, kCompileRoot);
    const std::vector<char> blob = twin != nullptr ? std::vector<char>{} : root_blob(root);
    if (blob.empty()) {
        return twin;
    }
    ComPtr<ID3D12Device> second = held_by<ID3D12Device>(device, kCompileDevice);
    if (second == nullptr) {
        const auto factory = held_by<ID3D12DeviceFactory>(device, kDeviceFactory);
        const ComPtr<IDXGIAdapter1> adapter = adapter_of(device);
        if (factory == nullptr || adapter == nullptr ||
            FAILED(factory->CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&second))) ||
            FAILED(device->SetPrivateDataInterface(kCompileDevice, second.Get()))) {
            return nullptr;
        }
        std::fprintf(stderr, "[pipelines] what no cache holds is compiled on a second device: no Present waits for it\n");
    }
    if (SUCCEEDED(second->CreateRootSignature(0u, blob.data(), blob.size(), IID_PPV_ARGS(&twin)))) {
        (void)root->SetPrivateDataInterface(kCompileRoot, twin.Get());
    }
    return twin;
}

HRESULT create_on(ID3D12Device* device, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, ID3D12PipelineState** out) {
    return device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(out));
}
HRESULT create_on(ID3D12Device* device, const D3D12_COMPUTE_PIPELINE_STATE_DESC& desc, ID3D12PipelineState** out) {
    return device->CreateComputePipelineState(&desc, IID_PPV_ARGS(out));
}

template <typename Desc>
HRESULT compile_new(ID3D12Device* device, Desc desc, ID3D12PipelineState** out) {
    ComPtr<ID3DBlob> made;
    if (const ComPtr<ID3D12RootSignature> twin = compile_root(device, desc.pRootSignature); twin != nullptr) {
        Desc there = desc;
        there.pRootSignature = twin.Get();
        ComPtr<ID3D12Device> second;
        ComPtr<ID3D12PipelineState> compiled;
        if (SUCCEEDED(twin->GetDevice(IID_PPV_ARGS(&second))) && SUCCEEDED(create_on(second.Get(), there, compiled.GetAddressOf())) &&
            SUCCEEDED(compiled->GetCachedBlob(&made))) {
            desc.CachedPSO = {made->GetBufferPointer(), made->GetBufferSize()};
        }
    }
    const CreationScope gate;
    HRESULT hr = create_on(device, desc, out);
    if (FAILED(hr) && made != nullptr) {
        desc.CachedPSO = {};  // the driver would not take its own blob back
        hr = create_on(device, desc, out);
    }
    return hr;
}

// A pipeline's key in the library: every field of its description and of its inputs, and the programs' bytes, so a program
// cooked again under the same id gets a name of its own (a stored name is never replaced).
std::uint64_t cache_hash(const PipelineEntry& entry, unsigned program, unsigned variant, unsigned aux, const ProgramBytes& vs,
                         const ProgramBytes& ps) noexcept {
    std::uint64_t hash = 14695981039346656037ull;
    const auto mix_bytes = [&hash](const void* data, std::size_t size) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < size; ++i) {
            hash = (hash ^ bytes[i]) * 1099511628211ull;
        }
    };
    const NebulaPipelineDesc& desc = entry.desc;
    mix_bytes(&desc.vertex, sizeof(desc.vertex));
    mix_bytes(&desc.pixel, sizeof(desc.pixel));
    mix_bytes(&desc.state, sizeof(desc.state));
    mix_bytes(&desc.input_count, sizeof(desc.input_count));
    mix_bytes(&desc.position_stride, sizeof(desc.position_stride));
    for (const NebulaLayoutInput& input : entry.inputs) {
        mix_bytes(&input.semantic, sizeof(input.semantic));
        mix_bytes(&input.stream, sizeof(input.stream));
        mix_bytes(&input.format, sizeof(input.format));
        mix_bytes(&input.offset, sizeof(input.offset));
        mix_bytes(&input.stride, sizeof(input.stride));
    }
    for (const unsigned value : {program, variant, aux}) {
        hash = (hash ^ value) * 1099511628211ull;
    }
    // A model's program with the written shaders' bit in its hash was laid out as one of theirs: inputs it never read. A library from
    // before holds it so, refuses the shorter layout under that name and keeps the name; it would be compiled at every start.
    if (desc.vertex >> 63u != 0u && !program_written(desc.vertex)) {
        hash = (hash ^ 1u) * 1099511628211ull;
    }
    for (const ProgramBytes* bytes : {&vs, &ps}) {
        hash = (hash ^ blob_hash(bytes->data, bytes->size)) * 1099511628211ull;
    }
    return hash;
}

std::array<wchar_t, 40> cache_name(std::uint64_t hash) noexcept {
    std::array<wchar_t, 40> name{};
    std::swprintf(name.data(), name.size(), L"%016llx", static_cast<unsigned long long>(hash));
    return name;
}

D3D12_BLEND blend_factor(std::uint32_t f) noexcept {
    switch (f) {
    case NEBULA_FACTOR_ZERO: return D3D12_BLEND_ZERO;
    case NEBULA_FACTOR_SRC_COLOR: return D3D12_BLEND_SRC_COLOR;
    case NEBULA_FACTOR_INV_SRC_COLOR: return D3D12_BLEND_INV_SRC_COLOR;
    case NEBULA_FACTOR_SRC_ALPHA: return D3D12_BLEND_SRC_ALPHA;
    case NEBULA_FACTOR_INV_SRC_ALPHA: return D3D12_BLEND_INV_SRC_ALPHA;
    case NEBULA_FACTOR_DST_ALPHA: return D3D12_BLEND_DEST_ALPHA;
    case NEBULA_FACTOR_INV_DST_ALPHA: return D3D12_BLEND_INV_DEST_ALPHA;
    case NEBULA_FACTOR_DST_COLOR: return D3D12_BLEND_DEST_COLOR;
    case NEBULA_FACTOR_INV_DST_COLOR: return D3D12_BLEND_INV_DEST_COLOR;
    default: return D3D12_BLEND_ONE;
    }
}

// Colour factors are invalid on the alpha channel.
D3D12_BLEND alpha_factor(D3D12_BLEND b) noexcept {
    switch (b) {
    case D3D12_BLEND_SRC_COLOR: return D3D12_BLEND_SRC_ALPHA;
    case D3D12_BLEND_INV_SRC_COLOR: return D3D12_BLEND_INV_SRC_ALPHA;
    case D3D12_BLEND_DEST_COLOR: return D3D12_BLEND_DEST_ALPHA;
    case D3D12_BLEND_INV_DEST_COLOR: return D3D12_BLEND_INV_DEST_ALPHA;
    default: return b;
    }
}

// A pipeline's input elements, as many as its inputs and its program name; the device's own ceiling is checked where the
// layout is made.
struct InputList {
    std::vector<D3D12_INPUT_ELEMENT_DESC> elements;
    void add(const char* name, UINT index, DXGI_FORMAT format, UINT slot, UINT offset) {
        elements.push_back({name, index, format, slot, offset, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u});
    }
    [[nodiscard]] bool has(const char* name, UINT index) const noexcept {
        for (const D3D12_INPUT_ELEMENT_DESC& element : elements) {
            if (element.SemanticIndex == index && std::strcmp(element.SemanticName, name) == 0) {
                return true;
            }
        }
        return false;
    }
};

DXGI_FORMAT input_format(std::uint32_t format) noexcept {
    switch (format) {
    case 0: return DXGI_FORMAT_R32G32B32_FLOAT;
    case 1: return DXGI_FORMAT_R32G32_FLOAT;
    case 2: return DXGI_FORMAT_R8G8B8A8_UNORM;
    default: return DXGI_FORMAT_R32_UINT;
    }
}

void fill_inputs(const PipelineEntry& entry, bool motion, InputList& list) {
    const NebulaPipelineDesc& desc = entry.desc;
    const bool site = program_written(desc.vertex);
    const bool wide = site && (desc.vertex & 1u) != 0u;
    list.add("POSITION", 0u, DXGI_FORMAT_R32G32B32_FLOAT, gpu::kStreamPosition, 0u);
    if (desc.position_stride == 0u) {
        list.add("BLENDINDICES", 0u, DXGI_FORMAT_R32_UINT, gpu::kStreamMatrix, 0u);
    }
    if (site && motion) {
        list.add("POSITION", 1u, DXGI_FORMAT_R32G32B32_FLOAT, gpu::kStreamBefore, 0u);
    }
    for (const NebulaLayoutInput& input : entry.inputs) {
        const UINT slot = input.stream == NEBULA_STREAM_ZERO ? UINT{gpu::kStreamZero} : UINT{input.stream};
        if (slot >= gpu::kStreamCount) {
            continue;  // no such buffer slot: the input is left out
        }
        const DXGI_FORMAT format = input_format(input.format);
        switch (input.semantic) {
        case NEBULA_INPUT_NORMAL: list.add("NORMAL", 0u, format, slot, input.offset); break;
        case NEBULA_INPUT_COLOR0: list.add("COLOR", 0u, format, slot, input.offset); break;
        case NEBULA_INPUT_COLOR1: list.add("COLOR", 1u, format, slot, input.offset); break;
        case NEBULA_INPUT_TANGENT: list.add("TANGENT", 0u, format, slot, input.offset); break;
        case NEBULA_INPUT_BINORMAL: list.add("BINORMAL", 0u, format, slot, input.offset); break;
        case NEBULA_INPUT_WIDEN: list.add("BLENDINDICES", 1u, format, slot, input.offset); break;
        case NEBULA_INPUT_MATRIX: list.add("BLENDINDICES", 0u, format, slot, input.offset); break;
        default:
            if (input.semantic >= NEBULA_INPUT_COORD0) {
                list.add("TEXCOORD", input.semantic - NEBULA_INPUT_COORD0, format, slot, input.offset);
            }
            break;
        }
    }
    const auto zero = [&](const char* name, UINT index, DXGI_FORMAT format) {
        if (!list.has(name, index)) {
            list.add(name, index, format, gpu::kStreamZero, 0u);
        }
    };
    // A ring's vertices name no matrix: every one is the item's first.
    zero("BLENDINDICES", 0u, DXGI_FORMAT_R32_UINT);
    if (!site) {
        return;
    }
    // A written shader's vertex declares everything: what this site doesn't send reads zero.
    zero("NORMAL", 0u, DXGI_FORMAT_R32G32B32_FLOAT);
    zero("TANGENT", 0u, DXGI_FORMAT_R32G32B32_FLOAT);
    if (wide) {
        zero("BLENDINDICES", 1u, DXGI_FORMAT_R32_UINT);
    }
    zero("BINORMAL", 0u, DXGI_FORMAT_R32G32B32_FLOAT);
    zero("COLOR", 0u, DXGI_FORMAT_R8G8B8A8_UNORM);
    zero("COLOR", 1u, DXGI_FORMAT_R8G8B8A8_UNORM);
    // The coordinates the written shader's vertex stage declares (its NATIVE_COORDS) beyond those sent.
    const UINT declared = program_coords(desc.vertex);
    for (UINT i = 0; i < declared; ++i) {
        zero("TEXCOORD", i, DXGI_FORMAT_R32G32_FLOAT);
    }
}

}  // namespace

gpu::Pipeline* Pipelines::build(const PipelineEntry& entry, unsigned variant, unsigned aux) {
    const NebulaPipelineDesc& desc = entry.desc;
    const unsigned samples_log2 = variant & kSceneVariantSamplesMask;
    const unsigned program = program_variant(desc.vertex, desc.pixel, aux,
        (desc.state & NEBULA_STATE_PIXEL_SHADING) != 0u ? 0u : samples_log2);
    const ProgramBytes vs = program_bytes(desc.vertex, program, false);
    const ProgramBytes ps = program_bytes(desc.pixel, program, true);
    if (vs.size == 0u || ps.size == 0u) {
        std::fprintf(stderr, "[pipelines] no program %llx %llx variant %u\n", static_cast<unsigned long long>(desc.vertex),
                     static_cast<unsigned long long>(desc.pixel), program);
        return nullptr;
    }
    const unsigned targets = aux;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = root_;
    pd.VS = {vs.data, vs.size};
    pd.PS = {ps.data, ps.size};
    InputList inputs;
    fill_inputs(entry, aux_motion_form(aux), inputs);
    if (inputs.elements.size() > D3D12_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT) {
        std::fprintf(stderr, "[pipelines] %zu vertex inputs: the device takes %u\n", inputs.elements.size(),
                     static_cast<unsigned>(D3D12_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT));
        return nullptr;
    }
    pd.InputLayout = {inputs.elements.data(), static_cast<UINT>(inputs.elements.size())};

    const std::uint32_t state = desc.state;
    const bool target = (variant & kSceneVariantTarget) != 0u;
    D3D12_RENDER_TARGET_BLEND_DESC& rt = pd.BlendState.RenderTarget[0];
    rt.RenderTargetWriteMask = static_cast<UINT8>(
        ((state & NEBULA_STATE_COLOR_WRITE) != 0u
             ? D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE
             : 0) |
        ((state & (NEBULA_STATE_ALPHA_WRITE | NEBULA_STATE_ALPHA_PASS)) != 0u && target ? D3D12_COLOR_WRITE_ENABLE_ALPHA : 0));
    const std::uint32_t op = state & 3u;
    if (op != NEBULA_BLEND_REPLACE) {
        rt.BlendEnable = TRUE;
        if (op == NEBULA_BLEND_SUBTRACT) {
            rt.SrcBlend = D3D12_BLEND_ONE;
            rt.DestBlend = D3D12_BLEND_ONE;
            rt.BlendOp = D3D12_BLEND_OP_REV_SUBTRACT;
        } else {
            rt.SrcBlend = blend_factor((state >> 2u) & 15u);
            rt.DestBlend = blend_factor((state >> 6u) & 15u);
            rt.BlendOp = D3D12_BLEND_OP_ADD;
            if (!target) {
                // No destination alpha in the scene: it reads as one.
                if (rt.SrcBlend == D3D12_BLEND_DEST_ALPHA) rt.SrcBlend = D3D12_BLEND_ONE;
                else if (rt.SrcBlend == D3D12_BLEND_INV_DEST_ALPHA) rt.SrcBlend = D3D12_BLEND_ZERO;
                if (rt.DestBlend == D3D12_BLEND_DEST_ALPHA) rt.DestBlend = D3D12_BLEND_ONE;
                else if (rt.DestBlend == D3D12_BLEND_INV_DEST_ALPHA) rt.DestBlend = D3D12_BLEND_ZERO;
            }
        }
        rt.SrcBlendAlpha = alpha_factor(rt.SrcBlend);
        rt.DestBlendAlpha = alpha_factor(rt.DestBlend);
        rt.BlendOpAlpha = rt.BlendOp;
    }

    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    // Culling all has no state: the walker draws nothing.
    switch ((state >> 15u) & 3u) {
    case NEBULA_CULL_BACK: pd.RasterizerState.CullMode = D3D12_CULL_MODE_BACK; break;
    case NEBULA_CULL_FRONT: pd.RasterizerState.CullMode = D3D12_CULL_MODE_FRONT; break;
    default: pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE; break;
    }
    pd.RasterizerState.FrontCounterClockwise = FALSE;
    pd.RasterizerState.DepthClipEnable = TRUE;

    // Depth is reversed: the game's less is greater.
    static constexpr D3D12_COMPARISON_FUNC kDepth[8] = {
        D3D12_COMPARISON_FUNC_NEVER,         D3D12_COMPARISON_FUNC_GREATER,   D3D12_COMPARISON_FUNC_EQUAL,
        D3D12_COMPARISON_FUNC_GREATER_EQUAL, D3D12_COMPARISON_FUNC_LESS,      D3D12_COMPARISON_FUNC_NOT_EQUAL,
        D3D12_COMPARISON_FUNC_LESS_EQUAL,    D3D12_COMPARISON_FUNC_ALWAYS,
    };
    if ((state & (1u << 10u)) != 0u) {
        pd.DepthStencilState.DepthEnable = TRUE;
        pd.DepthStencilState.DepthFunc = kDepth[(state >> 11u) & 7u];
        pd.DepthStencilState.DepthWriteMask = (state & (1u << 14u)) != 0u ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
    }
    // The game's stencil in its four bits, a fading draw's test or the fade pattern's write (core/fade_stencil.h); the
    // reference is the list's (gpu::Encoder::set_stencil_reference).
    if (const core::StencilState stencil = core::stencil_state(state); stencil.enabled) {
        static constexpr D3D12_COMPARISON_FUNC kCompare[5] = {D3D12_COMPARISON_FUNC_ALWAYS, D3D12_COMPARISON_FUNC_EQUAL,
                                                              D3D12_COMPARISON_FUNC_NOT_EQUAL, D3D12_COMPARISON_FUNC_GREATER,
                                                              D3D12_COMPARISON_FUNC_LESS_EQUAL};
        static constexpr D3D12_STENCIL_OP kOp[7] = {D3D12_STENCIL_OP_KEEP,    D3D12_STENCIL_OP_INCR_SAT, D3D12_STENCIL_OP_DECR_SAT,
                                                    D3D12_STENCIL_OP_ZERO,    D3D12_STENCIL_OP_REPLACE,  D3D12_STENCIL_OP_INCR,
                                                    D3D12_STENCIL_OP_DECR};
        pd.DepthStencilState.StencilEnable = TRUE;
        pd.DepthStencilState.StencilReadMask = stencil.compare_mask;
        pd.DepthStencilState.StencilWriteMask = stencil.write_mask;
        const auto face = [](const core::StencilFace& side) {
            D3D12_DEPTH_STENCILOP_DESC f{};
            f.StencilFailOp = D3D12_STENCIL_OP_KEEP;
            f.StencilDepthFailOp = D3D12_STENCIL_OP_KEEP;
            f.StencilPassOp = kOp[static_cast<unsigned>(side.pass)];
            f.StencilFunc = kCompare[static_cast<unsigned>(side.compare)];
            return f;
        };
        pd.DepthStencilState.FrontFace = face(stencil.front);
        pd.DepthStencilState.BackFace = face(stencil.back);
        // A clamped volume (NEBULA_STENCIL_VOLUME_CLAMPED): its depth clamped, never clipped (a back face past the far
        // plane still counts).
        if (stencil.depth_clamp) {
            pd.RasterizerState.DepthClipEnable = FALSE;
        }
    }

    pd.SampleMask = UINT_MAX;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1u;
    pd.RTVFormats[0] = target ? kTargetColorFormat : (variant & kSceneVariantHdr) != 0u ? kSceneHdrColorFormat : kSceneColorFormat;
    if (targets == 1u) {
        // The motion target written plain, whatever the colour's blend.
        pd.NumRenderTargets = 2u;
        pd.RTVFormats[1] = kMotionVectorFormat;
        pd.BlendState.IndependentBlendEnable = TRUE;
        pd.BlendState.RenderTarget[1] = D3D12_RENDER_TARGET_BLEND_DESC{};
        pd.BlendState.RenderTarget[1].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    } else if (targets == 4u) {
        // The motion pass's second target is bound and left as it is (the base program writes target 0 only).
        pd.NumRenderTargets = 2u;
        pd.RTVFormats[1] = kMotionVectorFormat;
        pd.BlendState.IndependentBlendEnable = TRUE;
        pd.BlendState.RenderTarget[1] = D3D12_RENDER_TARGET_BLEND_DESC{};
        pd.BlendState.RenderTarget[1].RenderTargetWriteMask = 0u;
    } else if (aux_vis(targets) || targets == kAuxFirstInterface) {
        // The motion pass with the visibility buffer beside it: 5 writes the motion and the word plain (a program without
        // a visibility form, a mod's built before it, leaves the word: vis_written), 6 leaves both as they are. 7, the
        // clear layer's first interface: the word alone (the colour and motion bound and left as they are).
        const bool vis_written = aux_vis_form(targets) && program == kProgramVis;
        if (targets == kAuxFirstInterface) {
            if (!vis_written) {
                return nullptr;  // no visibility form: the draw names nothing in the first interface
            }
            pd.BlendState.RenderTarget[0].RenderTargetWriteMask = 0u;
        }
        pd.NumRenderTargets = 3u;
        pd.RTVFormats[1] = kMotionVectorFormat;
        pd.RTVFormats[2] = kVisFormatD3D12;
        pd.BlendState.IndependentBlendEnable = TRUE;
        pd.BlendState.RenderTarget[1] = D3D12_RENDER_TARGET_BLEND_DESC{};
        pd.BlendState.RenderTarget[1].RenderTargetWriteMask = targets == 5u ? D3D12_COLOR_WRITE_ENABLE_ALL : 0u;
        pd.BlendState.RenderTarget[2] = D3D12_RENDER_TARGET_BLEND_DESC{};
        pd.BlendState.RenderTarget[2].RenderTargetWriteMask =
            vis_written ? static_cast<UINT8>(D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN) : 0u;
    } else if (targets == 2u || targets == 3u) {
        pd.NumRenderTargets = 2u;
        pd.RTVFormats[1] = kReactiveMaskFormat;
        pd.BlendState.IndependentBlendEnable = TRUE;
        D3D12_RENDER_TARGET_BLEND_DESC& mask = pd.BlendState.RenderTarget[1];
        mask.BlendEnable = TRUE;
        mask.SrcBlend = D3D12_BLEND_ONE;
        mask.DestBlend = D3D12_BLEND_ONE;
        mask.BlendOp = D3D12_BLEND_OP_MAX;
        mask.SrcBlendAlpha = D3D12_BLEND_ONE;
        mask.DestBlendAlpha = D3D12_BLEND_ONE;
        mask.BlendOpAlpha = D3D12_BLEND_OP_MAX;
        mask.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED;
        if (targets == 3u) {
            pd.NumRenderTargets = 4u;
            pd.RTVFormats[2] = kLayerFormat;
            pd.RTVFormats[3] = kLayerFormat;
            D3D12_RENDER_TARGET_BLEND_DESC& color = pd.BlendState.RenderTarget[2];
            color = rt;
            color.LogicOpEnable = FALSE;
            color.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
            D3D12_RENDER_TARGET_BLEND_DESC& through = pd.BlendState.RenderTarget[3];
            through = color;
            through.SrcBlend = D3D12_BLEND_ZERO;
            through.BlendOp = D3D12_BLEND_OP_ADD;
            through.DestBlend = rt.BlendOp == D3D12_BLEND_OP_ADD ? rt.DestBlend : D3D12_BLEND_ONE;
        }
    }
    pd.DSVFormat = kSceneDepthFormat;
    if (targets == kAuxFirstInterface) {
        // The first interface's own depth: the nearest water or glass draw stands (reversed: greater is nearer), whatever
        // the draw's own test, write or stencil (the scene's depth and stencil are not bound).
        pd.DSVFormat = kWaterDepthFormatD3D12;
        pd.DepthStencilState = D3D12_DEPTH_STENCIL_DESC{};
        pd.DepthStencilState.DepthEnable = TRUE;
        pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER;
        pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        pd.BlendState.RenderTarget[0].BlendEnable = FALSE;
        pd.BlendState.AlphaToCoverageEnable = FALSE;
        // Never cut by the near plane: with the eye less than it over the water, the surface before him was left out along a straight
        // line and the bottom stood there dry, up to the moment he went under.
        pd.RasterizerState.DepthClipEnable = FALSE;
    }
    pd.SampleDesc.Count = 1u << samples_log2;

    gpu::PipelineRef pipeline;
    const auto began = std::chrono::steady_clock::now();
    ID3D12PipelineLibrary* cache = driver_cache(device_);
    HRESULT hr = E_FAIL;
    if (cache != nullptr) {
        const std::uint64_t hash = cache_hash(entry, program, variant, aux, vs, ps);
        const std::array<wchar_t, 40> name = cache_name(hash);
        std::mutex& named = gNameLocks[hash % gNameLocks.size()];
        {
            const std::lock_guard held(named);
            const std::shared_lock shared(gCache.use);
            const CreationScope gate;
            hr = cache->LoadGraphicsPipeline(name.data(), &pd, IID_PPV_ARGS(&pipeline));
        }
        if (FAILED(hr)) {
            hr = compile_new(device_, pd, &pipeline);
            if (SUCCEEDED(hr)) {
                const std::lock_guard held(named);
                const std::unique_lock alone(gCache.use);
                const std::lock_guard guard(gCache.lock);
                gCache.changed = SUCCEEDED(cache->StorePipeline(name.data(), pipeline.Get())) || gCache.changed;
            }
        }
    } else {
        hr = compile_new(device_, pd, &pipeline);
    }
    if (FAILED(hr)) {
        if (hr == E_OUTOFMEMORY) {
            note_pipeline_out_of_memory();
        } else if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG) {
            note_pipeline_device_lost();
        }
        std::fprintf(stderr, "[pipelines] create failed %08lx: %llx %llx state %08x variant %u aux %u\n", static_cast<unsigned long>(hr),
                     static_cast<unsigned long long>(desc.vertex), static_cast<unsigned long long>(desc.pixel), state, variant, aux);
        return nullptr;
    }
    char name[64];
    std::snprintf(name, sizeof(name), "draw %llx %llx %08x", static_cast<unsigned long long>(desc.vertex),
                  static_cast<unsigned long long>(desc.pixel), state);
    galaxy::bench::note_pipeline(name, galaxy::bench::PipelineSet::Raster, began, true);
    gpu::Pipeline* raw = pipeline.Get();
    std::lock_guard guard(lock_);
    owned_.push_back(std::move(pipeline));
    return raw;
}

// Direct3D 12 has no library parts to link: its draws wait for the whole pipeline, and ID3D12PipelineLibrary (the driver cache
// loaded at start) makes that a load, not a compile, for every pipeline a run has made before.
gpu::Pipeline* Pipelines::build_fast(const PipelineEntry&, unsigned, unsigned) {
    return nullptr;
}

void Pipelines::destroy_all() noexcept {
    const auto began = std::chrono::steady_clock::now();
    const std::size_t count = owned_.size();
    owned_.clear();
    const auto released = std::chrono::steady_clock::now();
    release_driver_cache();
    const auto ms = [](auto from, auto to) { return static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(to - from).count()); };
    if (const auto done = std::chrono::steady_clock::now(); done - began > std::chrono::milliseconds(250)) {
        std::fprintf(stderr, "[pipelines] the release of %zu pipelines took %lld ms, the cache %lld ms\n", count,
                     ms(began, released), ms(released, done));
    }
}

std::size_t Pipelines::save_cache() noexcept {
    return write_driver_cache();
}

bool Pipelines::cache_file_state(std::filesystem::path& file, std::uint64_t& accepted) {
    if (device_ == nullptr || driver_cache(device_) == nullptr) {
        return false;
    }
    std::lock_guard guard(gCache.lock);
    file = gCache.file;
    accepted = gCache.accepted;
    return true;
}

std::uint64_t Pipelines::cache_file_hash() noexcept {
    std::lock_guard guard(gCache.lock);
    return gCache.stale ? 0u : gCache.on_disk;
}

namespace {

// A utility pipeline's key: field by field (a description's padding never reaches it), the programs by their bytes'
// hash, the semantic names by their text.
struct UtilityHash {
    std::uint64_t value = 14695981039346656037ull;
    template <typename T>
    void add(const T& field) noexcept {
        static_assert(std::is_trivially_copyable_v<T> && std::has_unique_object_representations_v<T>);
        const auto* bytes = reinterpret_cast<const unsigned char*>(&field);
        for (std::size_t i = 0; i < sizeof(T); ++i) {
            value = (value ^ bytes[i]) * 1099511628211ull;
        }
    }
    void add(float field) noexcept {
        std::uint32_t bits = 0u;
        std::memcpy(&bits, &field, sizeof(bits));
        add(bits);
    }
    void add(const D3D12_SHADER_BYTECODE& program) noexcept {
        add(static_cast<std::uint64_t>(program.BytecodeLength));
        add(program.pShaderBytecode != nullptr ? blob_hash(program.pShaderBytecode, program.BytecodeLength) : 0u);
    }
    void add_text(const char* text) noexcept {
        const std::size_t length = text != nullptr ? std::strlen(text) : 0u;
        add(static_cast<std::uint64_t>(length));
        if (length > 0u) {
            add(blob_hash(text, length));
        }
    }
};

std::uint64_t utility_hash(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& d) noexcept {
    UtilityHash h;
    h.add(std::uint32_t{1u});  // graphics
    for (const D3D12_SHADER_BYTECODE* program : {&d.VS, &d.PS, &d.DS, &d.HS, &d.GS}) {
        h.add(*program);
    }
    h.add(d.StreamOutput.NumEntries);
    for (UINT i = 0; i < d.StreamOutput.NumEntries && d.StreamOutput.pSODeclaration != nullptr; ++i) {
        const D3D12_SO_DECLARATION_ENTRY& e = d.StreamOutput.pSODeclaration[i];
        h.add(e.Stream);
        h.add_text(e.SemanticName);
        h.add(e.SemanticIndex);
        h.add(e.StartComponent);
        h.add(e.ComponentCount);
        h.add(e.OutputSlot);
    }
    h.add(d.StreamOutput.NumStrides);
    for (UINT i = 0; i < d.StreamOutput.NumStrides && d.StreamOutput.pBufferStrides != nullptr; ++i) {
        h.add(d.StreamOutput.pBufferStrides[i]);
    }
    h.add(d.StreamOutput.RasterizedStream);
    h.add(d.BlendState.AlphaToCoverageEnable);
    h.add(d.BlendState.IndependentBlendEnable);
    for (const D3D12_RENDER_TARGET_BLEND_DESC& b : d.BlendState.RenderTarget) {
        h.add(b.BlendEnable);
        h.add(b.LogicOpEnable);
        h.add(b.SrcBlend);
        h.add(b.DestBlend);
        h.add(b.BlendOp);
        h.add(b.SrcBlendAlpha);
        h.add(b.DestBlendAlpha);
        h.add(b.BlendOpAlpha);
        h.add(b.LogicOp);
        h.add(b.RenderTargetWriteMask);
    }
    h.add(d.SampleMask);
    const D3D12_RASTERIZER_DESC& r = d.RasterizerState;
    h.add(r.FillMode);
    h.add(r.CullMode);
    h.add(r.FrontCounterClockwise);
    h.add(r.DepthBias);
    h.add(r.DepthBiasClamp);
    h.add(r.SlopeScaledDepthBias);
    h.add(r.DepthClipEnable);
    h.add(r.MultisampleEnable);
    h.add(r.AntialiasedLineEnable);
    h.add(r.ForcedSampleCount);
    h.add(r.ConservativeRaster);
    const D3D12_DEPTH_STENCIL_DESC& s = d.DepthStencilState;
    h.add(s.DepthEnable);
    h.add(s.DepthWriteMask);
    h.add(s.DepthFunc);
    h.add(s.StencilEnable);
    h.add(s.StencilReadMask);
    h.add(s.StencilWriteMask);
    for (const D3D12_DEPTH_STENCILOP_DESC* face : {&s.FrontFace, &s.BackFace}) {
        h.add(face->StencilFailOp);
        h.add(face->StencilDepthFailOp);
        h.add(face->StencilPassOp);
        h.add(face->StencilFunc);
    }
    h.add(d.InputLayout.NumElements);
    for (UINT i = 0; i < d.InputLayout.NumElements && d.InputLayout.pInputElementDescs != nullptr; ++i) {
        const D3D12_INPUT_ELEMENT_DESC& e = d.InputLayout.pInputElementDescs[i];
        h.add_text(e.SemanticName);
        h.add(e.SemanticIndex);
        h.add(e.Format);
        h.add(e.InputSlot);
        h.add(e.AlignedByteOffset);
        h.add(e.InputSlotClass);
        h.add(e.InstanceDataStepRate);
    }
    h.add(d.IBStripCutValue);
    h.add(d.PrimitiveTopologyType);
    h.add(d.NumRenderTargets);
    for (const DXGI_FORMAT format : d.RTVFormats) {
        h.add(format);
    }
    h.add(d.DSVFormat);
    h.add(d.SampleDesc.Count);
    h.add(d.SampleDesc.Quality);
    h.add(d.NodeMask);
    h.add(d.Flags);
    return h.value;
}

std::uint64_t utility_hash(const D3D12_COMPUTE_PIPELINE_STATE_DESC& d) noexcept {
    UtilityHash h;
    h.add(std::uint32_t{2u});  // compute
    h.add(d.CS);
    h.add(d.NodeMask);
    h.add(d.Flags);
    return h.value;
}

std::atomic<std::uint64_t> gUtilityLoaded{0u};
std::atomic<std::uint64_t> gUtilityMade{0u};

template <typename Desc>
HRESULT utility_through_cache(ID3D12Device* device, const Desc& desc, ID3D12PipelineState** out) {
    const auto create = [&] {
        const HRESULT made = compile_new(device, desc, out);
        if (SUCCEEDED(made)) {
            gUtilityMade.fetch_add(1u, std::memory_order_relaxed);
        }
        return made;
    };
    if (device == nullptr || out == nullptr) {
        return E_INVALIDARG;
    }
    ID3D12PipelineLibrary* cache = driver_cache(device);
    {
        // A library serves the device it was made on only (another device's pipelines are made, not stored).
        const std::lock_guard guard(gCache.lock);
        if (gCache.device != device) {
            cache = nullptr;
        }
    }
    if (cache == nullptr) {
        return create();
    }
    std::uint64_t hash = utility_hash(desc);
    if (const std::vector<char> root = root_blob(desc.pRootSignature); !root.empty()) {
        hash = (hash ^ blob_hash(root.data(), root.size())) * 1099511628211ull;
    }
    // 'u' and the hash: never one of the game's names (cache_name, the hash alone).
    std::array<wchar_t, 40> name{};
    std::swprintf(name.data(), name.size(), L"u%016llx", static_cast<unsigned long long>(hash));
    std::mutex& named = gNameLocks[hash % gNameLocks.size()];
    HRESULT hr = E_FAIL;
    {
        const std::lock_guard held(named);
        const std::shared_lock shared(gCache.use);
        const CreationScope gate;
        if constexpr (std::is_same_v<Desc, D3D12_GRAPHICS_PIPELINE_STATE_DESC>) {
            hr = cache->LoadGraphicsPipeline(name.data(), &desc, IID_PPV_ARGS(out));
        } else {
            hr = cache->LoadComputePipeline(name.data(), &desc, IID_PPV_ARGS(out));
        }
    }
    if (SUCCEEDED(hr)) {
        gUtilityLoaded.fetch_add(1u, std::memory_order_relaxed);
        return hr;
    }
    hr = create();
    if (SUCCEEDED(hr)) {
        const std::lock_guard held(named);
        const std::unique_lock alone(gCache.use);
        const std::lock_guard guard(gCache.lock);
        gCache.changed = SUCCEEDED(cache->StorePipeline(name.data(), *out)) || gCache.changed;
    }
    return hr;
}

}  // namespace

HRESULT utility_pipeline(ID3D12Device* device, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc,
                         ID3D12PipelineState** out) {
    return utility_through_cache(device, desc, out);
}

HRESULT utility_pipeline(ID3D12Device* device, const D3D12_COMPUTE_PIPELINE_STATE_DESC& desc,
                         ID3D12PipelineState** out) {
    return utility_through_cache(device, desc, out);
}

HRESULT compile_pipeline(ID3D12Device* device, const D3D12_COMPUTE_PIPELINE_STATE_DESC& desc, ID3D12PipelineState** out) {
    return compile_new(device, desc, out);
}

HRESULT make_root_signature(ID3D12Device* device, const D3D12_ROOT_SIGNATURE_DESC& desc, ID3D12RootSignature** out) {
    if (desc.NumStaticSamplers != 0u) {
        return E_INVALIDARG;
    }
    ComPtr<ID3DBlob> blob, errors;
    HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors);
    if (SUCCEEDED(hr)) {
        hr = device->CreateRootSignature(0u, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(out));
    }
    return FAILED(hr) ? hr : (*out)->SetPrivateData(kRootBlob, static_cast<UINT>(blob->GetBufferSize()), blob->GetBufferPointer());
}

UtilityPipelineCounts utility_pipeline_counts() noexcept {
    return {gUtilityLoaded.load(std::memory_order_relaxed), gUtilityMade.load(std::memory_order_relaxed)};
}

}  // namespace galaxy::render::core
