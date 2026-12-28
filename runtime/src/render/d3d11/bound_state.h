// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What a pass's draws have bound so far (RendererD3D11::flush_draws): a call that would bind what is bound already is not
// made. Pipelines share their states, layouts and programs, and a draw's table is new each time where its views seldom are,
// so most of these calls changed nothing and the driver looked at each. It lives for one replay of recorded draws: whatever
// binds state between two replays (the utility draws, the post chain) is never behind it.
#pragma once

#include "galaxy/render/d3d11/d3d11_context.h"

#include <cstdint>

namespace galaxy::render::d3d11 {

// `Ctx`: ID3D11DeviceContext (a test's stand-in has the same calls).
template <typename Ctx>
class BoundState {
public:
    explicit BoundState(Ctx* ctx) noexcept : ctx_(ctx) {}

    void pipeline(const Pipeline& p) {
        const bool first = !known_;
        known_ = true;
        if (first || p.input.Get() != input_) {
            input_ = p.input.Get();
            ctx_->IASetInputLayout(input_);
        }
        if (first || p.vertex.Get() != vertex_) {
            vertex_ = p.vertex.Get();
            ctx_->VSSetShader(vertex_, nullptr, 0u);
        }
        if (first || p.pixel.Get() != pixel_) {
            pixel_ = p.pixel.Get();
            ctx_->PSSetShader(pixel_, nullptr, 0u);
        }
        if (first || p.blend.Get() != blend_ || p.sample_mask != sample_mask_) {
            blend_ = p.blend.Get();
            sample_mask_ = p.sample_mask;
            ctx_->OMSetBlendState(blend_, nullptr, sample_mask_);
        }
        if (first || p.rasterizer.Get() != rasterizer_) {
            rasterizer_ = p.rasterizer.Get();
            ctx_->RSSetState(rasterizer_);
        }
        if (first || p.depth_stencil.Get() != depth_stencil_ || p.stencil_reference != stencil_reference_) {
            depth_stencil_ = p.depth_stencil.Get();
            stencil_reference_ = p.stencil_reference;
            ctx_->OMSetDepthStencilState(depth_stencil_, stencil_reference_);
        }
        if (first || p.topology != topology_) {
            topology_ = p.topology;
            ctx_->IASetPrimitiveTopology(topology_);
        }
    }

    // The stencil reference of the draws after it, on the bound pipeline's depth and stencil state.
    void stencil_reference(std::uint32_t reference) {
        if (known_ && reference != stencil_reference_) {
            stencil_reference_ = reference;
            ctx_->OMSetDepthStencilState(depth_stencil_, reference);
        }
    }

    // A draw's tables: the slots from the first to the last that name something else than the table before did.
    void textures(const BoundTable& table) {
        const Slots slots = changed(textures_, table);
        if (slots.count != 0u) {
            ctx_->PSSetShaderResources(slots.first, slots.count,
                                       reinterpret_cast<ID3D11ShaderResourceView* const*>(table.items.data() + slots.first));
        }
        textures_ = &table;
    }

    void samplers(const BoundTable& table) {
        const Slots slots = changed(samplers_, table);
        if (slots.count != 0u) {
            ctx_->PSSetSamplers(slots.first, slots.count,
                                reinterpret_cast<ID3D11SamplerState* const*>(table.items.data() + slots.first));
        }
        samplers_ = &table;
    }

private:
    struct Slots {
        UINT first = 0u;
        UINT count = 0u;
    };
    // `bound` holds what its slots show: a table is not written while recorded draws name it (retire_texture_table).
    [[nodiscard]] static Slots changed(const BoundTable* bound, const BoundTable& next) noexcept {
        if (bound == &next) {
            return {};
        }
        if (bound == nullptr || bound->count != next.count) {
            return {0u, next.count};
        }
        std::uint32_t first = 0u, last = next.count;
        while (first < last && bound->items[first] == next.items[first]) {
            ++first;
        }
        while (last > first && bound->items[last - 1u] == next.items[last - 1u]) {
            --last;
        }
        return {first, last - first};
    }

    Ctx* ctx_;
    bool known_ = false;  // a pipeline was bound: the members below are what the context holds
    ID3D11InputLayout* input_ = nullptr;
    ID3D11VertexShader* vertex_ = nullptr;
    ID3D11PixelShader* pixel_ = nullptr;
    ID3D11BlendState* blend_ = nullptr;
    std::uint32_t sample_mask_ = 0u;
    ID3D11RasterizerState* rasterizer_ = nullptr;
    ID3D11DepthStencilState* depth_stencil_ = nullptr;
    std::uint32_t stencil_reference_ = 0u;
    D3D11_PRIMITIVE_TOPOLOGY topology_ = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    const BoundTable* textures_ = nullptr;
    const BoundTable* samplers_ = nullptr;
};

}  // namespace galaxy::render::d3d11
