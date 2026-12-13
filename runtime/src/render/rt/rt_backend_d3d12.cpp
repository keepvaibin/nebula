// SPDX-License-Identifier: GPL-3.0-only
// The tracer on Direct3D 12 (rt_backend.h): DXR 1.1, acceleration structures in pages and inline ray queries in compute
// shaders; DXR 1.2's opacity micromaps where the device has them (the Agility SDK's runtime, cmake/agility_sdk.cmake).
#include "galaxy/render/rt/rt_backend.h"

#include "galaxy/render/renderer_d3d12.h"
#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/rt/rt_shaders.h"
#include "render/barriers_d3d12.h"
#include "render/core/utility_pipeline_d3d12.h"

#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>

namespace galaxy::render::rt {

using Microsoft::WRL::ComPtr;

namespace {
// The passes' root parameters: the ones of rt_bindings.hlsli's first registers, then the four of the SHaRC cache.
constexpr unsigned kSharcParam = 12u + kPassMeshBuffers;
constexpr unsigned kRootParams = kSharcParam + 4u;
}  // namespace

bool shaders_load(gpu::Device* device) {
    const RtShaderBytes probe = rt_shader(RtShader::Probe);
    if (device == nullptr || probe.size == 0u) {
        std::fprintf(stderr, "[rt] shaders: none in this build\n");
        return false;
    }
    // rt_probe.hlsl: the scene at t0, its output at u0, its constants at b0, each a root descriptor.
    D3D12_ROOT_PARAMETER params[3]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = 3;
    desc.pParameters = params;
    ComPtr<ID3DBlob> blob, errors;
    ComPtr<ID3D12RootSignature> root;
    if (FAILED(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) ||
        FAILED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)))) {
        std::fprintf(stderr, "[rt] shaders: the root signature failed\n");
        return false;
    }
    D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline_desc{};
    pipeline_desc.pRootSignature = root.Get();
    pipeline_desc.CS = {probe.data, probe.size};
    ComPtr<ID3D12PipelineState> pipeline;
    const HRESULT made = device->CreateComputePipelineState(&pipeline_desc, IID_PPV_ARGS(&pipeline));
    if (FAILED(made)) {
        std::fprintf(stderr, "[rt] shaders: the driver refused the measuring pipeline (%08lx)\n", static_cast<unsigned long>(made));
        return false;
    }
    std::fprintf(stderr, "[rt] shaders: loaded (d3d12, %zu bytes)\n", probe.size);
    return true;
}

struct Backend::State {
    struct Page {
        ComPtr<ID3D12Resource> buffer;
        std::uint64_t bytes = 0u;
        std::uint64_t address = 0u;
    };
    ComPtr<ID3D12Device5> device;
    ComPtr<ID3D12GraphicsCommandList4> commands;
    std::vector<Page> pages;
    // Compacted sizes: the GPU writes them into `sizes`, which is copied whole into the frame slot's readback buffer.
    ComPtr<ID3D12Resource> sizes;
    ComPtr<ID3D12Resource> sizes_read[kFramesInFlight];
    const std::uint64_t* sizes_mapped[kFramesInFlight]{};
    unsigned frame_slot = 0u;
    bool asked = false;

    // Passes: one root signature for every pass (rt_bindings.hlsli), a pipeline a shader made at its first dispatch.
    struct Image {
        ComPtr<ID3D12Resource> texture;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        gpu::Use use = gpu::Use::ComputeRead;
        std::uint32_t depth = 1u;  // above 1: a volume
        bool prepared = false;     // put in its pass's use by prepare for this level: the dispatch changes nothing
    };
    std::vector<Image> images;
    DescriptorRing* descriptors = nullptr;
    ComPtr<ID3D12RootSignature> pass_root;
    ComPtr<ID3D12PipelineState> pipelines[static_cast<unsigned>(RtShader::Count)];
    bool refused[static_cast<unsigned>(RtShader::Count)]{};
    [[nodiscard]] bool make_pipeline(unsigned index);  // false: refused (remembered)
    // The start's pipelines, made on threads of their own (Backend::poll); `running`: all but the clear layer's made
    // (or all), note_backend_started called for it; `counted`: all made (Backend::clear_ready).
    RtMaking maker;
    bool counted = false;
    bool running = false;
    std::chrono::steady_clock::time_point making_since{};
    unsigned making_count = 0u, making_later = 0u;
    // Counters: the GPU adds to `counters`; `counters_zero` clears it; a frame slot's copy is read a frame later.
    ComPtr<ID3D12Resource> counters, counters_zero;
    ComPtr<ID3D12Resource> counters_read[kFramesInFlight];
    const std::uint32_t* counters_mapped[kFramesInFlight]{};
    bool counters_bound = false;
    unsigned counter_words = kCounters;  // cleared and copied: kCounterWords while the occluder bins count
    // The timed stretch (time_mark): two timestamps a frame slot, resolved into `times_read` (none: no measure).
    ComPtr<ID3D12QueryHeap> times;
    ComPtr<ID3D12Resource> times_read;
    const std::uint64_t* times_mapped = nullptr;
    bool timed[kFramesInFlight][kTimedStretches]{};
    double ms_per_tick = 0.0;  // the direct queue's timestamp frequency (0: none known)
    // prepare's UAV barriers (an image written again with no read between), kept so a frame allocates nothing new.
    std::vector<D3D12_RESOURCE_BARRIER> written_again;
    void forget_prepared() noexcept {
        for (Image& image : images) {
            image.prepared = false;
        }
    }
    // Buffers passes write and builds read.
    struct OwnBuffer {
        ComPtr<ID3D12Resource> buffer;
        bool for_builds = false;
        bool written = false;  // a pass wrote it as u10 or u11 since its last change of use
    };
    std::vector<OwnBuffer> buffers;
    // The upload copies of make_filled_buffer, each held until the frame that recorded its copy has finished (the frames
    // counted by Backend::frame).
    std::vector<std::pair<std::uint64_t, ComPtr<ID3D12Resource>>> uploads;
    std::uint64_t frames = 0u;
    // Opacity micromaps: the device has DXR 1.2 and takes the ray queries' opt-in (pipeline_flags).
    bool micromaps = false;
    D3D12_PIPELINE_STATE_FLAGS pipeline_flags = D3D12_PIPELINE_STATE_FLAG_NONE;
    // The device's adapter, for its memory budget (memory_budget), and the last answer, asked at most every 100 ms (as
    // the renderer's video_memory).
    ComPtr<IDXGIAdapter3> adapter;
    mutable std::uint64_t budget = 0u;
    mutable std::chrono::steady_clock::time_point budget_read{};

