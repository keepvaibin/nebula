// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The tracer on Direct3D 12 (rt_backend.h): DXR 1.1, acceleration structures in pages and inline ray queries in compute
// shaders; DXR 1.2's opacity micromaps where the device has them (the Agility SDK's runtime, cmake/agility_sdk.cmake).
#include "galaxy/render/rt/rt_backend.h"

#include "galaxy/benchmark.h"
#include "galaxy/launch_args.h"
#include "galaxy/render/gpu_wait.h"
#include "galaxy/render/renderer_d3d12.h"
#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/rt/rt_shaders.h"
#include "galaxy/render/rt/rt_transient_heap.h"
#include "render/barriers_d3d12.h"
#include "render/core/present_gate.h"
#include "render/core/utility_pipeline_d3d12.h"
#include "render/rt/rt_backend_d3d12.h"

#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <future>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

// The table again as Shader Model 6.9 DXIL (compile_rt_shaders.py dxil69, made by the build where a dxc writes 6.9):
// its ray queries meet opacity micromaps (rt_query.hlsli NEBULA_SM69). A build without it runs the 6.6 table alone and
// leaves the micromaps off.
#if defined(GALAXY_RT_DXIL) && __has_include("rt_shaders_dxil69.h")
#include "rt_shaders_dxil69.h"
#define NEBULA_RT_SM69_TABLE 1
#endif

namespace galaxy::render::rt {

using Microsoft::WRL::ComPtr;

namespace {
#if defined(NEBULA_RT_SM69_TABLE)
static_assert(sizeof(kRtShaders69) / sizeof(kRtShaders69[0]) == static_cast<std::size_t>(RtShader::Count),
              "the 6.9 table holds one entry per shader, in RtShader's order");
#endif
// A pass's bytes in the 6.9 table (empty in a build without it).
RtShaderBytes shader_69(unsigned index) noexcept {
#if defined(NEBULA_RT_SM69_TABLE)
    if (index < static_cast<unsigned>(RtShader::Count)) {
        return {kRtShaders69[index].data, kRtShaders69[index].size};
    }
#endif
    (void)index;
    return {};
}
// Whether the 6.9 table is whole: every pass the back end makes there, and each one's program Shader Model 6.9
// (dxil_shader_model). Else why not, for the log.
const char* table_69_missing() noexcept;
// The passes' root signature (defined with Backend::State::make_passes, which makes it too).
bool make_pass_root(ID3D12Device* device, ComPtr<ID3D12RootSignature>& pass_root);
// Why the passes run without opacity micromaps on `device` (nullptr: with them): DXR 1.2, Shader Model 6.9 and the whole
// 6.9 table (Backend::start; rt_prepare decides the same way, so the passes it makes are the start's).
const char* micromaps_off(ID3D12Device5* device, D3D12_FEATURE_DATA_D3D12_OPTIONS5& options5) noexcept {
    if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options5, sizeof(options5)))) {
        options5 = {};
    }
    D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_9};
    if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model)))) {
        model.HighestShaderModel = D3D_SHADER_MODEL_5_1;
    }
    return options5.RaytracingTier < D3D12_RAYTRACING_TIER_1_2 ? "the device has no DXR 1.2"
           : model.HighestShaderModel < D3D_SHADER_MODEL_6_9 ? "the device has no Shader Model 6.9"
                                                            : table_69_missing();
}
const char* table_69_missing() noexcept {
    for (unsigned index = 0; index < static_cast<unsigned>(RtShader::Count); ++index) {
        const RtShaderBytes code = shader_69(index);
        if (code.size == 0u) {
            return "this build has no Shader Model 6.9 shaders";
        }
        if (dxil_shader_model(static_cast<const unsigned char*>(code.data), code.size) != 69u) {
            return "a shader of the 6.9 table is not Shader Model 6.9";
        }
    }
    return nullptr;
}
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

// A start's passes: one root signature for every pass (rt_bindings.hlsli), a pipeline a shader, and the threads that make
// them (RtMaking). Apart from the State, for ray tracing turned off while a pass still compiles leaves this alone behind
// (leave_passes) and the State goes at once.
struct PassSet {
    ComPtr<ID3D12Device5> device;
    ComPtr<ID3D12RootSignature> root;
    // Opacity micromaps: the device has DXR 1.2 and Shader Model 6.9, and the passes are the 6.9 table's (their ray
    // queries' own opt-in, RAYQUERY_FLAG_ALLOW_OPACITY_MICROMAPS).
    bool micromaps = false;
    D3D12_PIPELINE_STATE_FLAGS flags = D3D12_PIPELINE_STATE_FLAG_NONE;
    ComPtr<ID3D12PipelineState> pipelines[static_cast<unsigned>(RtShader::Count)];
    bool refused[static_cast<unsigned>(RtShader::Count)]{};
    // A pass asked for in play that the cache does not hold (make_pipeline): never compiled there (present_gate.h), made at
    // the next time out of play (Backend::poll: resume_later). `later_count` of them, each also in g_rt_pipelines_later
    // while a start has the set (`wanted`), so a scene's load waits for them (RenderCore::pipeline_progress).
    std::array<std::atomic<bool>, static_cast<unsigned>(RtShader::Count)> later{};
    std::atomic<unsigned> later_count{0u};
    std::mutex later_lock;
    bool wanted = true;
    void want(bool on);
    // false: refused (remembered), or left for later (`later`)
    [[nodiscard]] bool make_pipeline(unsigned index);
    // The passes left for later begun on the start's threads, out of play only (false: in play, or none left).
    bool resume_later();
    std::chrono::steady_clock::time_point making_since{};
    unsigned making_count = 0u, making_later = 0u;
    RtMaking maker;  // last: its threads write the rest, and it waits for them before the rest goes
};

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
        std::uint64_t heap_at = 0u, heap_bytes = 0u;  // the part of its heap a placed one takes (image_heap)
    };
    std::vector<Image> images;
    // Heaps placed images share (make_heap), and the heap each placed image lies in (kNoHeap: committed on its own).
    struct Heap {
        ComPtr<ID3D12Heap> heap;
        std::uint64_t bytes = 0u;
    };
    std::vector<Heap> heaps;
    std::future<ComPtr<ID3D12Heap>> heap_ahead;  // heap_ready's, until make_heap takes it; its end waits for the thread
    std::uint64_t heap_ahead_bytes = 0u;
    std::future<void> sizes_ahead;  // the driver's first answer to sizes(), asked by a thread (sizes_ready); none: not asked
    std::vector<std::uint32_t> image_heap;  // by image
    HeapHolders holders;                    // alias's, and its barriers, kept so a frame allocates nothing new
    std::vector<D3D12_TEXTURE_BARRIER> alias_barriers;
    // The async compute queue (begin_async): its commands a frame slot, one list, its timeline fence and the value each
    // slot last signalled (the slot's allocator is reset only once the queue has passed it).
    ComPtr<ID3D12CommandQueue> compute_queue;
    ComPtr<ID3D12CommandAllocator> compute_allocators[kFramesInFlight];
    ComPtr<ID3D12GraphicsCommandList4> compute_list;
    ComPtr<ID3D12Fence> compute_fence;
    std::uint64_t compute_value = 0u;
    std::uint64_t compute_slot_value[kFramesInFlight]{};
    unsigned compute_slot = 0u;
    bool compute_open = false;
    DescriptorRing* descriptors = nullptr;
    std::unique_ptr<PassSet> set = std::make_unique<PassSet>();  // its passes and who makes them; kept past a stop while busy
    bool counted = false;
    bool running = false;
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
    // The async submission's two timestamps a frame slot (begin_async, end_async), resolved into `async_times_read` on
    // the compute queue's own list; its queue's frequency (queue_times puts both queues on the CPU's clock).
    ComPtr<ID3D12QueryHeap> async_times;
    ComPtr<ID3D12Resource> async_times_read;
    const std::uint64_t* async_times_mapped = nullptr;
    bool async_timed[kFramesInFlight]{};
    std::uint64_t async_frequency = 0u;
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
        bool written = false;  // a pass wrote it since its last change of use
        bool apart = false;    // that pass wrote a range of its own (PassBinds::write_apart)
    };
    std::vector<OwnBuffer> buffers;
    // Programs of their own layout (make_program): a root signature and pipeline each, and where each binding goes: a
    // root parameter (constants, buffers) or a slot of the one texture table.
    struct Program {
        ComPtr<ID3D12RootSignature> root;
        ComPtr<ID3D12PipelineState> pipeline;
        std::vector<ProgramBinding> layout;
        std::array<std::uint32_t, kProgramBindingsMost> place{};  // root parameter, or first slot in the table
        std::uint32_t table = ~0u;                                // the table's root parameter (~0u: none)
        std::uint32_t table_slots = 0u;
    };
    std::vector<Program> programs;
    // Their images: every mip's state (all its layers in one), whether a program wrote a mip since its last barrier.
    struct ProgramImage {
        ComPtr<ID3D12Resource> texture;
        ProgramImageDesc desc;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        std::array<D3D12_RESOURCE_STATES, kProgramMipsMost> states{};
        std::array<bool, kProgramMipsMost> written{};
        std::uint64_t bytes = 0u;
    };
    std::vector<ProgramImage> program_images;
    // 2D images a layer of an array is written through (ProgramRef::layer), one a format and size, kept.
    struct LayerScratch {
        ComPtr<ID3D12Resource> texture;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        std::uint32_t width = 0u, height = 0u;
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    };
    std::vector<LayerScratch> layer_scratch;
    // What a root descriptor a dispatch does not give points at (a binding its entry point never reads): one buffer only
    // read (constants, buffers) and one only written, each 64 KiB.
    ComPtr<ID3D12Resource> program_empty_read, program_empty_write;
    std::vector<std::string> program_refused;              // names refused, told once each
    const char* program_check_told = nullptr;  // the last refused dispatch's reason told (once until another)
    std::vector<D3D12_RESOURCE_BARRIER> program_barriers;  // a dispatch's, kept so a frame allocates nothing new
    void program_mip_to(std::uint32_t handle, std::uint32_t mip, D3D12_RESOURCE_STATES after, std::vector<D3D12_RESOURCE_BARRIER>& out);
    // The upload copies of make_filled_buffer, each held until the frame that recorded its copy has finished (the frames
    // counted by Backend::frame).
    std::vector<std::pair<std::uint64_t, ComPtr<ID3D12Resource>>> uploads;
    std::uint64_t frames = 0u;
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
    void make_start_passes();
    void ask_sizes_ahead() noexcept;
    // Waits for the async queue to pass `value`. False: it never did (gpu_wait.h). A removed device signals every fence.
    [[nodiscard]] bool compute_reached(std::uint64_t value) const noexcept {
        if (compute_fence == nullptr || compute_fence->GetCompletedValue() >= value) {
            return true;
        }
        const HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (done == nullptr) {
            return false;
        }
        if (SUCCEEDED(compute_fence->SetEventOnCompletion(value, done))) {
            WaitForSingleObject(done, kGpuLostAfterMs);
        }
        CloseHandle(done);
        return compute_fence->GetCompletedValue() >= value;
    }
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
    g.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE |
              (input.once ? D3D12_RAYTRACING_GEOMETRY_FLAG_NO_DUPLICATE_ANYHIT_INVOCATION : D3D12_RAYTRACING_GEOMETRY_FLAG_NONE);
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

bool Backend::failed() const noexcept { return state_ != nullptr && state_->set->maker.result() < 0; }

