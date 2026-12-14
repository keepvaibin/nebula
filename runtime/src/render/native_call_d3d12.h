#pragma once

// native_call_pass's barriers on Direct3D 12. The contract names the targets' states (D3D12_RESOURCE_STATE_*), and a mod may
// change them by state barriers. A host on enhanced barriers keeps layouts instead, which state barriers may not touch: only
// a texture in the common layout passes from one kind to the other, so there each target goes through it on the way to the
// mod and on the way back.

#include "barriers_d3d12.h"
#include "native_call_pass.h"

namespace galaxy::render {

class NativeCallD3D12 {
public:
    NativeCallD3D12(ID3D12GraphicsCommandList* list, ID3D12Resource* colour, ID3D12Resource* depth) noexcept
        : list_(list), changes_(list), colour_(colour), depth_(depth) {}

    void wait_all() {
        ID3D12GraphicsCommandList7* list7 = nullptr;
        if (BarrierPath::enhanced()) {
            (void)list_->QueryInterface(IID_PPV_ARGS(&list7));
        }
        if (list7 != nullptr) {
            D3D12_GLOBAL_BARRIER all{};
            all.SyncBefore = D3D12_BARRIER_SYNC_ALL;
            all.SyncAfter = D3D12_BARRIER_SYNC_ALL;
            all.AccessBefore = D3D12_BARRIER_ACCESS_COMMON;
            all.AccessAfter = D3D12_BARRIER_ACCESS_COMMON;
            D3D12_BARRIER_GROUP group{};
            group.Type = D3D12_BARRIER_TYPE_GLOBAL;
            group.NumBarriers = 1u;
            group.pGlobalBarriers = &all;
            list7->Barrier(1u, &group);
            list7->Release();
            return;
        }
        // Writes through unordered access, of every resource: the one hazard left to a barrier where no state changes.
        D3D12_RESOURCE_BARRIER all{};
        all.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        list_->ResourceBarrier(1u, &all);
    }
    void change(NativeTarget target, gpu::Use from, gpu::Use to) {
        changes_.texture(target == NativeTarget::Colour ? colour_ : depth_, from, to);
    }
    void issue() {
        changes_.issue();
        changes_.clear();
    }
    void give(bool depth) {
        if (both_kinds()) {
            layouts(depth, true);
            states(depth, true);
        }
    }
    void take(bool depth) {
        if (both_kinds()) {
            states(depth, false);
            layouts(depth, false);
        }
    }

private:
    // Whether `changes_` records enhanced barriers.
    [[nodiscard]] bool both_kinds() const {
        ID3D12GraphicsCommandList7* list7 = nullptr;
        if (!BarrierPath::enhanced() || FAILED(list_->QueryInterface(IID_PPV_ARGS(&list7)))) {
            return false;
        }
        list7->Release();
        return true;
    }
    void layouts(bool depth, bool giving) {
        const auto pass = [&](NativeTarget target, gpu::Use use) {
            change(target, giving ? use : gpu::Use::Common, giving ? gpu::Use::Common : use);
        };
        pass(NativeTarget::Colour, kContractColour);
        if (depth) {
            pass(NativeTarget::Depth, kContractDepth);
        }
        issue();
    }
    void states(bool depth, bool giving) {
        D3D12_RESOURCE_BARRIER out[2]{};
        const auto turn = [&](D3D12_RESOURCE_BARRIER& b, ID3D12Resource* target, gpu::Use use) {
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = target;
            b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            b.Transition.StateBefore = giving ? D3D12_RESOURCE_STATE_COMMON : legacy_state(use);
            b.Transition.StateAfter = giving ? legacy_state(use) : D3D12_RESOURCE_STATE_COMMON;
        };
        turn(out[0], colour_, kContractColour);
        if (depth) {
            turn(out[1], depth_, kContractDepth);
        }
        list_->ResourceBarrier(depth ? 2u : 1u, out);
    }

    ID3D12GraphicsCommandList* list_;
    BarriersD3D12 changes_;
    ID3D12Resource* colour_;
    ID3D12Resource* depth_;
};

}  // namespace galaxy::render