    void transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) const {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = resource;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = before;
        barrier.Transition.StateAfter = after;
        commands->ResourceBarrier(1, &barrier);
    }

    [[nodiscard]] bool make_passes();
    [[nodiscard]] std::uint64_t own_address(const TriangleInput& input) const {
        return input.own_buffer < buffers.size() && buffers[input.own_buffer].buffer != nullptr
                   ? buffers[input.own_buffer].buffer->GetGPUVirtualAddress()
                   : 0u;
    }
    [[nodiscard]] std::uint64_t micromap_indices(const TriangleInput& input) const {
        return input.micromap_buffer < buffers.size() && buffers[input.micromap_buffer].buffer != nullptr
                   ? buffers[input.micromap_buffer].buffer->GetGPUVirtualAddress() + input.micromap_indices
                   : 0u;
    }

    [[nodiscard]] ComPtr<ID3D12Resource> buffer(std::uint64_t bytes, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state,
                                                D3D12_RESOURCE_FLAGS flags, const wchar_t* name) const {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = heap;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = bytes;
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        rd.Flags = flags;
        ComPtr<ID3D12Resource> out;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, state, nullptr, IID_PPV_ARGS(&out)))) {
            return {};
        }
        out->SetName(name);
        return out;
    }
};

namespace {

// `own`: the address of the tracer's buffer the input names, or 0. With a micromap, `triangles` and `linkage` (the
// caller's, alive while the geometry is) carry the triangles and the micromap, its indices at `omm_indices`.
D3D12_RAYTRACING_GEOMETRY_DESC geometry_of(const TriangleInput& input, std::uint64_t own, D3D12_RAYTRACING_GEOMETRY_TRIANGLES_DESC& triangles,
                                           D3D12_RAYTRACING_GEOMETRY_OMM_LINKAGE_DESC& linkage, std::uint64_t omm_indices) {
    triangles = {};
    triangles.VertexBuffer.StartAddress = own + input.positions;
    triangles.VertexBuffer.StrideInBytes = input.position_stride;
    triangles.VertexCount = input.vertex_count;
    triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
    if (input.indices != 0u) {
        triangles.IndexBuffer = input.indices;
        triangles.IndexCount = input.index_count;
        triangles.IndexFormat = input.index_bytes == 2u ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
    }
    D3D12_RAYTRACING_GEOMETRY_DESC g{};
    // Opaque here; an instance whose material tests alpha says so itself. Where a micromap is linked, it decides each
    // triangle's parts instead (the flag stands where an instance turns micromaps off).
    g.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    if (input.micromap != 0u && omm_indices != 0u) {
        linkage = {};
        linkage.OpacityMicromapIndexBuffer.StartAddress = omm_indices;
        linkage.OpacityMicromapIndexBuffer.StrideInBytes = 4u;
        linkage.OpacityMicromapIndexFormat = DXGI_FORMAT_R32_UINT;
        linkage.OpacityMicromapArray = input.micromap;
        g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_OMM_TRIANGLES;
        g.OmmTriangles.pTriangles = &triangles;
        g.OmmTriangles.pOmmLinkage = &linkage;
    } else {
        g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        g.Triangles = triangles;
    }
    return g;
}

// A structure over a micromap lets its instances turn the micromap off (Scene's kInstanceNoMicromaps; undefined
// otherwise).
D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAGS flags_of(BuildKind kind, const TriangleInput& input) {
    return (kind == BuildKind::Static ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE |
                                            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_COMPACTION
                                      : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD |
                                            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE) |
           (input.micromap != 0u ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_DISABLE_OMMS
                                 : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_NONE);
}

// A micromap array of `input.triangles` micromaps of one level, four states (rt_backend.h MicromapInput); `at` the
// address of its buffer. The size query reads no GPU memory but the debug layer wants both addresses named.
D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS micromap_inputs(const MicromapInput& input, std::uint64_t at,
                                                                     D3D12_RAYTRACING_OPACITY_MICROMAP_HISTOGRAM_ENTRY& histogram,
                                                                     D3D12_RAYTRACING_OPACITY_MICROMAP_ARRAY_DESC& array) {
    histogram = {input.triangles, input.level, D3D12_RAYTRACING_OPACITY_MICROMAP_FORMAT_OC1_4_STATE};
    array = {};
    array.NumOmmHistogramEntries = 1u;
    array.pOmmHistogram = &histogram;
    array.InputBuffer = at;
    array.PerOmmDescs.StartAddress = at + input.triangles_at;
    array.PerOmmDescs.StrideInBytes = 8u;
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs{};
    inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_OPACITY_MICROMAP_ARRAY;
    inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    inputs.NumDescs = 1u;
    inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    inputs.pOpacityMicromapArrayDesc = &array;
    return inputs;
}

}  // namespace

Backend::Backend() = default;

Backend::~Backend() { stop(); }

bool Backend::started() const noexcept { return state_ != nullptr; }

bool Backend::failed() const noexcept { return state_ != nullptr && state_->maker.result() < 0; }

bool Backend::poll() noexcept {
    if (state_ == nullptr || state_->counted || state_->running) {
        return state_ != nullptr;
    }
    if (state_->maker.result() > 0) {
        return clear_ready();  // every one made
    }
    if (!state_->maker.core_made()) {
        return false;  // still making, or refused (failed)
    }
    // Every pass but the clear layer's made (RtMaking::core_made): the tracer runs, the clear layer the raster's until
    // clear_ready finds its passes made too (a cold driver cache: transmit's compile some 20 s, RTQA-051).
    std::fprintf(stderr, "[rt] passes: the start's made in %.1f ms but the clear layer's: the tracer runs, water, glass and crystals "
                 "the raster's until they are made\n",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - state_->making_since).count());
    state_->running = true;
    note_backend_started();
    return true;
}

bool Backend::clear_ready() noexcept {
    if (state_ == nullptr || state_->counted) {
        return state_ != nullptr;
    }
    if (state_->maker.result() <= 0) {
        return false;  // still making, or refused (failed)
    }
    state_->maker.wait();
    std::fprintf(stderr, "[rt] passes: %u pipelines made after the start in %.1f ms, %u at their first use\n", state_->making_count,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - state_->making_since).count(),
                 state_->making_later);
    state_->counted = true;
    if (!state_->running) {
        note_backend_started();
    }
    state_->running = true;
    return true;
}

void Backend::wait() noexcept {
    if (state_ != nullptr) {
        state_->maker.wait();
    }
}

bool Backend::State::make_pipeline(unsigned index) {
    if (refused[index]) {
        return false;
    }
    const RtShaderBytes code = rt_shader(static_cast<RtShader>(index));
    D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = pass_root.Get();
    desc.CS = {code.data, code.size};
    desc.Flags = pipeline_flags;  // its ray queries meet micromaps where there are any
    // Through the driver cache the renderer's pipelines use: a later start, or ray tracing turned on again, loads the pass
    // instead of compiling it.
    const auto began = std::chrono::steady_clock::now();
    const HRESULT made = code.size != 0u ? core::utility_pipeline(device.Get(), desc, &pipelines[index]) : E_FAIL;
    if (FAILED(made)) {
        refused[index] = true;
        std::fprintf(stderr, "[rt] pass %u: the driver refused its pipeline (%08lx)\n", index, static_cast<unsigned long>(made));
        return false;
    }
    rt_note_slow_pass(index, began);
    return true;
}