bool Backend::poll() noexcept {
    if (state_ == nullptr || state_->counted || state_->running) {
        return state_ != nullptr;
    }
    (void)state_->set->maker.resume();  // those left out while ray tracing was off
    if (state_->set->later_count.load(std::memory_order_acquire) != 0u) {
        // Left for a time out of play: begun then (a scene's load waits for them), not before.
        (void)state_->set->resume_later();
        return false;
    }
    if (state_->set->maker.result() > 0) {
        return clear_ready();  // every one made
    }
    if (!state_->set->maker.core_made()) {
        return false;  // still making, or refused (failed)
    }
    // Every pass but the clear layer's made (RtMaking::core_made): the tracer runs, the clear layer the raster's until
    // clear_ready finds its passes made too (a cold driver cache: transmit's compile some 20 s, RTQA-051).
    std::fprintf(stderr, "[rt] passes: the start's made in %.1f ms but the clear layer's: the tracer runs, water, glass and crystals "
                 "the raster's until they are made\n",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - state_->set->making_since).count());
    state_->running = true;
    note_backend_started();
    return true;
}

bool Backend::clear_ready() noexcept {
    if (state_ == nullptr || state_->counted) {
        return state_ != nullptr;
    }
    (void)state_->set->maker.resume();
    if (state_->set->later_count.load(std::memory_order_acquire) != 0u) {
        (void)state_->set->resume_later();
        return false;
    }
    if (state_->set->maker.result() <= 0) {
        return false;  // still making, or refused (failed)
    }
    state_->set->maker.wait();
    std::fprintf(stderr, "[rt] passes: %u pipelines made after the start in %.1f ms, %u at their first use\n", state_->set->making_count,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - state_->set->making_since).count(),
                 state_->set->making_later);
    state_->counted = true;
    if (!state_->running) {
        note_backend_started();
    }
    state_->running = true;
    return true;
}

void Backend::wait() noexcept {
    if (state_ != nullptr) {
        state_->set->maker.wait();
    }
}

std::uint32_t Backend::make_every_pass() {
    std::uint32_t missing = 0u;
    for (unsigned index = 0; index < static_cast<unsigned>(RtShader::Count); ++index) {
        if (index == static_cast<unsigned>(RtShader::Probe) || (index == static_cast<unsigned>(RtShader::Omm) && (state_ == nullptr || !state_->set->micromaps))) {
            continue;  // shaders_load's own root signature; the micromaps' pass where the start left them off
        }
        if (state_ == nullptr) {
            ++missing;
            continue;
        }
        state_->set->maker.wait();
        if (state_->set->pipelines[index] == nullptr && !state_->set->make_pipeline(index)) {
            ++missing;
        }
    }
    return missing;
}

namespace {

enum class PassMade { Made, Refused, Later };

// A pass's pipeline on `root`: through the pipeline cache, or `cached_only` (in play on this driver: present_gate.h) the
// cache's alone, a pass it does not hold then Later. Shared by a start's passes and those made ahead (rt_prepare).
PassMade make_pass(ID3D12Device5* device, ID3D12RootSignature* root, bool micromaps, D3D12_PIPELINE_STATE_FLAGS flags,
                   unsigned index, ComPtr<ID3D12PipelineState>& out, bool cached_only) {
    const RtShaderBytes code = micromaps ? shader_69(index) : rt_shader(static_cast<RtShader>(index));
    D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = root;
    desc.CS = {code.data, code.size};
    desc.Flags = flags;  // its ray queries meet micromaps where there are any
    // Through the driver cache the renderer's pipelines use: a later start, or ray tracing turned on again, loads the pass
    // instead of compiling it.
    const auto began = std::chrono::steady_clock::now();
    const bool cold = ::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseColdPipelines);
    const auto compile = [&] {  // past the pipeline library, whose key does not hold the root signature
        const core::CreationScope gate;
        return device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&out));
    };
    HRESULT made = E_FAIL;
    if (code.size != 0u) {
        made = cached_only ? core::utility_pipeline_cached(device, desc, &out)
               : cold      ? compile()
                           : core::utility_pipeline(device, desc, &out);
    }
    if (made == core::kUtilityNotCached) {
        return PassMade::Later;
    }
    if (FAILED(made)) {
        std::fprintf(stderr, "[rt] pass %u: the driver refused its pipeline (%08lx)\n", index, static_cast<unsigned long>(made));
        return PassMade::Refused;
    }
    rt_note_slow_pass(index, began);
    ::galaxy::bench::note_pipeline(kRtShaderNames[index], ::galaxy::bench::PipelineSet::Tracer, began, !cold);
    return PassMade::Made;
}

}  // namespace

bool PassSet::make_pipeline(unsigned index) {
    if (refused[index] || later[index].load(std::memory_order_acquire)) {
        return false;
    }
    // In play nothing is compiled on this device: a creation holds every Present (core/present_gate.h), and RC8b's live
    // switch to ray tracing held one 19.9 s for 36 passes compiling on a cold driver cache (NEB-N05).
    switch (make_pass(device.Get(), root.Get(), micromaps, flags, index, pipelines[index], core::gPresentGate.in_play())) {
    case PassMade::Made:
        return true;
    case PassMade::Refused:
        refused[index] = true;
        return false;
    case PassMade::Later:
        if (const std::lock_guard held(later_lock); !later[index].exchange(true, std::memory_order_acq_rel)) {
            later_count.fetch_add(1u, std::memory_order_acq_rel);
            g_rt_pipelines_later.fetch_add(wanted ? 1u : 0u, std::memory_order_release);
        }
        return false;
    }
    return false;
}

// The passes left for later are waited for by a scene's load only while a start has the set: in vain once none has.
void PassSet::want(bool on) {
    const std::lock_guard held(later_lock);
    if (wanted != on) {
        wanted = on;
        const std::uint32_t count = later_count.load(std::memory_order_acquire);
        if (on) {
            g_rt_pipelines_later.fetch_add(count, std::memory_order_release);
        } else {
            g_rt_pipelines_later.fetch_sub(std::min(g_rt_pipelines_later.load(std::memory_order_acquire), count), std::memory_order_release);
        }
    }
}

bool PassSet::resume_later() {
    if (later_count.load(std::memory_order_acquire) == 0u || core::gPresentGate.in_play() || maker.busy()) {
        return false;
    }
    const std::lock_guard held(later_lock);
    std::vector<unsigned> passes;
    for (unsigned index = 0; index < static_cast<unsigned>(RtShader::Count); ++index) {
        if (later[index].exchange(false, std::memory_order_acq_rel)) {
            passes.push_back(index);
        }
    }
    later_count.store(0u, std::memory_order_release);
    g_rt_pipelines_later.fetch_sub(std::min<std::uint32_t>(g_rt_pipelines_later.load(std::memory_order_acquire),
                                                           static_cast<std::uint32_t>(passes.size())),
                                   std::memory_order_release);
    std::fprintf(stderr, "[rt] passes: %zu left for a time out of play are being made now (the tracer starts when they are)\n",
                 passes.size());
    making_since = std::chrono::steady_clock::now();
    making_count = static_cast<unsigned>(passes.size());
    maker.begin(std::move(passes), [this](unsigned index) { return make_pipeline(index) || later[index].load(std::memory_order_acquire); });
    return true;
}

namespace {

// The passes made ahead (rt_prepare): out of play, while the setting is off on a device that traces, so a start in play
// takes them and makes nothing (Backend::start). One set, for one device; loaded on threads of their own that a scene's
// load waits for (RtMaking counts them in g_rt_pipelines_making), so play begins with none in flight (present_gate.h).
// Loaded from the pipeline cache alone: a look not asked for never compiles. A pass the cache does not hold is left (cold)
// for the start, made when the player asks for ray tracing: out of play by that start, in play at the next scene load
// (make_pipeline: Later). Compiling them here held a cold driver's boot 20.2 s with ray tracing off, its load waiting for
// 36 compiles, read as NEB-N05 (TO-PEER 49); not counting them instead would let those compiles run into play, where
// each Present waits for every creation in flight (RC8b's freeze).
struct PreparedPasses {
    std::mutex lock;
    ComPtr<ID3D12Device5> device;
    ComPtr<ID3D12RootSignature> root;
    bool micromaps = false;
    ComPtr<ID3D12PipelineState> pipelines[static_cast<unsigned>(RtShader::Count)];
    // Each pass asked for ends loaded, cold (not in the cache) or refused; `asked` of them, told once all are.
    unsigned asked = 0u;
    std::atomic<unsigned> loaded{0u}, cold{0u}, refused{0u}, finished{0u};
    // Let go (rt_release_prepared: a new device, the end): a pass not yet begun is not loaded.
    std::atomic<bool> cancelled{false};
    std::chrono::steady_clock::time_point since{};
    RtMaking maker;
};
// Made at the first rt_prepare and let go by rt_release_prepared: never a static's destructor at exit, after the device.
PreparedPasses* g_prepared = nullptr;
std::mutex g_prepared_lock;

// The passes made ahead on the start's device, its micromaps' choice and flags alike, given to the start: their root
// signature too (the same description, so the same signature: make_pass_root). In play, a set still being made is not
// waited for (its creations already hold the Presents); out of play it is.
unsigned take_prepared(ID3D12Device5* device, bool micromaps, D3D12_PIPELINE_STATE_FLAGS flags, ComPtr<ID3D12PipelineState>* pipelines,
                       ComPtr<ID3D12RootSignature>& root) {
    const std::lock_guard held(g_prepared_lock);
    if (g_prepared == nullptr || g_prepared->device.Get() != device || g_prepared->micromaps != micromaps ||
        flags != D3D12_PIPELINE_STATE_FLAG_NONE) {
        return 0u;
    }
    if (g_prepared->maker.result() == 0) {
        if (core::gPresentGate.in_play()) {
            return 0u;
        }
        g_prepared->maker.wait();
    }
    unsigned taken = 0u;
    for (unsigned index = 0; index < static_cast<unsigned>(RtShader::Count); ++index) {
        if (g_prepared->pipelines[index] != nullptr && pipelines[index] == nullptr) {
            pipelines[index] = g_prepared->pipelines[index];
            ++taken;
        }
    }
    if (taken != 0u) {
        root = g_prepared->root;
    }
    return taken;
}

// The passes of a start turned off while they were being made (Backend::stop): one set, the render thread's. It keeps what its
// threads write until they are done; a start on the same device takes it up (nothing is compiled twice), else the next stop
// or the device's end frees it: never a static's destructor at exit, after the device.
PassSet* g_left = nullptr;

void leave_passes(std::unique_ptr<PassSet> set) {
    set->want(false);
    set->maker.let_go();
    if (set->maker.busy()) {
        std::fprintf(stderr, "[rt] passes: off while they are being made: those begun go on behind, the rest are left out\n");
        delete std::exchange(g_left, set.release());  // (none was there: a start takes the one left: take_left)
    }
}

// The set left on this device for these shaders, its threads going on for the new start; none: nullptr, and one that cannot
// serve is waited for.
std::unique_ptr<PassSet> take_left(ID3D12Device5* device, bool micromaps, D3D12_PIPELINE_STATE_FLAGS flags) {
    std::unique_ptr<PassSet> set(std::exchange(g_left, nullptr));
    if (set == nullptr || set->device.Get() != device || set->micromaps != micromaps || set->flags != flags || set->maker.result() < 0) {
        return nullptr;
    }
    set->maker.take_up();
    set->want(true);
    return set;
}

}  // namespace

bool rt_prepares_ahead() noexcept { return true; }

