// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/compose_rows_d3d12.h"

#include "render/core/utility_pipeline_d3d12.h"
#include "barriers_d3d12.h"

#include <iostream>

#include "compose_cs.h"

namespace galaxy::render {

namespace {

// The ring as the draws read it: rows through a root shader resource view, the instance table through a root constant
// buffer view (an explicit state that covers both; the enhanced model's accesses the same).
constexpr D3D12_RESOURCE_STATES kRingRead = D3D12_RESOURCE_STATE_GENERIC_READ;
constexpr D3D12_BARRIER_ACCESS kRingReadAccess = D3D12_BARRIER_ACCESS_SHADER_RESOURCE | D3D12_BARRIER_ACCESS_CONSTANT_BUFFER;

void ring_barrier(ID3D12GraphicsCommandList* list, ID3D12Resource* ring, bool to_write) {
    if (BarrierPath::enhanced()) {
        Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList7> list7;
        if (SUCCEEDED(list->QueryInterface(IID_PPV_ARGS(&list7)))) {
            D3D12_BUFFER_BARRIER barrier{};
            barrier.SyncBefore = to_write ? D3D12_BARRIER_SYNC_ALL_SHADING : D3D12_BARRIER_SYNC_COMPUTE_SHADING;
            barrier.SyncAfter = to_write ? D3D12_BARRIER_SYNC_COMPUTE_SHADING : D3D12_BARRIER_SYNC_ALL_SHADING;
            barrier.AccessBefore = to_write ? kRingReadAccess : D3D12_BARRIER_ACCESS_UNORDERED_ACCESS;
            barrier.AccessAfter = to_write ? D3D12_BARRIER_ACCESS_UNORDERED_ACCESS : kRingReadAccess;
            barrier.pResource = ring;
            barrier.Offset = 0u;
            barrier.Size = UINT64_MAX;
            D3D12_BARRIER_GROUP group{};
            group.Type = D3D12_BARRIER_TYPE_BUFFER;
            group.NumBarriers = 1u;
            group.pBufferBarriers = &barrier;
            list7->Barrier(1u, &group);
            return;
        }
    }
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = ring;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = to_write ? kRingRead : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    barrier.Transition.StateAfter = to_write ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : kRingRead;
    list->ResourceBarrier(1u, &barrier);
}

}  // namespace

bool ComposeRowsD3D12::initialize(ID3D12Device* device) {
    shutdown();
    if (device == nullptr) {
        return false;
    }
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.Num32BitValues = sizeof(compose::Constants) / 4u;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    D3D12_ROOT_SIGNATURE_DESC rsd{};
    rsd.NumParameters = 2;
    rsd.pParameters = params;
    Microsoft::WRL::ComPtr<ID3DBlob> blob;
    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) ||
        FAILED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                           IID_PPV_ARGS(&root_signature_)))) {
        std::cerr << "[compose] root signature failed\n";
        return false;
    }
    D3D12_COMPUTE_PIPELINE_STATE_DESC cd{};
    cd.pRootSignature = root_signature_.Get();
    cd.CS = {g_compose_cs, sizeof(g_compose_cs)};
    if (FAILED(core::utility_pipeline(device, cd, &pipeline_))) {
        std::cerr << "[compose] pipeline failed\n";
        root_signature_.Reset();
        return false;
    }
    return true;
}

void ComposeRowsD3D12::shutdown() {
    pipeline_.Reset();
    root_signature_.Reset();
}

void ComposeRowsD3D12::begin_submission(ID3D12GraphicsCommandList* list, ID3D12Resource* ring) {
    if (BarrierPath::enhanced() || ring == nullptr) {
        return;
    }
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = ring;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
    barrier.Transition.StateAfter = kRingRead;
    list->ResourceBarrier(1u, &barrier);
}

void ComposeRowsD3D12::record(ID3D12GraphicsCommandList* list, ID3D12Resource* ring, D3D12_GPU_VIRTUAL_ADDRESS base,
                              const compose::Constants& constants) {
    if (!ready() || ring == nullptr || constants.job_count == 0u) {
        return;
    }
    ring_barrier(list, ring, true);
    list->SetComputeRootSignature(root_signature_.Get());
    list->SetPipelineState(pipeline_.Get());
    list->SetComputeRoot32BitConstants(0u, sizeof(compose::Constants) / 4u, &constants, 0u);
    list->SetComputeRootUnorderedAccessView(1u, base);
    list->Dispatch((constants.job_count + compose::kGroupThreads - 1u) / compose::kGroupThreads, 1u, 1u);
    ring_barrier(list, ring, false);
}

}  // namespace galaxy::render