bool Backend::start(gpu::Device* device, void*) {
    stop();
    if (!rt_start_allowed("d3d12")) {
        return false;  // the setting is off or the device cannot trace: nothing is made
    }
    auto state = new State{};
    if (device == nullptr || FAILED(device->QueryInterface(IID_PPV_ARGS(&state->device)))) {
        delete state;
        return false;
    }
    {
        // The timestamps' frequency is the queue's: the frame's commands run on a direct queue, so a direct queue of
        // the same device answers it (made, asked and let go here).
        D3D12_COMMAND_QUEUE_DESC queue_desc{};
        queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        ComPtr<ID3D12CommandQueue> queue;
        UINT64 frequency = 0u;
        if (SUCCEEDED(state->device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue))) &&
            SUCCEEDED(queue->GetTimestampFrequency(&frequency)) && frequency != 0u) {
            state->ms_per_tick = 1000.0 / static_cast<double>(frequency);
        }
    }
    // The passes' wave operations (rt_common.hlsli: WaveActiveBallot, WaveIsFirstLane, WaveActiveSum), as Vulkan's start
    // asks for its subgroup operations: a device without them would refuse every pass.
    D3D12_FEATURE_DATA_D3D12_OPTIONS1 options1{};
    if (FAILED(state->device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS1, &options1, sizeof(options1))) || !options1.WaveOps) {
        std::fprintf(stderr, "[rt] the device has no wave operations, which the passes' shaders use\n");
        delete state;
        return false;
    }
    const std::uint64_t bytes = std::uint64_t{kSizeSlots} * 8u;
    state->sizes = state->buffer(bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                 D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"Nebula RT Sizes");
    bool ok = state->sizes != nullptr;
    for (unsigned slot = 0; ok && slot < kFramesInFlight; ++slot) {
        state->sizes_read[slot] =
            state->buffer(bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE, L"Nebula RT Sizes Read");
        void* mapped = nullptr;
        ok = state->sizes_read[slot] != nullptr && SUCCEEDED(state->sizes_read[slot]->Map(0, nullptr, &mapped));
        state->sizes_mapped[slot] = static_cast<const std::uint64_t*>(mapped);
    }
    ok = ok && state->make_passes();
    if (!ok) {
        delete state;
        return false;
    }
    // Opacity micromaps: DXR 1.2 as released meets them in the ray queries of Shader Model 6.9 shaders
    // (RAYQUERY_FLAG_ALLOW_OPACITY_MICROMAPS). The tracer's are 6.6 (tools/dev/compile_rt_shaders.py), and the opt-in
    // flag for older shaders (D3D12_PIPELINE_STATE_FLAG_RAYQUERY_ALLOW_OPACITY_MICROMAPS_ON_PRE_SM69_SHADERS) was the
    // preview runtime's: the shipped Agility runtime (1.620.2) refuses it as an invalid bit, a debug-layer error at
    // every start. Off until the shaders are 6.9; the device's tier is only told.
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5{};
    if (FAILED(state->device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options5, sizeof(options5)))) {
        options5 = {};
    }
    state->micromaps = false;
    state->pipeline_flags = D3D12_PIPELINE_STATE_FLAG_NONE;
    std::fprintf(stderr, "[rt] d3d12: raytracing tier %u.%u; opacity micromaps off (the tracer's shaders are Shader Model 6.6)\n",
                 static_cast<unsigned>(options5.RaytracingTier) / 10u, static_cast<unsigned>(options5.RaytracingTier) % 10u);
    // Every pass's pipeline now, the micromaps' opt-in settled (a pass's first use in a frame never waits on
    // the driver's compile), but the reference's (rt_shader_made_on_first_use): those at their first dispatch. A pass
    // the driver refuses leaves no tracer to run: the tracer fails (Backend::failed), as on a device that cannot trace.
    // Made side by side on threads of their own (RtMaking) while the frames go on; no pass runs until poll finds them
    // all made.
    const auto making = std::chrono::steady_clock::now();
    unsigned later = 0u;
    std::vector<unsigned> passes;
    for (unsigned index = 0; index < static_cast<unsigned>(RtShader::Count); ++index) {
        if (index == static_cast<unsigned>(RtShader::Omm) && !state->micromaps) {
            continue;
        }
        if (index == static_cast<unsigned>(RtShader::Probe)) {
            continue;  // shaders_load's own root signature (its u0 a buffer): never a pass, as on Vulkan (C10)
        }
        if (rt_shader_made_on_first_use(static_cast<RtShader>(index))) {
            ++later;
            continue;
        }
        if (state->pipelines[index] == nullptr) {
            passes.push_back(index);
        }
    }
    state->making_since = making;
    state->making_count = static_cast<unsigned>(passes.size());
    state->making_later = later;
    state->maker.begin(std::move(passes), [state](unsigned index) { return state->make_pipeline(index); });
    D3D12_QUERY_HEAP_DESC times_desc{};
    times_desc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    times_desc.Count = 2u * kTimedStretches * kFramesInFlight;
    if (SUCCEEDED(state->device->CreateQueryHeap(&times_desc, IID_PPV_ARGS(&state->times)))) {
        state->times_read = state->buffer(std::uint64_t{times_desc.Count} * 8u, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST,
                                          D3D12_RESOURCE_FLAG_NONE, L"Nebula RT Times");
        void* mapped = nullptr;
        if (state->times_read == nullptr || FAILED(state->times_read->Map(0, nullptr, &mapped))) {
            state->times.Reset();
            state->times_read.Reset();
        } else {
            state->times_mapped = static_cast<const std::uint64_t*>(mapped);
        }
    }
    ComPtr<IDXGIFactory4> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
        FAILED(factory->EnumAdapterByLuid(state->device->GetAdapterLuid(), IID_PPV_ARGS(&state->adapter)))) {
        state->adapter.Reset();  // no budget known: the structures keep their fixed ceiling
    }
    state_ = state;
    return true;
}