bool rt_prepare(gpu::Device* device) {
    if (device == nullptr || core::gPresentGate.in_play()) {
        return false;  // out of play only
    }
    if (::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseColdPipelines)) {
        return false;  // the start compiles every pass, timed (a pass loaded ahead would hide it)
    }
    ComPtr<ID3D12Device5> device5;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&device5)))) {
        return false;
    }
    const std::lock_guard held(g_prepared_lock);
    if (g_prepared != nullptr && g_prepared->device.Get() == device5.Get()) {
        return true;  // made, or being made, for this device
    }
    if (g_prepared == nullptr) {
        g_prepared = new PreparedPasses{};
    } else {
        g_prepared->maker.wait();
        for (auto& pipeline : g_prepared->pipelines) {
            pipeline.Reset();
        }
        g_prepared->root.Reset();
    }
    PreparedPasses& p = *g_prepared;
    p.device = device5;
    D3D12_FEATURE_DATA_D3D12_OPTIONS1 options1{};
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5{};
    if (FAILED(device5->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS1, &options1, sizeof(options1))) || !options1.WaveOps ||
        !make_pass_root(device5.Get(), p.root)) {
        return false;  // the start would refuse too, and say why
    }
    p.micromaps = micromaps_off(device5.Get(), options5) == nullptr;
    std::vector<unsigned> passes;
    for (unsigned index = 0; index < static_cast<unsigned>(RtShader::Count); ++index) {
        if ((index == static_cast<unsigned>(RtShader::Omm) && !p.micromaps) || index == static_cast<unsigned>(RtShader::Probe) ||
            !rt_shader_made_at_start(static_cast<RtShader>(index), false)) {
            continue;  // as the start's list (Backend::start)
        }
        passes.push_back(index);
    }
    std::fprintf(stderr, "[rt] passes: %zu loaded ahead from the pipeline cache while ray tracing is off (out of play; one it "
                 "does not hold is compiled only once ray tracing is asked for)\n", passes.size());
    p.asked = static_cast<unsigned>(passes.size());
    p.loaded.store(0u, std::memory_order_relaxed);
    p.cold.store(0u, std::memory_order_relaxed);
    p.refused.store(0u, std::memory_order_relaxed);
    p.finished.store(0u, std::memory_order_relaxed);
    p.cancelled.store(false, std::memory_order_relaxed);
    p.since = std::chrono::steady_clock::now();
    p.maker.begin(std::move(passes), [&p](unsigned index) {
        PassMade made = PassMade::Later;
        if (!p.cancelled.load(std::memory_order_acquire)) {
            made = make_pass(p.device.Get(), p.root.Get(), p.micromaps, D3D12_PIPELINE_STATE_FLAG_NONE, index, p.pipelines[index], true);
        }
        std::atomic<unsigned>& count = made == PassMade::Made ? p.loaded : made == PassMade::Refused ? p.refused : p.cold;
        count.fetch_add(1u, std::memory_order_acq_rel);
        if (p.finished.fetch_add(1u, std::memory_order_acq_rel) + 1u == p.asked) {
            std::fprintf(stderr, "[rt] passes ahead: %u loaded from the cache, %u not in it (made once ray tracing is asked for), "
                         "%u refused, in %.1f ms%s\n", p.loaded.load(), p.cold.load(), p.refused.load(),
                         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - p.since).count(),
                         p.cancelled.load() ? " (let go)" : "");
        }
        return made == PassMade::Made;
    });
    return true;
}

void rt_release_prepared() noexcept {
    delete std::exchange(g_left, nullptr);  // waited for: a device is freed, and the next one made, only once no call in the driver holds it
    const std::lock_guard held(g_prepared_lock);
    if (g_prepared != nullptr) {
        g_prepared->cancelled.store(true, std::memory_order_release);
        g_prepared->maker.wait();
        delete g_prepared;
        g_prepared = nullptr;
    }
}

unsigned Backend::passes_left_for_later() const noexcept {
    return state_ != nullptr ? state_->set->later_count.load(std::memory_order_acquire) : 0u;
}

// The driver's first answer about a structure's size, on a thread of its own: one triangle's, as the geometry's builds ask.
void Backend::State::ask_sizes_ahead() noexcept {
    try {
        sizes_ahead = std::async(std::launch::async, [asked = device] {
            D3D12_RAYTRACING_GEOMETRY_DESC geometry{};
            geometry.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
            geometry.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
            geometry.Triangles.VertexCount = 3u;
            geometry.Triangles.VertexBuffer.StrideInBytes = 12u;
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs{};
            inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
            inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE |
                           D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_COMPACTION;
            inputs.NumDescs = 1u;
            inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
            inputs.pGeometryDescs = &geometry;
            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
            asked->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &info);
        });
    } catch (...) {  // no thread to be had: the first build waits for the answer
    }
}

// Every pass a start makes, begun on threads of their own.
void Backend::State::make_start_passes() {
    const auto making = std::chrono::steady_clock::now();
    unsigned later = 0u;
    std::vector<unsigned> passes;
    const bool reference_drawn = ::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseReference | ::galaxy::kRtDiagnosePaths);
    for (unsigned index = 0; index < static_cast<unsigned>(RtShader::Count); ++index) {
        if (index == static_cast<unsigned>(RtShader::Omm) && !set->micromaps) {
            continue;
        }
        if (index == static_cast<unsigned>(RtShader::Probe)) {
            continue;  // shaders_load's own root signature (its u0 a buffer): never a pass, as on Vulkan (C10)
        }
        if (!rt_shader_made_at_start(static_cast<RtShader>(index), reference_drawn)) {
            ++later;
            continue;
        }
        if (set->pipelines[index] == nullptr) {
            passes.push_back(index);
        }
    }
    set->making_since = making;
    set->making_later = later;
    // Passes made ahead (rt_prepare) on this device, for these shaders and flags, are taken as they are: nothing is made
    // for them (in play, nothing is made at all where the cache does not hold a pass: make_pipeline).
    const unsigned taken = take_prepared(device.Get(), set->micromaps, set->flags, set->pipelines, set->root);
    if (taken != 0u) {
        passes.erase(std::remove_if(passes.begin(), passes.end(), [this](unsigned index) { return set->pipelines[index] != nullptr; }),
                     passes.end());
        std::fprintf(stderr, "[rt] passes: %u made ahead taken, %zu to make%s\n", taken, passes.size(),
                     core::gPresentGate.in_play() ? " (in play: from the cache alone)" : "");
    }
    set->making_count = static_cast<unsigned>(passes.size());
    set->maker.begin(std::move(passes), [of = set.get()](unsigned index) {
        return of->make_pipeline(index) || of->later[index].load(std::memory_order_acquire);
    });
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
    state->set->device = state->device;
    if (!ok) {
        delete state;
        return false;
    }
    // Opacity micromaps: DXR 1.2 as released meets them in the ray queries of Shader Model 6.9 shaders
    // (RAYQUERY_FLAG_ALLOW_OPACITY_MICROMAPS). The opt-in flag for older shaders
    // (D3D12_PIPELINE_STATE_FLAG_RAYQUERY_ALLOW_OPACITY_MICROMAPS_ON_PRE_SM69_SHADERS) was the preview runtime's: the
    // shipped Agility runtime (1.620.2) refuses it as an invalid bit. So the passes are the 6.9 table's
    // (compile_rt_shaders.py dxil69) where the device has DXR 1.2 and Shader Model 6.9 and the table is whole: the
    // micromaps on, the cut-out cards' rays asking the shader only where a micromap leaves a triangle unknown (audit 05
    // O6: rays through them a third faster, the same picture). Elsewhere the 6.6 table, without micromaps; the log says why.
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5{};
    const char* why_off = micromaps_off(state->device.Get(), options5);
    state->set->micromaps = why_off == nullptr;
    state->set->flags = D3D12_PIPELINE_STATE_FLAG_NONE;
    if (state->set->micromaps) {
        std::fprintf(stderr, "[rt] d3d12: raytracing tier %u.%u; opacity micromaps on (Shader Model 6.9 shaders)\n",
                     static_cast<unsigned>(options5.RaytracingTier) / 10u, static_cast<unsigned>(options5.RaytracingTier) % 10u);
    } else {
        std::fprintf(stderr, "[rt] d3d12: raytracing tier %u.%u; opacity micromaps off (%s)\n",
                     static_cast<unsigned>(options5.RaytracingTier) / 10u, static_cast<unsigned>(options5.RaytracingTier) % 10u, why_off);
    }
    // Every pass's pipeline now, the micromaps' opt-in settled (a pass's first use in a frame never waits on
    // the driver's compile), but the reference's (rt_shader_made_on_first_use) unless a diagnostic draws them
    // (rt_shader_made_at_start): those at their first dispatch. A pass
    // the driver refuses leaves no tracer to run: the tracer fails (Backend::failed), as on a device that cannot trace.
    // Made side by side on threads of their own (RtMaking) while the frames go on; no pass runs until poll finds them
    // all made.
    if (std::unique_ptr<PassSet> left = take_left(state->device.Get(), state->set->micromaps, state->set->flags); left != nullptr) {
        state->set = std::move(left);
        std::fprintf(stderr, "[rt] passes: on again while they are being made: the same ones go on\n");
    } else {
        state->make_start_passes();
        state->ask_sizes_ahead();
    }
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
    // The async compute queue: a compute queue of the device's own, an allocator a frame slot, one list (closed until
    // begin_async) and the timeline fence the graphics queue waits on (wait_async). Without any of them: no async queue,
    // and the frame graph runs its async steps on the graphics queue.
    {
        D3D12_COMMAND_QUEUE_DESC compute_desc{};
        compute_desc.Type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
        bool made = SUCCEEDED(state->device->CreateCommandQueue(&compute_desc, IID_PPV_ARGS(&state->compute_queue))) &&
                    SUCCEEDED(state->device->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&state->compute_fence)));
        for (unsigned slot = 0; made && slot < kFramesInFlight; ++slot) {
            made = SUCCEEDED(state->device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE,
                                                                   IID_PPV_ARGS(&state->compute_allocators[slot])));
        }
        made = made && SUCCEEDED(state->device->CreateCommandList1(0u, D3D12_COMMAND_LIST_TYPE_COMPUTE, D3D12_COMMAND_LIST_FLAG_NONE,
                                                                   IID_PPV_ARGS(&state->compute_list)));
        if (made) {
            state->compute_queue->SetName(L"Nebula RT Async Compute");
            state->compute_fence->SetName(L"Nebula RT Async Fence");
            // Its timestamps (a compute queue writes them as a direct one does), for the queues' spans.
            D3D12_QUERY_HEAP_DESC async_desc{};
            async_desc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
            async_desc.Count = 2u * kFramesInFlight;
            void* mapped = nullptr;
            if (SUCCEEDED(state->compute_queue->GetTimestampFrequency(&state->async_frequency)) && state->async_frequency != 0u &&
                SUCCEEDED(state->device->CreateQueryHeap(&async_desc, IID_PPV_ARGS(&state->async_times)))) {
                state->async_times_read = state->buffer(std::uint64_t{async_desc.Count} * 8u, D3D12_HEAP_TYPE_READBACK,
                                                        D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE, L"Nebula RT Async Times");
                if (state->async_times_read != nullptr && SUCCEEDED(state->async_times_read->Map(0, nullptr, &mapped))) {
                    state->async_times_mapped = static_cast<const std::uint64_t*>(mapped);
                }
            }
            if (state->async_times_mapped == nullptr) {
                state->async_times.Reset();
                state->async_times_read.Reset();
            }
        } else {
            state->compute_queue.Reset();
            state->compute_fence.Reset();
            state->compute_list.Reset();
            for (ComPtr<ID3D12CommandAllocator>& allocator : state->compute_allocators) {
                allocator.Reset();
            }
        }
        std::fprintf(stderr, "[rt] d3d12: async compute queue %s\n", made ? "on" : "off (the graphics queue runs the async steps)");
    }
    ComPtr<IDXGIFactory4> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
        FAILED(factory->EnumAdapterByLuid(state->device->GetAdapterLuid(), IID_PPV_ARGS(&state->adapter)))) {
        state->adapter.Reset();  // no budget known: the structures keep their fixed ceiling
    }
    state_ = state;
    return true;
}

