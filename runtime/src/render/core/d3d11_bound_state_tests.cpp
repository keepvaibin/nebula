// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The Direct3D 11 replay's bound state (d3d11/bound_state.h) against a context that writes down what it is told: at every
// draw it holds what binding everything each time would have left there, and no call binds what was bound already.
#include "render/d3d11/bound_state.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

namespace {

using galaxy::render::d3d11::BoundState;
using galaxy::render::d3d11::BoundTable;
using galaxy::render::d3d11::kBoundTableSlots;
using galaxy::render::d3d11::Pipeline;

int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAILED: %s\n", what);
        ++failures;
    }
}

// What a context holds, and how often it was told.
struct Context {
    struct State {
        const void* input = nullptr;
        const void* vertex = nullptr;
        const void* pixel = nullptr;
        const void* blend = nullptr;
        UINT sample_mask = 0u;
        const void* rasterizer = nullptr;
        const void* depth_stencil = nullptr;
        UINT stencil_reference = 0u;
        D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
        std::array<const void*, kBoundTableSlots> views{};
        std::array<const void*, kBoundTableSlots> samplers{};
        bool operator==(const State&) const = default;
    } now;
    unsigned calls = 0u;
    unsigned idle = 0u;  // calls that changed nothing
    unsigned slots = 0u;

    template <typename Change>
    void told(Change change) {
        const State before = now;
        change();
        ++calls;
        idle += before == now ? 1u : 0u;
    }
    void IASetInputLayout(ID3D11InputLayout* v) { told([&] { now.input = v; }); }
    void VSSetShader(ID3D11VertexShader* v, ID3D11ClassInstance* const*, UINT) { told([&] { now.vertex = v; }); }
    void PSSetShader(ID3D11PixelShader* v, ID3D11ClassInstance* const*, UINT) { told([&] { now.pixel = v; }); }
    void OMSetBlendState(ID3D11BlendState* v, const FLOAT*, UINT mask) {
        told([&] {
            now.blend = v;
            now.sample_mask = mask;
        });
    }
    void RSSetState(ID3D11RasterizerState* v) { told([&] { now.rasterizer = v; }); }
    void OMSetDepthStencilState(ID3D11DepthStencilState* v, UINT reference) {
        told([&] {
            now.depth_stencil = v;
            now.stencil_reference = reference;
        });
    }
    void IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY v) { told([&] { now.topology = v; }); }
    void PSSetShaderResources(UINT first, UINT count, ID3D11ShaderResourceView* const* v) {
        slots += count;
        told([&] {
            for (UINT i = 0; i < count; ++i) now.views[first + i] = v[i];
        });
    }
    void PSSetSamplers(UINT first, UINT count, ID3D11SamplerState* const* v) {
        slots += count;
        told([&] {
            for (UINT i = 0; i < count; ++i) now.samplers[first + i] = v[i];
        });
    }
};

// Names, never objects: a pipeline's members are set without a reference count and taken out before it ends.
template <typename T>
void name(Microsoft::WRL::ComPtr<T>& at, std::uintptr_t value) {
    *at.GetAddressOf() = reinterpret_cast<T*>(value);
}
struct Pipelines {
    std::vector<Pipeline> all;
    ~Pipelines() {
        for (Pipeline& p : all) {
            (void)p.input.Detach();
            (void)p.vertex.Detach();
            (void)p.pixel.Detach();
            (void)p.blend.Detach();
            (void)p.rasterizer.Detach();
            (void)p.depth_stencil.Detach();
        }
    }
};

void bind_all(Context& ctx, const Pipeline& p) {
    ctx.IASetInputLayout(p.input.Get());
    ctx.VSSetShader(p.vertex.Get(), nullptr, 0u);
    ctx.PSSetShader(p.pixel.Get(), nullptr, 0u);
    ctx.OMSetBlendState(p.blend.Get(), nullptr, p.sample_mask);
    ctx.RSSetState(p.rasterizer.Get());
    ctx.OMSetDepthStencilState(p.depth_stencil.Get(), p.stencil_reference);
    ctx.IASetPrimitiveTopology(p.topology);
}