// The passes' root signature: b0 constants, t0 the scene, t1-t4 buffers (root descriptors); t5-t20 textures and
// u0-u7 images (tables); u8 the counters, u9 a buffer written, t21 up the mesh memory (root descriptors); the renderer's
// textures (a table); b1 the pass's constants (root descriptor); t30, t31, u10, u11 the SHaRC cache (root descriptors).
bool Backend::State::make_passes() {
    D3D12_DESCRIPTOR_RANGE ranges[3]{};
    // Every texture of the renderer's (t0 up in space1, as the draws' programs see them) and one sampler (s0).
    ranges[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[2].NumDescriptors = UINT_MAX;
    ranges[2].RegisterSpace = 1u;
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[0].NumDescriptors = kPassTextures + kPassReads;
    ranges[0].BaseShaderRegister = 1u + kPassBuffers;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    ranges[1].NumDescriptors = kPassWrites;
    D3D12_ROOT_PARAMETER params[kRootParams]{};
    params[10u + kPassMeshBuffers].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[10u + kPassMeshBuffers].DescriptorTable.NumDescriptorRanges = 1;
    params[10u + kPassMeshBuffers].DescriptorTable.pDescriptorRanges = &ranges[2];
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    for (unsigned i = 0; i < 1u + kPassBuffers; ++i) {
        params[1u + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[1u + i].Descriptor.ShaderRegister = i;
    }
    for (unsigned i = 0; i < 2u; ++i) {
        params[6u + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[6u + i].DescriptorTable.NumDescriptorRanges = 1;
        params[6u + i].DescriptorTable.pDescriptorRanges = &ranges[i];
    }
    params[8].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    params[8].Descriptor.ShaderRegister = kPassWrites;
    params[9].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    params[9].Descriptor.ShaderRegister = kPassWrites + 1u;
    // t21 up: the mesh memory (root descriptors: buffers of the renderer's, by address).
    for (unsigned i = 0; i < kPassMeshBuffers; ++i) {
        params[10u + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[10u + i].Descriptor.ShaderRegister = 1u + kPassBuffers + kPassTextures + kPassReads + i;
    }
    params[11u + kPassMeshBuffers].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[11u + kPassMeshBuffers].Descriptor.ShaderRegister = 1u;
    // The SHaRC cache (rt_bindings.hlsli): t30 and t31 read, u10 and u11 written, each a root descriptor on a buffer of
    // the tracer's.
    params[kSharcParam + 0u].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    params[kSharcParam + 0u].Descriptor.ShaderRegister = kSharcHashReadRegister;
    params[kSharcParam + 1u].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    params[kSharcParam + 1u].Descriptor.ShaderRegister = kSharcDataReadRegister;
    params[kSharcParam + 2u].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    params[kSharcParam + 2u].Descriptor.ShaderRegister = kSharcHashWriteRegister;
    params[kSharcParam + 3u].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    params[kSharcParam + 3u].Descriptor.ShaderRegister = kSharcDataWriteRegister;
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = kRootParams;
    desc.NumStaticSamplers = 1;
    desc.pStaticSamplers = &sampler;
    desc.pParameters = params;
    ComPtr<ID3DBlob> blob, errors;
    if (FAILED(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) ||
        FAILED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&pass_root)))) {
        return false;
    }
    const std::uint64_t bytes = std::uint64_t{kCounterWords} * 4u;  // the occluder bins after the counters
    counters = buffer(bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                      L"Nebula RT Counters");
    counters_zero = buffer(bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, L"Nebula RT Zeros");
    void* zeros = nullptr;
    if (counters == nullptr || counters_zero == nullptr || FAILED(counters_zero->Map(0, nullptr, &zeros))) {
        return false;
    }
    std::memset(zeros, 0, bytes);
    counters_zero->Unmap(0, nullptr);
    for (unsigned slot = 0; slot < kFramesInFlight; ++slot) {
        counters_read[slot] =
            buffer(bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE, L"Nebula RT Counters Read");
        void* mapped = nullptr;
        if (counters_read[slot] == nullptr || FAILED(counters_read[slot]->Map(0, nullptr, &mapped))) {
            return false;
        }
        std::memset(mapped, 0, bytes);
        counters_mapped[slot] = static_cast<const std::uint32_t*>(mapped);
    }
    return true;
}

void Backend::stop() noexcept {
    if (state_ != nullptr) {
        state_->maker.wait();  // nothing it writes goes before it is done
        if (state_->running) {
            note_backend_stopped();
        }
    }
    delete state_;
    state_ = nullptr;
}

BuildSizes Backend::sizes(const TriangleInput& input, BuildKind kind) const {
    D3D12_RAYTRACING_GEOMETRY_TRIANGLES_DESC triangles{};
    D3D12_RAYTRACING_GEOMETRY_OMM_LINKAGE_DESC linkage{};
    const D3D12_RAYTRACING_GEOMETRY_DESC geometry =
        geometry_of(input, state_->own_address(input), triangles, linkage, state_->micromap_indices(input));
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs{};
    inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    inputs.Flags = flags_of(kind, input);
    inputs.NumDescs = 1;
    inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    inputs.pGeometryDescs = &geometry;
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
    state_->device->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &info);
    return {info.ResultDataMaxSizeInBytes, info.ScratchDataSizeInBytes, info.UpdateScratchDataSizeInBytes};
}

std::uint32_t Backend::make_page(std::uint64_t bytes, bool scratch) {
    State::Page page;
    page.buffer = state_->buffer(bytes, D3D12_HEAP_TYPE_DEFAULT,
                                 scratch ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
                                 D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, scratch ? L"Nebula RT Scratch" : L"Nebula RT Structures");
    if (page.buffer == nullptr) {
        return ~0u;
    }
    page.bytes = bytes;
    page.address = page.buffer->GetGPUVirtualAddress();
    for (std::uint32_t i = 0; i < state_->pages.size(); ++i) {
        if (state_->pages[i].buffer == nullptr) {
            state_->pages[i] = std::move(page);
            return i;
        }
    }
    state_->pages.push_back(std::move(page));
    return static_cast<std::uint32_t>(state_->pages.size() - 1u);
}

void Backend::free_page(std::uint32_t page) noexcept {
    if (state_ != nullptr && page < state_->pages.size()) {
        state_->pages[page] = State::Page{};
    }
}

Structure Backend::make_structure(const Range& range, bool) {
    Structure out;
    out.range = range;
    out.name = state_->pages[range.page].address + range.offset;
    return out;
}

void Backend::free_structure(Structure& structure) noexcept { structure = Structure{}; }

void Backend::frame(unsigned) noexcept {
    state_->counters_bound = false;  // the frame's first pass that counts zeroes them
    ++state_->frames;
    std::erase_if(state_->uploads, [&](const auto& upload) { return state_->frames > upload.first + kFramesToRelease; });
}

void Backend::begin(void* commands, unsigned frame_slot, void* descriptors) noexcept {
    state_->commands.Reset();
    static_cast<ID3D12GraphicsCommandList*>(commands)->QueryInterface(IID_PPV_ARGS(&state_->commands));
    state_->frame_slot = frame_slot % kFramesInFlight;
    state_->asked = false;
    state_->descriptors = static_cast<DescriptorRing*>(descriptors);
    state_->forget_prepared();
}

void Backend::end() noexcept {}