// The passes' root signature: b0 constants, t0 the scene, t1-t4 buffers (root descriptors); t5-t20 and t32-t35 textures and
// u0-u7 images (tables); u8 the counters, u9 a buffer written, t21 up the mesh memory (root descriptors); the renderer's
// textures (a table); b1 the pass's constants (root descriptor); t30, t31, u10, u11 the SHaRC cache (root descriptors).
namespace {
bool make_pass_root(ID3D12Device* device, ComPtr<ID3D12RootSignature>& pass_root) {
    D3D12_DESCRIPTOR_RANGE ranges[4]{};
    // Every texture of the renderer's (t0 up in space1, as the draws' programs see them) and one sampler (s0).
    ranges[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[2].NumDescriptors = UINT_MAX;
    ranges[2].RegisterSpace = 1u;
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[0].NumDescriptors = kPassTextures + kPassReads;
    ranges[0].BaseShaderRegister = 1u + kPassBuffers;
    ranges[3] = ranges[0];  // the sea's images, after the read images in the same table
    ranges[3].NumDescriptors = kPassSea;
    ranges[3].BaseShaderRegister = kPassSeaRegister;
    ranges[3].OffsetInDescriptorsFromTableStart = kPassTextures + kPassReads;
    const D3D12_DESCRIPTOR_RANGE reads[2] = {ranges[0], ranges[3]};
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
    params[6].DescriptorTable.NumDescriptorRanges = 2;
    params[6].DescriptorTable.pDescriptorRanges = reads;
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
    // rt-cold-pipelines: one more sampler no shader reads, in a register space of this run's own. The driver's cache holds a
    // pipeline by its root signature too, so every pass compiles, and the player's cached pipelines stay where they are.
    D3D12_STATIC_SAMPLER_DESC samplers[2] = {sampler, sampler};
    // One space for the whole process: the passes made ahead (rt_prepare) and a start's are the same pipelines.
    static const UINT cold_space =
        2u + static_cast<UINT>(std::chrono::system_clock::now().time_since_epoch().count() / 10'000) % 0x7FFFFFFFu;
    samplers[1].RegisterSpace = cold_space;
    desc.NumStaticSamplers = ::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseColdPipelines) ? 2u : 1u;
    desc.pStaticSamplers = samplers;
    desc.pParameters = params;
    ComPtr<ID3DBlob> blob, errors;
    return SUCCEEDED(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) &&
           SUCCEEDED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&pass_root)));
}
}  // namespace

bool Backend::State::make_passes() {
    if (!make_pass_root(device.Get(), set->root)) {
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
        leave_passes(std::move(state_->set));  // never waited for: the render thread goes on
        // The async queue's last submissions finish before its objects go.
        (void)state_->compute_reached(state_->compute_value);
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
    // The async queue's list has no heaps of the renderer's bound: the frame's descriptor heaps go on it here.
    if (state_->descriptors != nullptr && state_->compute_list != nullptr && state_->commands.Get() == state_->compute_list.Get()) {
        state_->descriptors->bind(state_->compute_list.Get());
    }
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
    case ImageFormat::Rg32f: return DXGI_FORMAT_R32G32_FLOAT;
    case ImageFormat::R16ui: return DXGI_FORMAT_R16_UINT;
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
        if (image < state_->image_heap.size()) {
            state_->image_heap[image] = kNoHeap;
            state_->holders.forget(image);
        }
    }
}

namespace {

D3D12_RESOURCE_DESC image_desc(ImageFormat format, std::uint32_t width, std::uint32_t height, std::uint32_t depth) {
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = depth > 1u ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = width;
    rd.Height = height;
    rd.DepthOrArraySize = static_cast<UINT16>(depth > 1u ? depth : 1u);
    rd.MipLevels = 1;
    rd.Format = format_of(format);
    rd.SampleDesc.Count = 1;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    return rd;
}

}  // namespace

ImageFootprint Backend::image_footprint(ImageFormat format, std::uint32_t width, std::uint32_t height, std::uint32_t depth) const {
    if (state_ == nullptr || width == 0u || height == 0u) {
        return {};
    }
    const D3D12_RESOURCE_DESC rd = image_desc(format, width, height, depth);
    const D3D12_RESOURCE_ALLOCATION_INFO info = state_->device->GetResourceAllocationInfo(0u, 1u, &rd);
    return info.SizeInBytes == ~0ull ? ImageFootprint{} : ImageFootprint{info.SizeInBytes, info.Alignment};
}

namespace {

D3D12_HEAP_DESC shared_heap_desc(std::uint64_t bytes) {
    D3D12_HEAP_DESC desc{};
    desc.SizeInBytes = (bytes + D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT - 1u) & ~std::uint64_t{D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT - 1u};
    desc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
    desc.Alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    // Textures that are neither render targets nor depth (resource heap tier 1 needs the kind named).
    desc.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES;
    return desc;
}

}  // namespace

