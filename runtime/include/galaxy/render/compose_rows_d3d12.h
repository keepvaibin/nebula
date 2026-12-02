#pragma once

// The compose pass on Direct3D 12 (compose_rows.hlsl; its inputs in compose_rows_shape.h): one dispatch a walk that
// writes the compose blocks' rows into the rows ring the draws read.

#include "galaxy/windows_api.h"
#include "galaxy/render/compose_rows_shape.h"

#include <d3d12.h>
#include <wrl/client.h>

namespace galaxy::render {

class ComposeRowsD3D12 {
public:
    ComposeRowsD3D12() = default;
    ComposeRowsD3D12(const ComposeRowsD3D12&) = delete;
    ComposeRowsD3D12& operator=(const ComposeRowsD3D12&) = delete;

    bool initialize(ID3D12Device* device);
    void shutdown();
    [[nodiscard]] bool ready() const noexcept { return pipeline_ != nullptr; }

    // The ring's read state at a submission's start, from the common state every buffer decays to at the end of one
    // (legacy barriers; the enhanced model gives a buffer no state).
    static void begin_submission(ID3D12GraphicsCommandList* list, ID3D12Resource* ring);
    // The pass over `ring` (its whole buffer from `base`, in its read state before and after). It leaves its compute
    // pipeline set: the caller sets its draws' pipeline again.
    void record(ID3D12GraphicsCommandList* list, ID3D12Resource* ring, D3D12_GPU_VIRTUAL_ADDRESS base,
                const compose::Constants& constants);

private:
    Microsoft::WRL::ComPtr<ID3D12RootSignature> root_signature_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline_;
};

}  // namespace galaxy::render