void Backend::build(const TriangleInput& input, BuildKind kind, const Structure& to, const Range& scratch, bool refit) {
    D3D12_RAYTRACING_GEOMETRY_TRIANGLES_DESC triangles{};
    D3D12_RAYTRACING_GEOMETRY_OMM_LINKAGE_DESC linkage{};
    const D3D12_RAYTRACING_GEOMETRY_DESC geometry =
        geometry_of(input, state_->own_address(input), triangles, linkage, state_->micromap_indices(input));
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
    desc.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    desc.Inputs.Flags = flags_of(kind, input);
    desc.Inputs.NumDescs = 1;
    desc.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    desc.Inputs.pGeometryDescs = &geometry;
    desc.DestAccelerationStructureData = to.name;
    desc.ScratchAccelerationStructureData = state_->pages[scratch.page].address + scratch.offset;
    if (refit) {
        desc.Inputs.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
        desc.SourceAccelerationStructureData = to.name;
    }
    state_->commands->BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
}

BuildSizes Backend::scene_sizes(std::uint32_t instances) const {
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs{};
    inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    inputs.NumDescs = instances;
    inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
    state_->device->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &info);
    return {info.ResultDataMaxSizeInBytes, info.ScratchDataSizeInBytes, 0u};
}

void Backend::build_scene(gpu::Address instances, std::uint32_t count, const Structure& to, const Range& scratch) {
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
    desc.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    desc.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    desc.Inputs.NumDescs = count;
    desc.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    desc.Inputs.InstanceDescs = instances;
    desc.DestAccelerationStructureData = to.name;
    desc.ScratchAccelerationStructureData = state_->pages[scratch.page].address + scratch.offset;
    state_->commands->BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
}

void Backend::barrier() {
    // One barrier for every structure and scratch range: nothing names a resource.
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    state_->commands->ResourceBarrier(1, &barrier);
}

void Backend::ask_compacted_size(const Structure& structure, std::uint32_t slot) {
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC desc{};
    desc.DestBuffer = state_->sizes->GetGPUVirtualAddress() + std::uint64_t{slot} * 8u;
    desc.InfoType = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_COMPACTED_SIZE;
    const D3D12_GPU_VIRTUAL_ADDRESS source = structure.name;
    state_->commands->EmitRaytracingAccelerationStructurePostbuildInfo(&desc, 1, &source);
    state_->asked = true;
}

void Backend::end_size_asks() {
    if (!state_->asked) {
        return;
    }
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = state_->sizes.Get();
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    state_->commands->ResourceBarrier(1, &barrier);
    state_->commands->CopyResource(state_->sizes_read[state_->frame_slot].Get(), state_->sizes.Get());
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    state_->commands->ResourceBarrier(1, &barrier);
    state_->asked = false;
}

std::uint64_t Backend::compacted_size(std::uint32_t slot, unsigned frame_slot) const {
    return state_->sizes_mapped[frame_slot % kFramesInFlight][slot];
}

void Backend::compact(const Structure& from, const Structure& to) {
    state_->commands->CopyRaytracingAccelerationStructure(to.name, from.name, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT);
}

namespace {

constexpr DXGI_FORMAT format_of(ImageFormat format) noexcept {
    switch (format) {
    case ImageFormat::Rgba8: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case ImageFormat::Rgba16f: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case ImageFormat::Rg16f: return DXGI_FORMAT_R16G16_FLOAT;
    case ImageFormat::R16f: return DXGI_FORMAT_R16_FLOAT;
    case ImageFormat::R8: return DXGI_FORMAT_R8_UNORM;
    case ImageFormat::Rgb10a2: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case ImageFormat::Rgba32ui: return DXGI_FORMAT_R32G32B32A32_UINT;
    case ImageFormat::Rgba32f: return DXGI_FORMAT_R32G32B32A32_FLOAT;
    case ImageFormat::Rg32ui: return DXGI_FORMAT_R32G32_UINT;
    case ImageFormat::R32ui: return DXGI_FORMAT_R32_UINT;
    }
    return DXGI_FORMAT_UNKNOWN;
}

}  // namespace

std::uint32_t Backend::make_image(ImageFormat format, std::uint32_t width, std::uint32_t height, const char* name, std::uint32_t depth) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = depth > 1u ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = width;
    rd.Height = height;
    rd.DepthOrArraySize = static_cast<UINT16>(depth > 1u ? depth : 1u);
    rd.MipLevels = 1;
    rd.Format = format_of(format);
    rd.SampleDesc.Count = 1;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    State::Image image;
    image.format = rd.Format;
    image.depth = depth > 1u ? depth : 1u;
    if (width == 0u || height == 0u || depth > 2048u ||
        FAILED(create_texture(state_->device.Get(), &heap, D3D12_HEAP_FLAG_NONE, &rd, gpu::Use::ComputeRead, nullptr,
                              IID_PPV_ARGS(&image.texture)))) {
        return kNoImage;
    }
    if (name != nullptr) {
        image.texture->SetName(std::wstring(name, name + std::strlen(name)).c_str());
    }
    for (std::uint32_t i = 0; i < state_->images.size(); ++i) {
        if (state_->images[i].texture == nullptr) {
            state_->images[i] = std::move(image);
            return i;
        }
    }
    state_->images.push_back(std::move(image));
    return static_cast<std::uint32_t>(state_->images.size() - 1u);
}

void Backend::free_image(std::uint32_t image) noexcept {
    if (state_ != nullptr && image < state_->images.size()) {
        state_->images[image] = State::Image{};
    }
}

Backend::Live Backend::live() const noexcept {
    Live live;
    if (state_ == nullptr) {
        return live;
    }
    for (const State::Image& image : state_->images) {
        if (image.texture != nullptr) {
            const D3D12_RESOURCE_DESC desc = image.texture->GetDesc();
            ++live.images;
            live.image_bytes += state_->device->GetResourceAllocationInfo(0u, 1u, &desc).SizeInBytes;
        }
    }
    for (const State::OwnBuffer& buffer : state_->buffers) {
        if (buffer.buffer != nullptr) {
            ++live.buffers;
            live.buffer_bytes += buffer.buffer->GetDesc().Width;
        }
    }
    return live;
}