bool Backend::sizes_ready() const {
    return state_ == nullptr || !state_->sizes_ahead.valid() || state_->sizes_ahead.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

bool Backend::heap_ready(std::uint64_t bytes) {
    if (state_ == nullptr) {
        return true;
    }
    State& s = *state_;
    if (s.heap_ahead.valid() && s.heap_ahead_bytes == bytes) {
        return s.heap_ahead.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }
    s.heap_ahead = {};
    if (bytes == 0u) {
        return true;
    }
    try {
        s.heap_ahead = std::async(std::launch::async, [device = s.device, desc = shared_heap_desc(bytes)] {
            ComPtr<ID3D12Heap> heap;
            return SUCCEEDED(device->CreateHeap(&desc, IID_PPV_ARGS(&heap))) ? heap : ComPtr<ID3D12Heap>{};
        });
        s.heap_ahead_bytes = bytes;
        return false;
    } catch (...) {
        return true;  // no thread to be had: make_heap makes it
    }
}

std::uint32_t Backend::make_heap(std::uint64_t bytes, const char* name) {
    if (state_ == nullptr || bytes == 0u) {
        return kNoHeap;
    }
    const D3D12_HEAP_DESC desc = shared_heap_desc(bytes);
    State::Heap heap;
    if (state_->heap_ahead.valid() && state_->heap_ahead_bytes == bytes) {
        heap.heap = state_->heap_ahead.get();
        if (heap.heap == nullptr) {
            return kNoHeap;
        }
    } else if (FAILED(state_->device->CreateHeap(&desc, IID_PPV_ARGS(&heap.heap)))) {
        return kNoHeap;
    }
    if (name != nullptr) {
        heap.heap->SetName(std::wstring(name, name + std::strlen(name)).c_str());
    }
    heap.bytes = desc.SizeInBytes;
    for (std::uint32_t i = 0; i < state_->heaps.size(); ++i) {
        if (state_->heaps[i].heap == nullptr) {
            state_->heaps[i] = std::move(heap);
            return i;
        }
    }
    state_->heaps.push_back(std::move(heap));
    return static_cast<std::uint32_t>(state_->heaps.size() - 1u);
}

void Backend::free_heap(std::uint32_t heap) noexcept {
    if (state_ != nullptr && heap < state_->heaps.size()) {
        state_->heaps[heap] = State::Heap{};
    }
}

std::uint32_t Backend::make_placed_image(std::uint32_t heap, std::uint64_t offset, ImageFormat format, std::uint32_t width,
                                         std::uint32_t height, const char* name, std::uint32_t depth) {
    if (state_ == nullptr || heap >= state_->heaps.size() || state_->heaps[heap].heap == nullptr || width == 0u || height == 0u ||
        depth > 2048u) {
        return kNoImage;
    }
    const ImageFootprint footprint = image_footprint(format, width, height, depth);
    if (footprint.bytes == 0u || offset % footprint.alignment != 0u || offset + footprint.bytes > state_->heaps[heap].bytes) {
        return kNoImage;  // misaligned or past the heap's end
    }
    const D3D12_RESOURCE_DESC rd = image_desc(format, width, height, depth);
    State::Image image;
    image.format = rd.Format;
    image.depth = depth > 1u ? depth : 1u;
    image.use = gpu::Use::ComputeWrite;  // alias() begins it in write use
    image.heap_at = offset;
    image.heap_bytes = footprint.bytes;
    if (FAILED(place_texture(state_->device.Get(), state_->heaps[heap].heap.Get(), offset, &rd, image.use, nullptr,
                             IID_PPV_ARGS(&image.texture)))) {
        return kNoImage;
    }
    if (name != nullptr) {
        image.texture->SetName(std::wstring(name, name + std::strlen(name)).c_str());
    }
    std::uint32_t index = static_cast<std::uint32_t>(state_->images.size());
    for (std::uint32_t i = 0; i < state_->images.size(); ++i) {
        if (state_->images[i].texture == nullptr) {
            index = i;
            break;
        }
    }
    if (index == state_->images.size()) {
        state_->images.push_back(std::move(image));
    } else {
        state_->images[index] = std::move(image);
    }
    if (state_->image_heap.size() < state_->images.size()) {
        state_->image_heap.resize(state_->images.size(), kNoHeap);
    }
    state_->image_heap[index] = heap;
    return index;
}

void Backend::alias(std::uint32_t image) {
    State& s = *state_;
    if (s.commands == nullptr || image >= s.images.size() || s.images[image].texture == nullptr || s.image_heap[image] == kNoHeap) {
        return;
    }
    State::Image& next = s.images[image];
    // Every image that held any of the memory: several, where it took the place of more than one.
    const std::vector<std::uint32_t>& ended = s.holders.take(image, s.image_heap[image], next.heap_at, next.heap_bytes);
    ComPtr<ID3D12GraphicsCommandList7> enhanced;
    if (BarrierPath::enhanced() && SUCCEEDED(s.commands.As(&enhanced))) {
        // Each earlier holder closed from the use it is in (its writes out of the caches, then no access), then the new
        // image opened in write use, its contents discarded (Direct3D 12's enhanced barriers: resource aliasing).
        std::vector<D3D12_TEXTURE_BARRIER>& barriers = s.alias_barriers;
        barriers.clear();
        for (const std::uint32_t held : ended) {
            const EnhancedUse use = enhanced_use(s.images[held].use);
            D3D12_TEXTURE_BARRIER close{};
            close.SyncBefore = use.sync;
            close.SyncAfter = D3D12_BARRIER_SYNC_COMPUTE_SHADING;
            close.AccessBefore = use.access;
            close.AccessAfter = D3D12_BARRIER_ACCESS_NO_ACCESS;
            close.LayoutBefore = use.layout;
            close.LayoutAfter = D3D12_BARRIER_LAYOUT_UNDEFINED;
            close.pResource = s.images[held].texture.Get();
            close.Subresources.IndexOrFirstMipLevel = 0xFFFFFFFFu;  // every subresource
            barriers.push_back(close);
        }
        D3D12_TEXTURE_BARRIER open{};
        open.SyncBefore = ended.empty() ? D3D12_BARRIER_SYNC_ALL : D3D12_BARRIER_SYNC_COMPUTE_SHADING;
        open.SyncAfter = D3D12_BARRIER_SYNC_COMPUTE_SHADING;
        open.AccessBefore = D3D12_BARRIER_ACCESS_NO_ACCESS;
        open.AccessAfter = D3D12_BARRIER_ACCESS_UNORDERED_ACCESS;
        open.LayoutBefore = D3D12_BARRIER_LAYOUT_UNDEFINED;
        open.LayoutAfter = D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS;
        open.pResource = next.texture.Get();
        open.Subresources.IndexOrFirstMipLevel = 0xFFFFFFFFu;
        open.Flags = D3D12_TEXTURE_BARRIER_FLAG_DISCARD;
        barriers.push_back(open);
        // Two calls: the holders' end comes before the new image's beginning.
        D3D12_BARRIER_GROUP group{};
        group.Type = D3D12_BARRIER_TYPE_TEXTURE;
        if (!ended.empty()) {
            group.NumBarriers = static_cast<UINT32>(ended.size());
            group.pTextureBarriers = barriers.data();
            enhanced->Barrier(1u, &group);
        }
        group.NumBarriers = 1u;
        group.pTextureBarriers = &barriers.back();
        enhanced->Barrier(1u, &group);
    } else {
        D3D12_RESOURCE_BARRIER barriers[2]{};
        barriers[0].Type = D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
        // One holder by name; with more, none named: any image of the heap may have held it.
        barriers[0].Aliasing.pResourceBefore = ended.size() == 1u ? s.images[ended.front()].texture.Get() : nullptr;
        barriers[0].Aliasing.pResourceAfter = next.texture.Get();
        UINT count = 1u;
        if (next.use != gpu::Use::ComputeWrite) {
            barriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barriers[1].Transition.pResource = next.texture.Get();
            barriers[1].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barriers[1].Transition.StateBefore = legacy_state(next.use);
            barriers[1].Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            count = 2u;
        }
        s.commands->ResourceBarrier(count, barriers);
    }
    next.use = gpu::Use::ComputeWrite;
    next.prepared = false;
}

bool Backend::async_compute() const noexcept { return state_ != nullptr && state_->compute_queue != nullptr; }

void* Backend::begin_async(unsigned frame_slot) {
    State& s = *state_;
    if (s.compute_queue == nullptr) {
        return nullptr;
    }
    if (s.compute_open) {
        return s.compute_list.Get();
    }
    const unsigned slot = frame_slot % kFramesInFlight;
    // The slot's allocator is reset only once the queue has passed what it last recorded there.
    if (!s.compute_reached(s.compute_slot_value[slot])) {
        throw std::runtime_error("device lost: the async compute queue never finished its work");
    }
    if (FAILED(s.compute_allocators[slot]->Reset()) || FAILED(s.compute_list->Reset(s.compute_allocators[slot].Get(), nullptr))) {
        return nullptr;
    }
    s.compute_slot = slot;
    s.compute_open = true;
    if (s.async_times != nullptr) {
        s.compute_list->EndQuery(s.async_times.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot * 2u);
    }
    return s.compute_list.Get();
}

std::uint64_t Backend::end_async() {
    State& s = *state_;
    if (!s.compute_open) {
        return 0u;
    }
    s.compute_open = false;
    if (s.async_times != nullptr) {
        const UINT at = s.compute_slot * 2u;
        s.compute_list->EndQuery(s.async_times.Get(), D3D12_QUERY_TYPE_TIMESTAMP, at + 1u);
        s.compute_list->ResolveQueryData(s.async_times.Get(), D3D12_QUERY_TYPE_TIMESTAMP, at, 2u, s.async_times_read.Get(),
                                         std::uint64_t{at} * 8u);
    }
    if (FAILED(s.compute_list->Close())) {
        return 0u;
    }
    // The frame's tables are written into the descriptor ring's shadow and copied into the heap the GPU reads only at
    // the frame's end (DescriptorRing::flush): these commands run before then, so the tables they name go in now. The
    // frame's own flush copies them again, unchanged.
    if (s.descriptors != nullptr) {
        s.descriptors->flush();
    }
    ID3D12CommandList* const lists[] = {s.compute_list.Get()};
    s.compute_queue->ExecuteCommandLists(1u, lists);
    if (FAILED(s.compute_queue->Signal(s.compute_fence.Get(), s.compute_value + 1u))) {
        return 0u;
    }
    ++s.compute_value;
    s.compute_slot_value[s.compute_slot] = s.compute_value;
    s.async_timed[s.compute_slot] = s.async_times != nullptr;
    return s.compute_value;
}

void Backend::wait_async(void* graphics_queue, std::uint64_t value) {
    if (state_ != nullptr && graphics_queue != nullptr && state_->compute_fence != nullptr && value != 0u) {
        static_cast<ID3D12CommandQueue*>(graphics_queue)->Wait(state_->compute_fence.Get(), value);
    }
}

void Backend::use_async_queue(void*, std::uint32_t) noexcept {}  // Direct3D 12 makes its own (start)

void* Backend::async_semaphore(std::uint64_t& value) const noexcept {
    value = 0u;  // the wait is recorded on the graphics queue itself (wait_async)
    return nullptr;
}

Backend::Live Backend::live() const noexcept {
    Live live;
    if (state_ == nullptr) {
        return live;
    }
    for (std::uint32_t i = 0; i < state_->images.size(); ++i) {
        const State::Image& image = state_->images[i];
        if (image.texture != nullptr) {
            ++live.images;
            if (i < state_->image_heap.size() && state_->image_heap[i] != kNoHeap) {
                continue;  // its memory is its heap's
            }
            const D3D12_RESOURCE_DESC desc = image.texture->GetDesc();
            live.image_bytes += state_->device->GetResourceAllocationInfo(0u, 1u, &desc).SizeInBytes;
        }
    }
    for (const State::Heap& heap : state_->heaps) {
        if (heap.heap != nullptr) {
            ++live.heaps;
            live.heap_bytes += heap.bytes;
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

void* Backend::image_to_write(std::uint32_t image) {
    if (image >= state_->images.size() || state_->images[image].texture == nullptr) {
        return nullptr;
    }
    State::Image& target = state_->images[image];
    if (target.use != gpu::Use::ComputeWrite) {
        BarriersD3D12 uses{state_->commands.Get()};
        uses.texture(target.texture.Get(), target.use, gpu::Use::ComputeWrite);
        uses.issue();
        target.use = gpu::Use::ComputeWrite;
    }
    target.prepared = false;
    return target.texture.Get();
}

TextureView Backend::image_to_read(std::uint32_t image) {
    void* const texture = image_to_sample(image);
    return texture != nullptr ? TextureView{texture, static_cast<std::uint32_t>(state_->images[image].format)} : TextureView{};
}

namespace {
[[nodiscard]] D3D12_SHADER_RESOURCE_VIEW_DESC program_srv(ProgramDim dim, DXGI_FORMAT format, UINT first, UINT count, UINT layers) noexcept;
}  // namespace

bool Backend::dispatch(RtShader shader, const PassBinds& binds, std::uint32_t groups_x, std::uint32_t groups_y) {
    State& s = *state_;
    const auto index = static_cast<unsigned>(shader);
    if (!s.running || index >= static_cast<unsigned>(RtShader::Count) || s.set->refused[index] || s.descriptors == nullptr || groups_x == 0u ||
        groups_y == 0u) {
        return false;  // (no pass before the start's pipelines are made: poll)
    }
    if (!s.counted && rt_shader_clear_layer(shader)) {
        return false;  // still being made on the start's threads (clear_ready): never made twice at once
    }
    if (s.set->pipelines[index] == nullptr && !s.set->make_pipeline(index)) {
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
    constexpr unsigned kSeaAt = kPassTextures + kPassReads, kWritesAt = kSeaAt + kPassSea, kViews = kWritesAt + kPassWrites;
    bool views = false;
    for (unsigned i = 0; i < kPassTextures; ++i) {
        views = views || binds.textures[i].texture != nullptr;
    }
    for (unsigned i = 0; i < kPassReads; ++i) {
        views = views || image_of(binds.reads[i]) != nullptr;
    }
    for (const TextureView& sea : binds.sea) {
        views = views || sea.texture != nullptr;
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
    for (unsigned i = 0; views && i < kPassSea; ++i) {
        if (binds.sea[i].texture != nullptr) {
            auto* const texture = static_cast<ID3D12Resource*>(binds.sea[i].texture);
            const D3D12_SHADER_RESOURCE_VIEW_DESC sea = program_srv(i < kPassSeaArrays ? ProgramDim::Tex2DArray : ProgramDim::Tex2D,
                                                                    static_cast<DXGI_FORMAT>(binds.sea[i].format), 0u, ~0u,
                                                                    texture->GetDesc().DepthOrArraySize);
            s.device->CreateShaderResourceView(texture, &sea, cpu(kSeaAt + i));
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
            s.device->CreateUnorderedAccessView(image->texture.Get(), nullptr, &write, cpu(kWritesAt + i));
        }
    }
    if (views && binds.write_texture.texture != nullptr) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC write{};
        write.Format = static_cast<DXGI_FORMAT>(binds.write_texture.format);
        write.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        s.device->CreateUnorderedAccessView(static_cast<ID3D12Resource*>(binds.write_texture.texture), nullptr, &write,
                                            cpu(kWritesAt + kPassWrites - 1u));
    }

    list->SetComputeRootSignature(s.set->root.Get());
    list->SetPipelineState(s.set->pipelines[index].Get());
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
        list->SetComputeRootDescriptorTable(7, gpu_at(kWritesAt));
    }
    if (binds.counters) {
        list->SetComputeRootUnorderedAccessView(8, s.counters->GetGPUVirtualAddress());
    }
    // A write that follows another pass's write of a buffer in write use waits for it.
    const auto written = [&](std::uint32_t buffer, bool apart) {
        State::OwnBuffer& own = s.buffers[buffer];
        if (own.written && !(own.apart && apart)) {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            barrier.UAV.pResource = own.buffer.Get();
            list->ResourceBarrier(1, &barrier);
        }
        own.written = true;
        own.apart = apart;
    };
    if (binds.write_buffer < s.buffers.size() && s.buffers[binds.write_buffer].buffer != nullptr) {
        written(binds.write_buffer, binds.write_apart);
        list->SetComputeRootUnorderedAccessView(9, s.buffers[binds.write_buffer].buffer->GetGPUVirtualAddress());
    }
    // The SHaRC cache: a buffer read is in read use (buffer_for), one written in write use (the cache's atomics are a
    // pass's input to the next).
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
            written(sharc_writes[i], false);
            list->SetComputeRootUnorderedAccessView(kSharcParam + 2u + i, resource->GetGPUVirtualAddress());
        }
    }
    // The pass by name, for PIX and RenderDoc. A lost card's records (dump_device_removal) count it, without its text.
    list->SetMarker(1u, kRtShaderNames[index], static_cast<UINT>(std::strlen(kRtShaderNames[index]) + 1u));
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

std::uint64_t Backend::timed_since(unsigned from, unsigned to, unsigned frame_slot) const {
    const State& s = *state_;
    const unsigned slot = frame_slot % kFramesInFlight;
    if (s.times_mapped == nullptr || from >= kTimedStretches || to >= kTimedStretches || !s.timed[slot][from] || !s.timed[slot][to]) {
        return ~std::uint64_t{0};
    }
    const std::uint64_t first = s.times_mapped[std::size_t{slot * kTimedStretches + from} * 2u];
    const std::uint64_t last = s.times_mapped[std::size_t{slot * kTimedStretches + to} * 2u + 1u];
    return last >= first ? last - first : ~std::uint64_t{0};
}

namespace {

// A queue's timestamp in milliseconds on the CPU's clock (QueryPerformanceCounter), by the queue's calibration: the
// GPU's tick and the CPU's counter read at one moment.
bool cpu_ms_of(ID3D12CommandQueue* queue, std::uint64_t frequency, std::uint64_t ticks, double& ms) {
    UINT64 gpu = 0u, cpu = 0u;
    LARGE_INTEGER cpu_frequency{};
    if (queue == nullptr || frequency == 0u || FAILED(queue->GetClockCalibration(&gpu, &cpu)) ||
        !QueryPerformanceFrequency(&cpu_frequency) || cpu_frequency.QuadPart <= 0) {
        return false;
    }
    const double since = static_cast<double>(static_cast<std::int64_t>(ticks - gpu)) / static_cast<double>(frequency);  // seconds
    ms = (static_cast<double>(cpu) / static_cast<double>(cpu_frequency.QuadPart) + since) * 1000.0;
    return true;
}

}  // namespace

bool Backend::queue_times(unsigned frame_slot, void* graphics_queue, QueueTimes& out) const {
    State& s = *state_;
    const unsigned slot = frame_slot % kFramesInFlight;
    out = {};
    if (s.times_mapped == nullptr || !s.timed[slot][kTimedTracer] || s.ms_per_tick <= 0.0) {
        return false;
    }
    const std::uint64_t* const graphics = s.times_mapped + std::size_t{slot * kTimedStretches + kTimedTracer} * 2u;
    auto* const queue = static_cast<ID3D12CommandQueue*>(graphics_queue);
    UINT64 graphics_frequency = 0u;  // the renderer's queue's own, as its calibration counts
    if (queue == nullptr || FAILED(queue->GetTimestampFrequency(&graphics_frequency)) || graphics[1] <= graphics[0] || !cpu_ms_of(queue, graphics_frequency, graphics[0], out.graphics_begin_ms) ||
        !cpu_ms_of(queue, graphics_frequency, graphics[1], out.graphics_end_ms)) {
        return false;
    }
    if (s.async_timed[slot]) {
        s.async_timed[slot] = false;
        const std::uint64_t* const async = s.async_times_mapped + std::size_t{slot} * 2u;
        out.async = async[1] > async[0] && cpu_ms_of(s.compute_queue.Get(), s.async_frequency, async[0], out.async_begin_ms) &&
                    cpu_ms_of(s.compute_queue.Get(), s.async_frequency, async[1], out.async_end_ms);
    }
    if (s.timed[slot][kTimedAhead]) {
        s.timed[slot][kTimedAhead] = false;
        const std::uint64_t* const ahead = s.times_mapped + std::size_t{slot * kTimedStretches + kTimedAhead} * 2u;
        out.ahead = ahead[1] > ahead[0] && cpu_ms_of(queue, graphics_frequency, ahead[0], out.ahead_begin_ms) &&
                    cpu_ms_of(queue, graphics_frequency, ahead[1], out.ahead_end_ms);
    }
    return true;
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

std::uint32_t Backend::make_filled_image(ImageFormat format, std::uint32_t width, std::uint32_t height,
                                         std::span<const std::uint8_t> texels, const char* name) {
    State& s = *state_;
    const std::uint64_t row = std::uint64_t{width} * image_texel_bytes(format);
    if (width == 0u || height == 0u || texels.size() != row * height || s.commands == nullptr) {
        return kNoImage;
    }
    const std::uint32_t image = make_image(format, width, height, name, 1u);
    if (image == kNoImage) {
        return kNoImage;
    }
    State::Image& target = s.images[image];
    const D3D12_RESOURCE_DESC desc = target.texture->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT rows = 0u;
    UINT64 row_bytes = 0u, total = 0u;
    s.device->GetCopyableFootprints(&desc, 0u, 1u, 0u, &footprint, &rows, &row_bytes, &total);
    ComPtr<ID3D12Resource> upload = s.buffer(total, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE,
                                             L"Nebula RT Upload");
    void* mapped = nullptr;
    const D3D12_RANGE none{0u, 0u};
    if (upload == nullptr || rows != height || row_bytes != row || FAILED(upload->Map(0u, &none, &mapped)) || mapped == nullptr) {
        free_image(image);
        return kNoImage;
    }
    // Each row at the footprint's pitch (a multiple of 256 bytes).
    for (std::uint32_t y = 0; y < height; ++y) {
        std::memcpy(static_cast<std::uint8_t*>(mapped) + footprint.Offset + std::uint64_t{y} * footprint.Footprint.RowPitch,
                    texels.data() + std::uint64_t{y} * row, row);
    }
    upload->Unmap(0u, nullptr);
    BarriersD3D12 to_copy{s.commands.Get()};
    to_copy.texture(target.texture.Get(), target.use, gpu::Use::CopyDest);
    to_copy.issue();
    D3D12_TEXTURE_COPY_LOCATION destination{};
    destination.pResource = target.texture.Get();
    destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    destination.SubresourceIndex = 0u;
    D3D12_TEXTURE_COPY_LOCATION source{};
    source.pResource = upload.Get();
    source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    source.PlacedFootprint = footprint;
    s.commands->CopyTextureRegion(&destination, 0u, 0u, 0u, &source, nullptr);
    BarriersD3D12 to_read{s.commands.Get()};
    to_read.texture(target.texture.Get(), gpu::Use::CopyDest, gpu::Use::ComputeRead);
    to_read.issue();
    target.use = gpu::Use::ComputeRead;
    target.prepared = false;
    s.uploads.emplace_back(s.frames, std::move(upload));
    return image;
}

void Backend::free_buffer(std::uint32_t buffer) noexcept {
    if (state_ != nullptr && buffer < state_->buffers.size()) {
        state_->buffers[buffer] = State::OwnBuffer{};
    }
}

// The instances pass writes the rows Direct3D 12 and Vulkan build from (rt_scene.h Instance).
InstanceForm Backend::instance_form() const noexcept { return InstanceForm::Rows; }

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
bool Backend::micromaps() const noexcept { return state_ != nullptr && state_->set->micromaps; }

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

// ---- Programs of their own layout (rt_backend.h). Their images are made with a legacy state and changed by legacy
// transitions of each mip (all its layers), which the enhanced path's whole-texture barriers cannot name; nothing else
// changes them, so the two never meet on one resource.

namespace {

constexpr D3D12_RESOURCE_STATES kProgramRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr D3D12_RESOURCE_STATES kProgramWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

[[nodiscard]] UINT program_layers(const ProgramImageDesc& desc) noexcept {
    return desc.dim == ProgramDim::Tex3D ? 1u : desc.dim == ProgramDim::Cube ? 6u : desc.layers;
}

[[nodiscard]] D3D12_RESOURCE_DESC program_resource(const ProgramImageDesc& desc, DXGI_FORMAT format) noexcept {
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = desc.dim == ProgramDim::Tex3D ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = desc.width;
    rd.Height = desc.height;
    rd.DepthOrArraySize = static_cast<UINT16>(desc.dim == ProgramDim::Tex3D ? desc.depth : program_layers(desc));
    rd.MipLevels = static_cast<UINT16>(desc.mips);
    rd.Format = format;
    rd.SampleDesc.Count = 1;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    return rd;
}

// A read view of `dim` over mips [first, first + count) (an image of the renderer's: count ~0u, every mip).
[[nodiscard]] D3D12_SHADER_RESOURCE_VIEW_DESC program_srv(ProgramDim dim, DXGI_FORMAT format, UINT first, UINT count, UINT layers) noexcept {
    D3D12_SHADER_RESOURCE_VIEW_DESC d{};
    d.Format = format;
    d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    switch (dim) {
    case ProgramDim::Tex2DArray:
        d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        d.Texture2DArray.MostDetailedMip = first;
        d.Texture2DArray.MipLevels = count;
        d.Texture2DArray.ArraySize = layers;
        break;
    case ProgramDim::Tex3D:
        d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
        d.Texture3D.MostDetailedMip = first;
        d.Texture3D.MipLevels = count;
        break;
    case ProgramDim::Cube:
        d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
        d.TextureCube.MostDetailedMip = first;
        d.TextureCube.MipLevels = count;
        break;
    case ProgramDim::Tex2D:
    case ProgramDim::None:
        d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        d.Texture2D.MostDetailedMip = first;
        d.Texture2D.MipLevels = count;
        break;
    }
    return d;
}

// A write view of `dim` of mip `mip` (a volume's slices at that mip).
[[nodiscard]] D3D12_UNORDERED_ACCESS_VIEW_DESC program_uav(ProgramDim dim, DXGI_FORMAT format, UINT mip, UINT layers, UINT depth) noexcept {
    D3D12_UNORDERED_ACCESS_VIEW_DESC d{};
    d.Format = format;
    switch (dim) {
    case ProgramDim::Tex2DArray:
        d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
        d.Texture2DArray.MipSlice = mip;
        d.Texture2DArray.ArraySize = layers;
        break;
    case ProgramDim::Tex3D:
        d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
        d.Texture3D.MipSlice = mip;
        d.Texture3D.WSize = depth;
        break;
    case ProgramDim::Tex2D:
    case ProgramDim::Cube:
    case ProgramDim::None:
        d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        d.Texture2D.MipSlice = mip;
        break;
    }
    return d;
}

[[nodiscard]] D3D12_RESOURCE_BARRIER transition_of(ID3D12Resource* resource, UINT subresource, D3D12_RESOURCE_STATES before,
                                                   D3D12_RESOURCE_STATES after) noexcept {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = subresource;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    return barrier;
}

[[nodiscard]] D3D12_RESOURCE_BARRIER uav_barrier(ID3D12Resource* resource) noexcept {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    barrier.UAV.pResource = resource;
    return barrier;
}

}  // namespace

// Mip `mip` of a program image (every layer) into `after`, the barriers appended to `out`; what programs wrote there
// is ordered by the change. Nothing when it is in that state already.
void Backend::State::program_mip_to(std::uint32_t handle, std::uint32_t mip, D3D12_RESOURCE_STATES after,
                                    std::vector<D3D12_RESOURCE_BARRIER>& out) {
    ProgramImage& image = program_images[handle];
    image.written[mip] = false;
    if (image.states[mip] == after) {
        return;
    }
    const UINT layers = program_layers(image.desc);
    for (UINT layer = 0; layer < layers; ++layer) {
        out.push_back(transition_of(image.texture.Get(), mip + layer * image.desc.mips, image.states[mip], after));
    }
    image.states[mip] = after;
}

std::uint32_t Backend::make_program(std::string_view name, std::span<const ProgramBinding> layout) {
    if (state_ == nullptr) {
        return kNoProgram;
    }
    State& s = *state_;
    const std::string named(name);
    if (std::find(s.program_refused.begin(), s.program_refused.end(), named) != s.program_refused.end()) {
        return kNoProgram;
    }
    const auto refuse = [&](std::string_view why) {
        std::fprintf(stderr, "[rt] program %s: %.*s\n", named.c_str(), static_cast<int>(why.size()), why.data());
        s.program_refused.push_back(named);
        return kNoProgram;
    };
    const RtShaderBytes bytes = rt_extra_shader(name);
    if (bytes.size == 0u) {
        return refuse("not in this build");
    }
    if (const std::string_view fault = program_layout_fault(layout); !fault.empty()) {
        return refuse(fault);
    }
    State::Program program;
    program.layout.assign(layout.begin(), layout.end());
    std::vector<D3D12_ROOT_PARAMETER> params;
    std::vector<D3D12_DESCRIPTOR_RANGE> ranges;
    std::vector<D3D12_STATIC_SAMPLER_DESC> samplers;
    params.reserve(layout.size() + 1u);
    ranges.reserve(layout.size());
    for (std::size_t i = 0; i < layout.size(); ++i) {
        const ProgramBinding& b = layout[i];
        switch (b.kind) {
        case ProgramBind::Constants:
        case ProgramBind::Buffer:
        case ProgramBind::RwBuffer: {
            D3D12_ROOT_PARAMETER p{};
            p.ParameterType = b.kind == ProgramBind::Constants ? D3D12_ROOT_PARAMETER_TYPE_CBV
                              : b.kind == ProgramBind::Buffer  ? D3D12_ROOT_PARAMETER_TYPE_SRV
                                                               : D3D12_ROOT_PARAMETER_TYPE_UAV;
            p.Descriptor.ShaderRegister = b.reg;
            p.Descriptor.RegisterSpace = b.space;
            p.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            program.place[i] = static_cast<std::uint32_t>(params.size());
            params.push_back(p);
            break;
        }
        case ProgramBind::Texture:
        case ProgramBind::RwTexture: {
            D3D12_DESCRIPTOR_RANGE r{};
            r.RangeType = b.kind == ProgramBind::Texture ? D3D12_DESCRIPTOR_RANGE_TYPE_SRV : D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
            r.NumDescriptors = b.count;
            r.BaseShaderRegister = b.reg;
            r.RegisterSpace = b.space;
            r.OffsetInDescriptorsFromTableStart = program.table_slots;
            program.place[i] = program.table_slots;
            program.table_slots += b.count;
            ranges.push_back(r);
            break;
        }
        case ProgramBind::Sampler: {
            D3D12_STATIC_SAMPLER_DESC d{};
            d.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            const D3D12_TEXTURE_ADDRESS_MODE mode =
                b.sampler == ProgramSampler::Wrap ? D3D12_TEXTURE_ADDRESS_MODE_WRAP : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            d.AddressU = d.AddressV = d.AddressW = mode;
            d.MaxAnisotropy = 1u;
            d.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
            d.BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_BLACK;
            d.MaxLOD = D3D12_FLOAT32_MAX;
            d.ShaderRegister = b.reg;
            d.RegisterSpace = b.space;
            d.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            program.place[i] = static_cast<std::uint32_t>(samplers.size());
            samplers.push_back(d);
            break;
        }
        }
    }
    if (!ranges.empty()) {
        D3D12_ROOT_PARAMETER p{};
        p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p.DescriptorTable.NumDescriptorRanges = static_cast<UINT>(ranges.size());
        p.DescriptorTable.pDescriptorRanges = ranges.data();
        p.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        program.table = static_cast<std::uint32_t>(params.size());
        params.push_back(p);
    }
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = static_cast<UINT>(params.size());
    desc.pParameters = params.data();
    desc.NumStaticSamplers = static_cast<UINT>(samplers.size());
    desc.pStaticSamplers = samplers.empty() ? nullptr : samplers.data();
    ComPtr<ID3DBlob> blob, errors;
    if (FAILED(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) ||
        FAILED(s.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&program.root)))) {
        return refuse("the root signature was refused");
    }
    D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline_desc{};
    pipeline_desc.pRootSignature = program.root.Get();
    pipeline_desc.CS = {bytes.data, bytes.size};
    if (FAILED(s.device->CreateComputePipelineState(&pipeline_desc, IID_PPV_ARGS(&program.pipeline)))) {
        return refuse("the driver refused its pipeline");
    }
    const std::wstring wide(named.begin(), named.end());
    program.pipeline->SetName(wide.c_str());
    // The empty views' buffers, made with the first program.
    if (s.program_empty_read == nullptr) {
        s.program_empty_read = s.buffer(65536u, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_NONE,
                                        L"Nebula RT Program Empty Read");
        s.program_empty_write = s.buffer(65536u, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
                                         D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"Nebula RT Program Empty Write");
        if (s.program_empty_read == nullptr || s.program_empty_write == nullptr) {
            s.program_empty_read.Reset();
            s.program_empty_write.Reset();
            return refuse("no memory for its empty views");
        }
    }
    s.programs.push_back(std::move(program));
    return static_cast<std::uint32_t>(s.programs.size() - 1u);
}

std::uint32_t Backend::make_program_image(const ProgramImageDesc& desc, const char* name) {
    if (state_ == nullptr || !program_image_fault(desc).empty()) {
        return kNoImage;
    }
    State& s = *state_;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    const D3D12_RESOURCE_DESC rd = program_resource(desc, format_of(desc.format));
    State::ProgramImage image;
    if (FAILED(s.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &rd, kProgramWrite, nullptr, IID_PPV_ARGS(&image.texture)))) {
        return kNoImage;
    }
    if (name != nullptr) {
        image.texture->SetName(std::wstring(name, name + std::strlen(name)).c_str());
    }
    image.desc = desc;
    image.format = rd.Format;
    image.states.fill(kProgramWrite);
    image.bytes = s.device->GetResourceAllocationInfo(0u, 1u, &rd).SizeInBytes;
    for (std::uint32_t i = 0; i < s.program_images.size(); ++i) {
        if (s.program_images[i].texture == nullptr) {
            s.program_images[i] = std::move(image);
            return i;
        }
    }
    s.program_images.push_back(std::move(image));
    return static_cast<std::uint32_t>(s.program_images.size() - 1u);
}

std::uint32_t Backend::make_filled_program_image(const ProgramImageDesc& desc, std::span<const std::uint8_t> texels, const char* name) {
    if (state_ == nullptr || state_->commands == nullptr || !program_image_fault(desc).empty() || texels.size() != program_image_bytes(desc)) {
        return kNoImage;
    }
    State& s = *state_;
    const std::uint32_t handle = make_program_image(desc, name);
    if (handle == kNoImage) {
        return kNoImage;
    }
    State::ProgramImage& image = s.program_images[handle];
    const D3D12_RESOURCE_DESC rd = image.texture->GetDesc();
    const UINT layers = program_layers(desc);
    const std::uint64_t row = std::uint64_t{desc.width} * image_texel_bytes(desc.format);
    const UINT slices = desc.dim == ProgramDim::Tex3D ? desc.depth : 1u;
    // Each layer's mip 0 at its own footprint (512-byte placement), one upload buffer for all.
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(layers);
    std::uint64_t total = 0u;
    for (UINT layer = 0; layer < layers; ++layer) {
        UINT rows = 0u;
        UINT64 row_bytes = 0u, bytes = 0u;
        total = (total + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1u) & ~std::uint64_t{D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1u};
        s.device->GetCopyableFootprints(&rd, layer * desc.mips, 1u, total, &footprints[layer], &rows, &row_bytes, &bytes);
        if (rows != desc.height || row_bytes != row) {
            free_program_image(handle);
            return kNoImage;
        }
        total = footprints[layer].Offset + bytes;
    }
    ComPtr<ID3D12Resource> upload = s.buffer(total, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE,
                                             L"Nebula RT Upload");
    void* mapped = nullptr;
    const D3D12_RANGE none{0u, 0u};
    if (upload == nullptr || FAILED(upload->Map(0u, &none, &mapped)) || mapped == nullptr) {
        free_program_image(handle);
        return kNoImage;
    }
    const std::uint8_t* from = texels.data();
    for (UINT layer = 0; layer < layers; ++layer) {
        const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& f = footprints[layer];
        for (UINT slice = 0; slice < slices; ++slice) {
            for (std::uint32_t y = 0; y < desc.height; ++y, from += row) {
                std::memcpy(static_cast<std::uint8_t*>(mapped) + f.Offset + (std::uint64_t{slice} * desc.height + y) * f.Footprint.RowPitch,
                            from, row);
            }
        }
    }
    upload->Unmap(0u, nullptr);
    std::vector<D3D12_RESOURCE_BARRIER>& barriers = s.program_barriers;
    barriers.clear();
    s.program_mip_to(handle, 0u, D3D12_RESOURCE_STATE_COPY_DEST, barriers);
    s.commands->ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());
    for (UINT layer = 0; layer < layers; ++layer) {
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = image.texture.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        destination.SubresourceIndex = layer * desc.mips;
        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = upload.Get();
        source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        source.PlacedFootprint = footprints[layer];
        s.commands->CopyTextureRegion(&destination, 0u, 0u, 0u, &source, nullptr);
    }
    barriers.clear();
    s.program_mip_to(handle, 0u, kProgramRead, barriers);
    s.commands->ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());
    s.uploads.emplace_back(s.frames, std::move(upload));
    return handle;
}