void test_random_passes() {
    std::mt19937 random(20261228u);
    const auto pick = [&random](std::uint32_t n) { return static_cast<std::uint32_t>(random() % n); };
    Pipelines made;
    made.all.resize(40u);
    for (Pipeline& p : made.all) {
        name(p.input, 0x1000u + 0x10u * pick(4u));
        name(p.vertex, 0x2000u + 0x10u * pick(12u));
        name(p.pixel, 0x3000u + 0x10u * pick(3u) * pick(8u));
        name(p.blend, 0x4000u + 0x10u * pick(4u));
        name(p.rasterizer, 0x5000u + 0x10u * pick(3u));
        name(p.depth_stencil, 0x6000u + 0x10u * pick(4u));
        p.stencil_reference = pick(2u) * 0x80u;
        p.sample_mask = pick(8u) == 0u ? 1u : 0xFFFFFFFFu;
        p.topology = pick(6u) == 0u ? D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP : D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    }
    std::vector<BoundTable> tables(60u);
    for (BoundTable& t : tables) {
        for (void*& item : t.items) {
            item = reinterpret_cast<void*>(std::uintptr_t{0x7000u} + 0x10u * (pick(3u) == 0u ? pick(5u) : 0u));
        }
        t.count = kBoundTableSlots;
    }
    bool same = true;
    Context cached, plain;
    for (unsigned pass = 0; pass < 50u; ++pass) {
        // Something else bound its own between two passes.
        bind_all(cached, made.all[pick(40u)]);
        plain.now = cached.now;
        const unsigned before = cached.idle;
        BoundState<Context> bound(&cached);
        unsigned draws = 0u;
        bool have_pipeline = false;
        for (unsigned op = 0; op < 400u; ++op) {
            switch (pick(5u)) {
            case 0: {
                const Pipeline& p = made.all[pick(40u)];
                bound.pipeline(p);
                bind_all(plain, p);
                have_pipeline = true;
                break;
            }
            case 1:
                if (have_pipeline) {
                    const std::uint32_t reference = pick(3u) * 0x40u;
                    bound.stencil_reference(reference);
                    plain.OMSetDepthStencilState(const_cast<ID3D11DepthStencilState*>(
                                                     static_cast<const ID3D11DepthStencilState*>(plain.now.depth_stencil)),
                                                 reference);
                }
                break;
            case 2: {
                const BoundTable& t = tables[pick(60u)];
                bound.textures(t);
                plain.PSSetShaderResources(0u, t.count, reinterpret_cast<ID3D11ShaderResourceView* const*>(t.items.data()));
                break;
            }
            case 3: {
                const BoundTable& t = tables[pick(4u)];
                bound.samplers(t);
                plain.PSSetSamplers(0u, t.count, reinterpret_cast<ID3D11SamplerState* const*>(t.items.data()));
                break;
            }
            default:
                ++draws;
                same = same && cached.now == plain.now;
                break;
            }
        }
        // The first binding of each part may find it there already, from before the pass: nine at most.
        check(cached.idle - before <= 9u, "a pass's calls each change something, its first ones apart");
        check(draws != 0u, "the pass draws");
    }
    check(same, "every draw finds what binding all of it each time leaves");
    std::printf("calls %u of %u, table slots %u of %u\n", cached.calls, plain.calls, cached.slots, plain.slots);
    check(cached.calls < plain.calls && cached.slots < plain.slots, "fewer calls and slots than binding all of it");
}

void test_edges() {
    Pipelines made;
    made.all.resize(2u);
    for (Pipeline& p : made.all) {
        name(p.vertex, 0x20u);
        name(p.depth_stencil, 0x60u);
        p.stencil_reference = 0x80u;
    }
    Context ctx;
    BoundState<Context> bound(&ctx);
    bound.stencil_reference(5u);
    check(ctx.calls == 0u, "a reference with no pipeline bound is nothing to bind");
    bound.pipeline(made.all[0]);
    check(ctx.calls == 7u, "a pass's first pipeline binds all of it, names that are null too");
    bound.stencil_reference(0x80u);
    check(ctx.calls == 7u, "the pipeline's own reference is bound with it");
    bound.stencil_reference(3u);
    bound.pipeline(made.all[1]);
    check(ctx.calls == 9u && ctx.now.stencil_reference == 0x80u, "the next pipeline takes its own reference back, on the same state");

    BoundTable first{}, second{};
    first.count = second.count = kBoundTableSlots;
    second.items[3] = reinterpret_cast<void*>(std::uintptr_t{0x70u});
    second.items[5] = reinterpret_cast<void*>(std::uintptr_t{0x80u});
    bound.textures(first);
    check(ctx.calls == 10u && ctx.slots == kBoundTableSlots, "a pass's first table binds every slot");
    bound.textures(second);
    check(ctx.calls == 11u && ctx.slots == kBoundTableSlots + 3u && ctx.now.views[3] != nullptr && ctx.now.views[5] != nullptr,
          "the next one the slots from its first change to its last");
    const BoundTable copy = second;
    bound.textures(copy);
    bound.textures(second);
    check(ctx.calls == 11u, "another table of the same views binds nothing");
    bound.samplers(second);
    check(ctx.calls == 12u, "samplers are not the textures' slots");
}

}  // namespace

int main() {
    test_edges();
    test_random_passes();
    std::printf("d3d11 bound state: %s\n", failures == 0 ? "passed" : "FAILED");
    return failures == 0 ? 0 : 1;
}