std::uint64_t Backend::memory_budget() const noexcept {
    if (state_ == nullptr || !state_->adapter) {
        return 0u;
    }
    const auto now = std::chrono::steady_clock::now();
    if (state_->budget == 0u || now - state_->budget_read >= std::chrono::milliseconds(100)) {
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if (FAILED(state_->adapter->QueryVideoMemoryInfo(0u, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
            return 0u;
        }
        state_->budget = info.Budget;
        state_->budget_read = now;
    }
    return state_->budget;
}

void* Backend::image_to_copy(std::uint32_t image) {
    if (image >= state_->images.size() || state_->images[image].texture == nullptr) {
        return nullptr;
    }
    State::Image& target = state_->images[image];
    BarriersD3D12 uses{state_->commands.Get()};
    uses.texture(target.texture.Get(), target.use, gpu::Use::CopySource);
    uses.issue();
    target.use = gpu::Use::CopySource;
    target.prepared = false;
    return target.texture.Get();
}

void* Backend::image_to_sample(std::uint32_t image) {
    if (image >= state_->images.size() || state_->images[image].texture == nullptr) {
        return nullptr;
    }
    State::Image& target = state_->images[image];
    BarriersD3D12 uses{state_->commands.Get()};
    uses.texture(target.texture.Get(), target.use, gpu::Use::ShaderRead);
    uses.issue();
    target.use = gpu::Use::ShaderRead;
    target.prepared = false;
    return target.texture.Get();
}

TextureView Backend::image_to_read(std::uint32_t image) {
    void* const texture = image_to_sample(image);
    return texture != nullptr ? TextureView{texture, static_cast<std::uint32_t>(state_->images[image].format)} : TextureView{};
}

bool Backend::dispatch(RtShader shader, const PassBinds& binds, std::uint32_t groups_x, std::uint32_t groups_y) {
    State& s = *state_;
    const auto index = static_cast<unsigned>(shader);
    if (!s.running || index >= static_cast<unsigned>(RtShader::Count) || s.refused[index] || s.descriptors == nullptr || groups_x == 0u ||
        groups_y == 0u) {
        return false;  // (no pass before the start's pipelines are made: poll)
    }
    if (!s.counted && rt_shader_clear_layer(shader)) {
        return false;  // still being made on the start's threads (clear_ready): never made twice at once
    }
    if (s.pipelines[index] == nullptr && !s.make_pipeline(index)) {
        return false;  // made at the start, or here at the first use (rt_shader_made_on_first_use); false: refused
    }
    ID3D12GraphicsCommandList4* const list = s.commands.Get();
    const auto image_of = [&](std::uint32_t image) -> State::Image* {
        return image < s.images.size() && s.images[image].texture != nullptr ? &s.images[image] : nullptr;
    };
    // Each image in the use this pass has for it (nothing where prepare put it there for this pass's level); one written
    // again without a change of use waits for the write before, by a UAV barrier on that image alone (a transition of
    // another resource orders nothing of the image's). The counters take none: every pass only adds to them
    // (InterlockedAdd, whole on its own) and none reads them, so passes that count need not wait for each other; the
    // copy that reads them (end_counters) changes their use, which waits for every add before it.
    {
        BarriersD3D12 uses{list};
        D3D12_RESOURCE_BARRIER again[kPassWrites]{};
        UINT again_count = 0u;
        for (const std::uint32_t read : binds.reads) {
            if (State::Image* image = image_of(read); image != nullptr && !image->prepared) {
                uses.texture(image->texture.Get(), image->use, gpu::Use::ComputeRead);
                image->use = gpu::Use::ComputeRead;
            }
        }
        for (const std::uint32_t write : binds.writes) {
            if (State::Image* image = image_of(write); image != nullptr && !image->prepared) {
                if (image->use == gpu::Use::ComputeWrite) {
                    again[again_count].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                    again[again_count].UAV.pResource = image->texture.Get();
                    ++again_count;
                }
                uses.texture(image->texture.Get(), image->use, gpu::Use::ComputeWrite);
                image->use = gpu::Use::ComputeWrite;
            }
        }
        uses.issue();
        if (again_count != 0u) {
            list->ResourceBarrier(again_count, again);
        }
        for (const std::uint32_t read : binds.reads) {
            if (State::Image* image = image_of(read)) {
                image->prepared = false;
            }
        }
        for (const std::uint32_t write : binds.writes) {
            if (State::Image* image = image_of(write)) {
                image->prepared = false;
            }
        }
    }
    if (binds.counters && !s.counters_bound) {
        s.transition(s.counters.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_DEST);
        list->CopyBufferRegion(s.counters.Get(), 0u, s.counters_zero.Get(), 0u, std::uint64_t{s.counter_words} * 4u);
        s.transition(s.counters.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        s.counters_bound = true;
    }

    // The views: t5-t12 then u0-u3 in one run of this frame's descriptors (a slot left alone holds the null view). A
    // pass that binds none takes no descriptors.
    constexpr unsigned kViews = kPassTextures + kPassReads + kPassWrites;
    bool views = false;
    for (unsigned i = 0; i < kPassTextures; ++i) {
        views = views || binds.textures[i].texture != nullptr;
    }
    for (unsigned i = 0; i < kPassReads; ++i) {
        views = views || image_of(binds.reads[i]) != nullptr;
    }
    for (unsigned i = 0; i < kPassWrites; ++i) {
        views = views || image_of(binds.writes[i]) != nullptr;
    }
    views = views || binds.write_texture.texture != nullptr;
    const UINT step = s.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const DescriptorRing::Table table = views ? s.descriptors->allocate(kViews) : DescriptorRing::Table{};
    const auto cpu = [&](unsigned i) {
        D3D12_CPU_DESCRIPTOR_HANDLE handle = table.cpu;
        handle.ptr += static_cast<SIZE_T>(i) * step;
        return handle;
    };
    const auto gpu_at = [&](unsigned i) {
        D3D12_GPU_DESCRIPTOR_HANDLE handle = table.gpu;
        handle.ptr += static_cast<UINT64>(i) * step;
        return handle;
    };
    D3D12_SHADER_RESOURCE_VIEW_DESC read{};
    read.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    read.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    read.Texture2D.MipLevels = 1;
    for (unsigned i = 0; views && i < kPassTextures; ++i) {
        if (binds.textures[i].texture != nullptr) {
            read.Format = static_cast<DXGI_FORMAT>(binds.textures[i].format);
            s.device->CreateShaderResourceView(static_cast<ID3D12Resource*>(binds.textures[i].texture), &read, cpu(i));
        }
    }
    for (unsigned i = 0; views && i < kPassReads; ++i) {
        if (const State::Image* image = image_of(binds.reads[i])) {
            D3D12_SHADER_RESOURCE_VIEW_DESC own = read;
            own.Format = image->format;
            if (image->depth > 1u) {
                own.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
                own.Texture3D = {};
                own.Texture3D.MipLevels = 1;
            }
            s.device->CreateShaderResourceView(image->texture.Get(), &own, cpu(kPassTextures + i));
        }
    }
    for (unsigned i = 0; views && i < kPassWrites; ++i) {
        if (const State::Image* image = image_of(binds.writes[i])) {
            D3D12_UNORDERED_ACCESS_VIEW_DESC write{};
            write.Format = image->format;
            write.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            if (image->depth > 1u) {
                write.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
                write.Texture3D.WSize = image->depth;
            }
            s.device->CreateUnorderedAccessView(image->texture.Get(), nullptr, &write, cpu(kPassTextures + kPassReads + i));
        }
    }
    if (views && binds.write_texture.texture != nullptr) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC write{};
        write.Format = static_cast<DXGI_FORMAT>(binds.write_texture.format);
        write.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        s.device->CreateUnorderedAccessView(static_cast<ID3D12Resource*>(binds.write_texture.texture), nullptr, &write,
                                            cpu(kPassTextures + kPassReads + kPassWrites - 1u));
    }

    list->SetComputeRootSignature(s.pass_root.Get());
    list->SetPipelineState(s.pipelines[index].Get());
    s.descriptors->bind(list);
    if (binds.constants.at != 0u) {
        list->SetComputeRootConstantBufferView(0, binds.constants.at);
    }
    if (binds.pass_constants.at != 0u) {
        list->SetComputeRootConstantBufferView(11u + kPassMeshBuffers, binds.pass_constants.at);
    }
    if (binds.scene.name != 0u) {
        list->SetComputeRootShaderResourceView(1, binds.scene.name);
    }
    for (unsigned i = 0; i < kPassBuffers; ++i) {
        if (binds.buffers[i].at != 0u) {
            list->SetComputeRootShaderResourceView(2u + i, binds.buffers[i].at);
        }
    }
    for (unsigned i = 0; i < kPassMeshBuffers; ++i) {
        if (binds.mesh[i].at != 0u) {
            list->SetComputeRootShaderResourceView(10u + i, binds.mesh[i].at);
        }
    }
    list->SetComputeRootDescriptorTable(10u + kPassMeshBuffers, s.descriptors->texture_gpu_start());
    if (views) {
        list->SetComputeRootDescriptorTable(6, gpu_at(0u));
        list->SetComputeRootDescriptorTable(7, gpu_at(kPassTextures + kPassReads));
    }
    if (binds.counters) {
        list->SetComputeRootUnorderedAccessView(8, s.counters->GetGPUVirtualAddress());
    }
    if (binds.write_buffer < s.buffers.size() && s.buffers[binds.write_buffer].buffer != nullptr) {
        list->SetComputeRootUnorderedAccessView(9, s.buffers[binds.write_buffer].buffer->GetGPUVirtualAddress());
    }
    // The SHaRC cache: a buffer read is in read use (buffer_for), one written in write use, and a write that follows
    // another pass's write waits for it (the cache's atomics are a pass's input to the next).
    const auto own_at = [&](std::uint32_t buffer) -> ID3D12Resource* {
        return buffer < s.buffers.size() ? s.buffers[buffer].buffer.Get() : nullptr;
    };
    const std::uint32_t sharc_reads[2] = {binds.sharc_hash_read, binds.sharc_data_read};
    const std::uint32_t sharc_writes[2] = {binds.sharc_hash_write, binds.sharc_data_write};
    for (unsigned i = 0; i < 2u; ++i) {
        if (ID3D12Resource* const resource = own_at(sharc_reads[i])) {
            list->SetComputeRootShaderResourceView(kSharcParam + i, resource->GetGPUVirtualAddress());
        }
        if (ID3D12Resource* const resource = own_at(sharc_writes[i])) {
            State::OwnBuffer& own = s.buffers[sharc_writes[i]];
            if (own.written) {
                D3D12_RESOURCE_BARRIER barrier{};
                barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                barrier.UAV.pResource = resource;
                list->ResourceBarrier(1, &barrier);
            }
            own.written = true;
            list->SetComputeRootUnorderedAccessView(kSharcParam + 2u + i, resource->GetGPUVirtualAddress());
        }
    }
    list->Dispatch(groups_x, groups_y, 1);
    return true;
}

void Backend::end_counters() {
    State& s = *state_;
    if (!s.counters_bound) {
        return;
    }
    s.transition(s.counters.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    s.commands->CopyBufferRegion(s.counters_read[s.frame_slot].Get(), 0u, s.counters.Get(), 0u, std::uint64_t{s.counter_words} * 4u);
    s.transition(s.counters.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
}

void Backend::read_counters(unsigned frame_slot, std::uint32_t out[kCounters]) const {
    std::memcpy(out, state_->counters_mapped[frame_slot % kFramesInFlight], std::size_t{kCounters} * 4u);
}

void Backend::count_occluders(bool on) noexcept {
    state_->counter_words = on ? kCounterWords : kCounters;
}

void Backend::read_occluders(unsigned frame_slot, std::uint32_t out[2u * kOccluderBins]) const {
    std::memcpy(out, state_->counters_mapped[frame_slot % kFramesInFlight] + kCounters, std::size_t{2u * kOccluderBins} * 4u);
}

double Backend::ms_per_tick() const noexcept {
    return state_ != nullptr && state_->times != nullptr ? state_->ms_per_tick : 0.0;
}

void Backend::prepare(const PassBinds* passes, std::size_t count) {
    State& s = *state_;
    s.forget_prepared();  // the level before's, recorded or not
    if (passes == nullptr || count < 2u || s.commands == nullptr) {
        return;  // a level of one pass: its dispatch places its own barriers
    }
    const auto image_of = [&](std::uint32_t image) -> State::Image* {
        return image < s.images.size() && s.images[image].texture != nullptr ? &s.images[image] : nullptr;
    };
    BarriersD3D12 uses{s.commands.Get()};
    s.written_again.clear();
    for (std::size_t p = 0; p < count; ++p) {
        for (const std::uint32_t read : passes[p].reads) {
            if (State::Image* image = image_of(read)) {
                uses.texture(image->texture.Get(), image->use, gpu::Use::ComputeRead);
                image->use = gpu::Use::ComputeRead;
                image->prepared = true;
            }
        }
    }
    for (std::size_t p = 0; p < count; ++p) {
        for (const std::uint32_t write : passes[p].writes) {
            if (State::Image* image = image_of(write); image != nullptr && !image->prepared) {
                if (image->use == gpu::Use::ComputeWrite) {
                    D3D12_RESOURCE_BARRIER again{};
                    again.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                    again.UAV.pResource = image->texture.Get();
                    s.written_again.push_back(again);
                }
                uses.texture(image->texture.Get(), image->use, gpu::Use::ComputeWrite);
                image->use = gpu::Use::ComputeWrite;
                image->prepared = true;
            }
        }
    }
    uses.issue();
    if (!s.written_again.empty()) {
        s.commands->ResourceBarrier(static_cast<UINT>(s.written_again.size()), s.written_again.data());
    }
}

void Backend::time_mark(unsigned stretch, bool end) {
    State& s = *state_;
    if (s.times == nullptr || stretch >= kTimedStretches) {
        return;
    }
    const UINT at = (s.frame_slot * kTimedStretches + stretch) * 2u;
    s.commands->EndQuery(s.times.Get(), D3D12_QUERY_TYPE_TIMESTAMP, at + (end ? 1u : 0u));
    if (end) {
        s.commands->ResolveQueryData(s.times.Get(), D3D12_QUERY_TYPE_TIMESTAMP, at, 2u, s.times_read.Get(), std::uint64_t{at} * 8u);
        s.timed[s.frame_slot][stretch] = true;
    }
}

std::uint64_t Backend::timed_ticks(unsigned stretch, unsigned frame_slot) const {
    State& s = *state_;
    const unsigned slot = frame_slot % kFramesInFlight;
    if (s.times_mapped == nullptr || stretch >= kTimedStretches || !s.timed[slot][stretch]) {
        return 0u;
    }
    s.timed[slot][stretch] = false;
    const std::uint64_t* const at = s.times_mapped + std::size_t{slot * kTimedStretches + stretch} * 2u;
    return at[1] > at[0] ? at[1] - at[0] : 0u;
}

std::uint32_t Backend::make_buffer(std::uint64_t bytes, const char* name) {
    State::OwnBuffer made;
    made.buffer = state_->buffer(bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                 D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"Nebula RT Vertices");
    if (made.buffer == nullptr) {
        return kNoBuffer;
    }
    if (name != nullptr) {
        made.buffer->SetName(std::wstring(name, name + std::strlen(name)).c_str());
    }
    for (std::uint32_t i = 0; i < state_->buffers.size(); ++i) {
        if (state_->buffers[i].buffer == nullptr) {
            state_->buffers[i] = std::move(made);
            return i;
        }
    }
    state_->buffers.push_back(std::move(made));
    return static_cast<std::uint32_t>(state_->buffers.size() - 1u);
}

std::uint32_t Backend::make_filled_buffer(std::span<const std::uint8_t> bytes, const char* name) {
    State& s = *state_;
    if (bytes.empty() || s.commands == nullptr) {
        return kNoBuffer;
    }
    ComPtr<ID3D12Resource> upload = s.buffer(bytes.size(), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ,
                                             D3D12_RESOURCE_FLAG_NONE, L"Nebula RT Upload");
    if (upload == nullptr) {
        return kNoBuffer;
    }
    void* mapped = nullptr;
    const D3D12_RANGE none{0u, 0u};
    if (FAILED(upload->Map(0u, &none, &mapped)) || mapped == nullptr) {
        return kNoBuffer;
    }
    std::memcpy(mapped, bytes.data(), bytes.size());
    upload->Unmap(0u, nullptr);
    const std::uint32_t buffer = make_buffer(bytes.size(), name);
    if (buffer == kNoBuffer) {
        return kNoBuffer;
    }
    // Made in write use (unordered access): a copy's destination for the copy, then back, so buffer_for's next change of
    // use (to builds) finds it where make_buffer leaves one.
    ID3D12Resource* const own = s.buffers[buffer].buffer.Get();
    s.transition(own, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_DEST);
    s.commands->CopyBufferRegion(own, 0u, upload.Get(), 0u, bytes.size());
    s.transition(own, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    s.uploads.emplace_back(s.frames, std::move(upload));
    return buffer;
}

void Backend::free_buffer(std::uint32_t buffer) noexcept {
    if (state_ != nullptr && buffer < state_->buffers.size()) {
        state_->buffers[buffer] = State::OwnBuffer{};
    }
}

gpu::Address Backend::buffer_address(std::uint32_t buffer) const noexcept {
    if (state_ == nullptr || buffer >= state_->buffers.size() || state_->buffers[buffer].buffer == nullptr) {
        return 0u;
    }
    return state_->buffers[buffer].buffer->GetGPUVirtualAddress();
}

void Backend::buffer_for(std::uint32_t buffer, bool builds) {
    if (buffer >= state_->buffers.size() || state_->buffers[buffer].buffer == nullptr || state_->buffers[buffer].for_builds == builds) {
        return;
    }
    State::OwnBuffer& own = state_->buffers[buffer];
    state_->transition(own.buffer.Get(),
                       builds ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                       builds ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    own.for_builds = builds;
    own.written = false;  // the transition orders what was written before it
}

// A root descriptor starts at any address.
BufferView Backend::view_of(gpu::Address at, std::uint64_t bytes, std::uint32_t& offset) const {
    offset = 0u;
    return {at, bytes};
}

// Opacity micromaps: DXR 1.2's micromap arrays, one micromap a triangle, in the structures' pages (128-byte
// aligned at least: ranges are 256). A micromap's name and handle are its address.
bool Backend::micromaps() const noexcept { return state_ != nullptr && state_->micromaps; }

BuildSizes Backend::micromap_sizes(const MicromapInput& input) const {
    D3D12_RAYTRACING_OPACITY_MICROMAP_HISTOGRAM_ENTRY histogram{};
    D3D12_RAYTRACING_OPACITY_MICROMAP_ARRAY_DESC array{};
    // A real address the query never reads: the input's own buffer where it exists, else the first page.
    const State& s = *state_;
    std::uint64_t named = 0u;
    if (input.buffer < s.buffers.size() && s.buffers[input.buffer].buffer != nullptr) {
        named = s.buffers[input.buffer].buffer->GetGPUVirtualAddress();
    } else if (!s.pages.empty()) {
        named = s.pages[0].address;
    }
    if (named == 0u) {
        return {};
    }
    const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs = micromap_inputs(input, named, histogram, array);
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
    state_->device->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &info);
    return {info.ResultDataMaxSizeInBytes, info.ScratchDataSizeInBytes, 0u};
}

Structure Backend::make_micromap(const Range& range) {
    Structure out;
    out.range = range;
    out.name = state_->pages[range.page].address + range.offset;
    out.handle = out.name;
    return out;
}

void Backend::free_micromap(Structure& micromap) noexcept { micromap = Structure{}; }

void Backend::build_micromap(const MicromapInput& input, const Structure& to, const Range& scratch) {
    State& s = *state_;
    if (input.buffer >= s.buffers.size() || s.buffers[input.buffer].buffer == nullptr) {
        return;
    }
    // The pass's writes before the build reads them (the buffer becomes a build input, as the structure's build reads
    // its indices too), and the scratch's last use by a build before this one.
    buffer_for(input.buffer, true);
    barrier();
    D3D12_RAYTRACING_OPACITY_MICROMAP_HISTOGRAM_ENTRY histogram{};
    D3D12_RAYTRACING_OPACITY_MICROMAP_ARRAY_DESC array{};
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
    desc.Inputs = micromap_inputs(input, s.buffers[input.buffer].buffer->GetGPUVirtualAddress(), histogram, array);
    desc.DestAccelerationStructureData = to.name;
    desc.ScratchAccelerationStructureData = s.pages[scratch.page].address + scratch.offset;
    s.commands->BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
    barrier();  // whole for the structure built over it next
}

}  // namespace galaxy::render::rt