void Backend::free_program_image(std::uint32_t image) noexcept {
    if (state_ != nullptr && image < state_->program_images.size()) {
        state_->program_images[image] = State::ProgramImage{};
    }
}

bool Backend::dispatch_program(std::uint32_t index, const ProgramBinds& binds, std::uint32_t groups_x, std::uint32_t groups_y,
                               std::uint32_t groups_z) {
    if (state_ == nullptr) {
        return false;
    }
    State& s = *state_;
    if (index >= s.programs.size() || groups_x == 0u || groups_y == 0u || groups_z == 0u || s.commands == nullptr || s.descriptors == nullptr) {
        return false;
    }
    const State::Program& program = s.programs[index];
    const std::vector<ProgramBinding>& layout = program.layout;
    // Every reference checked and the mips written found first: nothing is recorded for a dispatch that is refused.
    const ProgramCheck check = program_check(
        layout, binds, &s,
        [](const void* context, std::uint32_t handle) -> const ProgramImageDesc* {
            const State& st = *static_cast<const State*>(context);
            return handle < st.program_images.size() && st.program_images[handle].texture != nullptr ? &st.program_images[handle].desc : nullptr;
        },
        [](const void* context, std::uint32_t handle) {
            const State& st = *static_cast<const State*>(context);
            return handle < st.buffers.size() && st.buffers[handle].buffer != nullptr;
        });
    if (!check.ok) {
        if (check.why != s.program_check_told) {
            s.program_check_told = check.why;
            std::fprintf(stderr, "[rt] a program's dispatch was refused at binding %u: %s\n", check.binding, check.why != nullptr ? check.why : "?");
        }
        return false;
    }
    // The uses: images' mips read or written, buffers read or written, a layer's write through a 2D image.
    std::vector<D3D12_RESOURCE_BARRIER>& barriers = s.program_barriers;
    barriers.clear();
    std::array<std::uint32_t, kProgramBindingsMost> scratch_of{};
    scratch_of.fill(~0u);
    for (std::size_t i = 0; i < layout.size(); ++i) {
        const ProgramRef& r = binds.refs[i];
        if (layout[i].kind != ProgramBind::RwTexture || r.kind != ProgramRef::Kind::Image || r.layer == ProgramRef::kAllLayers) {
            continue;
        }
        // The 2D image this layer is written through: one of this format and size, kept, and no other binding's of this
        // dispatch (two outputs of one shape written through one image held only the last one's texels).
        const State::ProgramImage& image = s.program_images[r.handle];
        const std::uint32_t w = std::max(image.desc.width >> r.mip, 1u), h = std::max(image.desc.height >> r.mip, 1u);
        std::uint32_t at = 0u;
        while (at < s.layer_scratch.size() &&
               (std::find(scratch_of.begin(), scratch_of.begin() + static_cast<std::ptrdiff_t>(i), at) != scratch_of.begin() + static_cast<std::ptrdiff_t>(i) ||
                s.layer_scratch[at].format != image.format || s.layer_scratch[at].width != w || s.layer_scratch[at].height != h)) {
            ++at;
        }
        if (at == s.layer_scratch.size()) {
            const ProgramImageDesc d{image.desc.format, ProgramDim::Tex2D, w, h, 1u, 1u, 1u};
            State::LayerScratch made;
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            const D3D12_RESOURCE_DESC rd = program_resource(d, image.format);
            if (FAILED(s.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &rd, kProgramWrite, nullptr, IID_PPV_ARGS(&made.texture)))) {
                return false;  // nothing recorded or changed yet
            }
            made.texture->SetName(L"Nebula RT Program Layer");
            made.format = image.format;
            made.width = w;
            made.height = h;
            s.layer_scratch.push_back(std::move(made));
        }
        scratch_of[i] = at;
    }
    for (std::size_t i = 0; i < layout.size(); ++i) {
        const ProgramBinding& b = layout[i];
        const ProgramRef& r = binds.refs[i];
        if (r.kind == ProgramRef::Kind::None || r.kind == ProgramRef::Kind::View) {
            continue;
        }
        if (b.kind == ProgramBind::Texture) {
            for (std::uint32_t mip = r.mip; mip < check.read_end[i]; ++mip) {
                s.program_mip_to(r.handle, mip, kProgramRead, barriers);
            }
        } else if (b.kind == ProgramBind::RwTexture && scratch_of[i] != ~0u) {
            State::LayerScratch& scratch = s.layer_scratch[scratch_of[i]];
            if (scratch.state != kProgramWrite) {
                barriers.push_back(transition_of(scratch.texture.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, scratch.state, kProgramWrite));
                scratch.state = kProgramWrite;
            }
        } else if (b.kind == ProgramBind::RwTexture) {
            State::ProgramImage& image = s.program_images[r.handle];
            bool ordered = false;
            for (std::uint32_t mip = 0; mip < image.desc.mips; ++mip) {
                if ((check.written[i] & (1u << mip)) == 0u) {
                    continue;
                }
                if (image.states[mip] != kProgramWrite) {
                    s.program_mip_to(r.handle, mip, kProgramWrite, barriers);
                } else if (image.written[mip] && !ordered) {
                    barriers.push_back(uav_barrier(image.texture.Get()));  // written again: the last write first
                    ordered = true;
                }
            }
        } else if (b.kind == ProgramBind::Buffer) {
            State::OwnBuffer& own = s.buffers[r.handle];
            if (!own.for_builds) {
                barriers.push_back(transition_of(own.buffer.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, kProgramWrite, kProgramRead));
                own.for_builds = true;
                own.written = false;
            }
        } else if (b.kind == ProgramBind::RwBuffer) {
            State::OwnBuffer& own = s.buffers[r.handle];
            if (own.for_builds) {
                barriers.push_back(transition_of(own.buffer.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, kProgramRead, kProgramWrite));
                own.for_builds = false;
            } else if (own.written) {
                barriers.push_back(uav_barrier(own.buffer.Get()));
            }
            own.written = false;
        }
    }
    ID3D12GraphicsCommandList4* const list = s.commands.Get();
    if (!barriers.empty()) {
        list->ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());
    }
    // The table: every texture binding's views (an empty view where none is given).
    const UINT step = s.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const DescriptorRing::Table table = program.table_slots != 0u ? s.descriptors->allocate(program.table_slots) : DescriptorRing::Table{};
    const auto cpu = [&](std::uint32_t slot) {
        D3D12_CPU_DESCRIPTOR_HANDLE handle = table.cpu;
        handle.ptr += static_cast<SIZE_T>(slot) * step;
        return handle;
    };
    for (std::size_t i = 0; i < layout.size() && program.table_slots != 0u; ++i) {
        const ProgramBinding& b = layout[i];
        const ProgramRef& r = binds.refs[i];
        if (b.kind == ProgramBind::Texture) {
            if (r.kind == ProgramRef::Kind::Image) {
                const State::ProgramImage& image = s.program_images[r.handle];
                const D3D12_SHADER_RESOURCE_VIEW_DESC view =
                    program_srv(b.dim, image.format, r.mip, check.read_end[i] - r.mip, program_layers(image.desc));
                s.device->CreateShaderResourceView(image.texture.Get(), &view, cpu(program.place[i]));
            } else if (r.kind == ProgramRef::Kind::View) {
                auto* const texture = static_cast<ID3D12Resource*>(r.view.texture);
                const D3D12_SHADER_RESOURCE_VIEW_DESC view =
                    program_srv(b.dim, static_cast<DXGI_FORMAT>(r.view.format), 0u, ~0u, texture->GetDesc().DepthOrArraySize);
                s.device->CreateShaderResourceView(texture, &view, cpu(program.place[i]));
            } else {
                const D3D12_SHADER_RESOURCE_VIEW_DESC view = program_srv(b.dim, DXGI_FORMAT_R8G8B8A8_UNORM, 0u, 1u, 1u);
                s.device->CreateShaderResourceView(nullptr, &view, cpu(program.place[i]));
            }
        } else if (b.kind == ProgramBind::RwTexture) {
            for (std::uint32_t k = 0; k < b.count; ++k) {
                const D3D12_CPU_DESCRIPTOR_HANDLE at = cpu(program.place[i] + k);
                const std::uint32_t mip = r.mip + k;
                if (r.kind == ProgramRef::Kind::Image && scratch_of[i] != ~0u) {
                    const State::LayerScratch& scratch = s.layer_scratch[scratch_of[i]];
                    const D3D12_UNORDERED_ACCESS_VIEW_DESC view = program_uav(ProgramDim::Tex2D, scratch.format, 0u, 1u, 1u);
                    s.device->CreateUnorderedAccessView(scratch.texture.Get(), nullptr, &view, at);
                } else if (r.kind == ProgramRef::Kind::View) {
                    auto* const texture = static_cast<ID3D12Resource*>(r.view.texture);
                    const D3D12_UNORDERED_ACCESS_VIEW_DESC view = program_uav(b.dim, static_cast<DXGI_FORMAT>(r.view.format), 0u,
                                                                              texture->GetDesc().DepthOrArraySize, texture->GetDesc().DepthOrArraySize);
                    s.device->CreateUnorderedAccessView(texture, nullptr, &view, at);
                } else if (r.kind == ProgramRef::Kind::Image && mip < 32u && (check.written[i] & (1u << mip)) != 0u) {
                    const State::ProgramImage& image = s.program_images[r.handle];
                    const D3D12_UNORDERED_ACCESS_VIEW_DESC view =
                        program_uav(b.dim, image.format, mip, program_layers(image.desc), std::max(image.desc.depth >> mip, 1u));
                    s.device->CreateUnorderedAccessView(image.texture.Get(), nullptr, &view, at);
                } else {
                    const D3D12_UNORDERED_ACCESS_VIEW_DESC view = program_uav(b.dim, DXGI_FORMAT_R32_UINT, 0u, 1u, 1u);
                    s.device->CreateUnorderedAccessView(nullptr, nullptr, &view, at);
                }
            }
        }
    }
    list->SetComputeRootSignature(program.root.Get());
    list->SetPipelineState(program.pipeline.Get());
    s.descriptors->bind(list);
    std::uint32_t constants = 0u;
    for (std::size_t i = 0; i < layout.size(); ++i) {
        const ProgramBinding& b = layout[i];
        const ProgramRef& r = binds.refs[i];
        switch (b.kind) {
        case ProgramBind::Constants: {
            const gpu::Address at = constants < binds.constants.size() ? binds.constants[constants].at : 0u;
            ++constants;
            list->SetComputeRootConstantBufferView(program.place[i], at != 0u ? at : s.program_empty_read->GetGPUVirtualAddress());
            break;
        }
        case ProgramBind::Buffer:
            list->SetComputeRootShaderResourceView(program.place[i], r.kind == ProgramRef::Kind::Buffer
                                                                         ? s.buffers[r.handle].buffer->GetGPUVirtualAddress()
                                                                         : s.program_empty_read->GetGPUVirtualAddress());
            break;
        case ProgramBind::RwBuffer:
            list->SetComputeRootUnorderedAccessView(program.place[i], r.kind == ProgramRef::Kind::Buffer
                                                                          ? s.buffers[r.handle].buffer->GetGPUVirtualAddress()
                                                                          : s.program_empty_write->GetGPUVirtualAddress());
            break;
        case ProgramBind::Texture:
        case ProgramBind::RwTexture:
        case ProgramBind::Sampler: break;
        }
    }
    if (program.table != ~0u) {
        list->SetComputeRootDescriptorTable(program.table, table.gpu);
    }
    list->Dispatch(groups_x, groups_y, groups_z);
    // What it wrote: the next program that writes or reads it waits (a UAV barrier, or the change of use); a layer
    // written through a 2D image is copied into its place now, ordered by the copy's own changes.
    for (std::size_t i = 0; i < layout.size(); ++i) {
        const ProgramRef& r = binds.refs[i];
        if (r.kind == ProgramRef::Kind::Buffer && layout[i].kind == ProgramBind::RwBuffer) {
            s.buffers[r.handle].written = true;
            s.buffers[r.handle].apart = false;
        }
        if (layout[i].kind != ProgramBind::RwTexture || r.kind != ProgramRef::Kind::Image) {
            continue;
        }
        State::ProgramImage& image = s.program_images[r.handle];
        if (scratch_of[i] == ~0u) {
            for (std::uint32_t mip = 0; mip < image.desc.mips; ++mip) {
                image.written[mip] = image.written[mip] || (check.written[i] & (1u << mip)) != 0u;
            }
            continue;
        }
        State::LayerScratch& scratch = s.layer_scratch[scratch_of[i]];
        const UINT subresource = r.mip + r.layer * image.desc.mips;
        const D3D12_RESOURCE_STATES kept = image.states[r.mip];
        const D3D12_RESOURCE_BARRIER to_copy[2] = {
            transition_of(scratch.texture.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, kProgramWrite, D3D12_RESOURCE_STATE_COPY_SOURCE),
            transition_of(image.texture.Get(), subresource, kept, D3D12_RESOURCE_STATE_COPY_DEST)};
        scratch.state = D3D12_RESOURCE_STATE_COPY_SOURCE;
        list->ResourceBarrier(kept == D3D12_RESOURCE_STATE_COPY_DEST ? 1u : 2u, to_copy);
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = image.texture.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        destination.SubresourceIndex = subresource;
        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = scratch.texture.Get();
        source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        source.SubresourceIndex = 0u;
        list->CopyTextureRegion(&destination, 0u, 0u, 0u, &source, nullptr);
        if (kept != D3D12_RESOURCE_STATE_COPY_DEST) {
            const D3D12_RESOURCE_BARRIER back = transition_of(image.texture.Get(), subresource, D3D12_RESOURCE_STATE_COPY_DEST, kept);
            list->ResourceBarrier(1u, &back);
        }
    }
    return true;
}

void Backend::program_reads(std::span<const std::uint32_t> images, std::span<const std::uint32_t> buffers) {
    if (state_ == nullptr || state_->commands == nullptr) {
        return;
    }
    State& s = *state_;
    std::vector<D3D12_RESOURCE_BARRIER>& barriers = s.program_barriers;
    barriers.clear();
    for (const std::uint32_t handle : images) {
        if (handle < s.program_images.size() && s.program_images[handle].texture != nullptr) {
            for (std::uint32_t mip = 0; mip < s.program_images[handle].desc.mips; ++mip) {
                s.program_mip_to(handle, mip, kProgramRead, barriers);
            }
        }
    }
    if (!barriers.empty()) {
        s.commands->ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());
    }
    for (const std::uint32_t buffer : buffers) {
        buffer_for(buffer, true);
    }
}

TextureView Backend::program_image_to_read(std::uint32_t image) {
    if (state_ == nullptr || image >= state_->program_images.size() || state_->program_images[image].texture == nullptr) {
        return {};
    }
    const std::uint32_t one[] = {image};
    program_reads(one, {});
    const State::ProgramImage& made = state_->program_images[image];
    return TextureView{made.texture.Get(), static_cast<std::uint32_t>(made.format)};
}

std::uint32_t Backend::program_images_live(std::uint64_t& bytes) const noexcept {
    bytes = 0u;
    std::uint32_t count = 0u;
    if (state_ != nullptr) {
        for (const State::ProgramImage& image : state_->program_images) {
            if (image.texture != nullptr) {
                ++count;
                bytes += image.bytes;
            }
        }
    }
    return count;
}

}  // namespace galaxy::render::rt
