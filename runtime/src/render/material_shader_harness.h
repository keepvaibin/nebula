// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The written materials' own colour functions (materials/<name>.hlsl material_color) run on Windows' software device
// (WARP, Direct3D 11): the file as it is, with a small native_material.hlsli of the harness's in place of the renderer's
// (the same names: TEX, SAMP, SAMPLE_MAP, NativeVaryings, material; the lights are the renderer's own text), over a rectangle of pixels whose coordinates step
// evenly, so a shader's derivatives are a draw's. Tests only.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace galaxy::render::test {

using Microsoft::WRL::ComPtr;
using Texel = std::array<float, 4>;

struct Sheet {
    std::uint32_t width = 0, height = 0;
    std::vector<Texel> texels;       // the first level
    std::uint32_t levels = 1;        // the rest are box filtered from it
    bool linear = true;
    bool wrap = false;
};

// What a draw gives the material, the same at every pixel but the coordinates: uv = at + (x + 0.5, y + 0.5) * step.
struct Pixels {
    std::uint32_t width = 1, height = 1;
    std::array<std::array<float, 2>, 6> at{};
    std::array<std::array<float, 2>, 6> step_x{};
    std::array<std::array<float, 2>, 6> step_y{};
    std::array<float, 6> q{1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};  // the coordinate's z
    std::array<float, 6> w{1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};  // and its w
    Texel color{1.0f, 1.0f, 1.0f, 1.0f};
    Texel color1{1.0f, 1.0f, 1.0f, 1.0f};
    float depth = 0.5f;  // SV_Position's z
    float eye = 1.0f;    // and w, as the pixel stage has it
};

// The picture's and the draw's own constants (program.hlsli View and Draw), as far as a written material reads them.
struct View {
    float projection[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};  // rows
    float line_point_raster[4] = {1.0f, 1.0f, 0.0f, 0.0f};
    float sky_up[3] = {0.0f, 1.0f, 0.0f};
    std::uint32_t flags = 0;
    float scale[4] = {1.0f, 1.0f, 1.0f, 0.0f};
    std::uint32_t first_instance = 0, draw_flags = 0;
    float half_line = 0.0f, half_point = 0.0f;
    std::uint32_t wrap = 0, pad[3] = {};
};

inline constexpr const char* kStandIn = R"(
#ifndef NATIVE_COORDS
#error a written material defines NATIVE_COORDS
#endif
Texture2D g_maps[8] : register(t0);
SamplerState g_samplers[8] : register(s0);
#define TEX(n) g_maps[n]
#define MAP_AT(n) g_maps[n]
#define FORM(n, c) (c)
#define SAMP(n) g_samplers[n]
#define SAMPLE_MAP(n, uv) g_maps[n].Sample(g_samplers[n], uv)
StructuredBuffer<float4> rows : register(t16);
static const uint4 instances[1] = { uint4(0u, 0u, 3u, 0u) };  // the view's rows first, then the draw's own
cbuffer View : register(b1) {
    row_major float4x4 projection;
    float4 line_point_raster;
    float3 view_sky_up;
    uint view_flags;
    float4 view_scale;
    uint draw_first_instance;
    uint draw_flags;
    float draw_half_line;
    float draw_half_point;
    uint draw_wrap;
};
float3 row_times_point(uint r, float4 p) { return float3(dot(rows[r], p), dot(rows[r + 1u], p), dot(rows[r + 2u], p)); }
cbuffer MaterialBlock : register(b2) { MaterialConstants material; };
cbuffer Pixels : register(b0) {
    float4 px_at[6];
    float4 px_step[6];
    float4 px_color;
    float4 px_color1;
    float4 px_place;
};
struct NativeVaryings {
    float4 pos : SV_Position; float4 color : COLOR0; float4 color1 : COLOR1; float4 uv[NATIVE_COORDS] : TEXCOORD0;
    float3 was : PLACE_BEFORE; float3 fog_eye : TEXCOORD13;
};
struct Place { float3 eye; float4 clip; float3 was; uint row; };
Place native_place_moved(float3 at, float3 before, uint draw_matrix, uint instance) {
    Place p;
    p.row = 0u;
    p.eye = row_times_point(0u, float4(at, 1.0));
    p.clip = mul(projection, float4(p.eye, 1.0));
    p.was = before;
    return p;
}
#define PLACE_OUT(o, p) o.pos = (p).clip; o.was = (p).was
struct NativeVertex {
    float3 pos; float3 eye; float3 nrm; float3 eye_nrm; float3 tangent; float3 binormal; float4 color0; float4 color1;
    float2 uv[NATIVE_COORDS]; uint pn_row;
};
@LIGHTS@
#if NATIVE_LIT
#include "program_lit.hlsli"
#endif
static uint g_light_base;
float4 native_normal_row(uint r) { return rows[r + 3u]; }
uint native_light_count() { return light_count(g_light_base); }
float3 native_lit_normal(NativeVertex v) { return v.nrm; }
float4 channel_light(uint n, uint atten, uint diffuse, float3 pos, float3 nrm) { return light_term(g_light_base, n, atten, diffuse, pos, nrm); }
float level_line(float value, float level) { return abs(value - level) < 0.002 ? 1.0 : 0.0; }
float3 native_fog(float3 c, float4 pos, float3 eye, float4 fog, float4 fog_color) { return c; }
float4 native_light_row(uint n, uint w) { return n < light_count(g_light_base) ? rows[light_row(g_light_base, n) + w] : float4(0.0, 0.0, 0.0, 0.0); }
)";

class MaterialShader {
public:
    // `file`: the material's whole path. `defines`: more lines before it, `after`: after it. `body`: the pixel stage's
    // return, of `i`.
    bool open(const std::string& file, const std::string& defines = {}, const std::string& body = "material_color(i)",
              const std::string& after = {}) {
        if (!device_ && FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                                 &device_, nullptr, &context_))) {
            error_ = "no software device";
            return false;
        }
        std::ifstream in(file, std::ios::binary);
        if (!in) {
            error_ = file + " cannot be read";
            return false;
        }
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const std::string source = defines + "\n#line 1 \"" + file.substr(file.find_last_of("/\\") + 1) + "\"\n" + text + "\n" + after + R"(
struct RawVaryings { float4 pos : SV_Position; };
RawVaryings harness_vs(uint id : SV_VertexID) {
    RawVaryings o;
    const float2 corner = float2((id << 1) & 2, id & 2);
    o.pos = float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.5, 1.0);
    return o;
}
float4 harness_ps(RawVaryings raw) : SV_Target {
    NativeVaryings i = (NativeVaryings)0;
    i.pos = float4(raw.pos.xy, px_place.xy);
    i.color = px_color;
    i.color1 = px_color1;
    [unroll] for (uint n = 0u; n < NATIVE_COORDS; ++n) {
        i.uv[n] = float4(px_at[n].xy + raw.pos.x * px_step[n].xy + raw.pos.y * px_step[n].zw, px_at[n].z, px_at[n].w);
    }
    return )" + body + ";\n}\n";
        Includes includes(file);
        vertex_.Reset();
        pixel_.Reset();
        ComPtr<ID3DBlob> vs, ps, errors;
        constexpr UINT flags = D3DCOMPILE_WARNINGS_ARE_ERRORS | D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3;
        const auto compile = [&](const char* entry, const char* target, ComPtr<ID3DBlob>& out) {
            errors.Reset();
            if (SUCCEEDED(D3DCompile(source.data(), source.size(), "harness", nullptr, &includes, entry, target, flags, 0, &out, &errors))) {
                return true;
            }
            error_ = errors ? static_cast<const char*>(errors->GetBufferPointer()) : "the compiler said nothing";
            return false;
        };
        return compile("harness_vs", "vs_5_0", vs) && compile("harness_ps", "ps_5_0", ps) &&
               SUCCEEDED(device_->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex_)) &&
               SUCCEEDED(device_->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel_));
    }
    [[nodiscard]] const std::string& error() const { return error_; }

    // A sheet as texture `slot`, at 32 bits a channel (kept until another takes its place).
    void texture(std::uint32_t slot, const Sheet& sheet) {
        std::vector<std::vector<Texel>> levels{sheet.texels};
        std::uint32_t w = sheet.width, h = sheet.height;
        for (std::uint32_t l = 1; l < sheet.levels; ++l) {
            const std::uint32_t nw = std::max(w / 2u, 1u), nh = std::max(h / 2u, 1u);
            std::vector<Texel> next(static_cast<std::size_t>(nw) * nh);
            for (std::uint32_t y = 0; y < nh; ++y) {
                for (std::uint32_t x = 0; x < nw; ++x) {
                    for (std::size_t c = 0; c < 4u; ++c) {
                        const auto at = [&](std::uint32_t tx, std::uint32_t ty) { return levels.back()[std::min(ty, h - 1u) * w + std::min(tx, w - 1u)][c]; };
                        next[y * nw + x][c] = 0.25f * (at(x * 2u, y * 2u) + at(x * 2u + 1u, y * 2u) + at(x * 2u, y * 2u + 1u) + at(x * 2u + 1u, y * 2u + 1u));
                    }
                }
            }
            levels.push_back(std::move(next));
            w = nw;
            h = nh;
        }
        std::vector<D3D11_SUBRESOURCE_DATA> data(levels.size());
        w = sheet.width;
        for (std::size_t l = 0; l < levels.size(); ++l) {
            data[l].pSysMem = levels[l].data();
            data[l].SysMemPitch = std::max(w >> l, 1u) * static_cast<UINT>(sizeof(Texel));
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = sheet.width;
        desc.Height = sheet.height;
        desc.MipLevels = static_cast<UINT>(levels.size());
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> made;
        views_[slot].Reset();
        if (SUCCEEDED(device_->CreateTexture2D(&desc, data.data(), &made))) {
            device_->CreateShaderResourceView(made.Get(), nullptr, &views_[slot]);
        }
        D3D11_SAMPLER_DESC sampler{};
        sampler.Filter = sheet.linear ? D3D11_FILTER_MIN_MAG_MIP_LINEAR : D3D11_FILTER_MIN_MAG_MIP_POINT;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = sheet.wrap ? D3D11_TEXTURE_ADDRESS_WRAP : D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sampler.MaxLOD = D3D11_FLOAT32_MAX;
        samplers_[slot].Reset();
        device_->CreateSamplerState(&sampler, &samplers_[slot]);
    }

    // The frame's rows (program.hlsli `rows`), for a material that reads its own from them.
    void rows(const std::vector<Texel>& values) {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = static_cast<UINT>(values.size() * sizeof(Texel));
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        desc.StructureByteStride = sizeof(Texel);
        const D3D11_SUBRESOURCE_DATA init{values.data(), 0, 0};
        ComPtr<ID3D11Buffer> made;
        rows_.Reset();
        if (SUCCEEDED(device_->CreateBuffer(&desc, &init, &made))) {
            device_->CreateShaderResourceView(made.Get(), nullptr, &rows_);
        }
    }

    // The picture's and the draw's constants of the draws that follow.
    void view(const View& view) { view_block_ = view; }

    // The pixels' colours; a pixel the material discards stays `kNothing`.
    static constexpr float kNothing = -7.0f;
    std::vector<Texel> draw(const Pixels& p, const std::vector<float>& constants) {
        struct Block {
            float at[6][4];
            float step[6][4];
            Texel color, color1;
            float place[4];
        } block{};
        for (std::size_t n = 0; n < 6u; ++n) {
            block.at[n][0] = p.at[n][0];
            block.at[n][1] = p.at[n][1];
            block.at[n][2] = p.q[n];
            block.at[n][3] = p.w[n];
            block.step[n][0] = p.step_x[n][0];
            block.step[n][1] = p.step_x[n][1];
            block.step[n][2] = p.step_y[n][0];
            block.step[n][3] = p.step_y[n][1];
        }
        block.color = p.color;
        block.color1 = p.color1;
        block.place[0] = p.depth;
        block.place[1] = p.eye;
        const ComPtr<ID3D11Buffer> pixels = buffer(&block, sizeof(block));
        std::vector<float> padded = constants;
        padded.resize((std::max<std::size_t>(constants.size(), 4u) + 3u) & ~std::size_t{3}, 0.0f);
        const ComPtr<ID3D11Buffer> material = buffer(padded.data(), padded.size() * sizeof(float));

        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = p.width;
        desc.Height = p.height;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> target, read;
        ComPtr<ID3D11RenderTargetView> view;
        device_->CreateTexture2D(&desc, nullptr, &target);
        device_->CreateRenderTargetView(target.Get(), nullptr, &view);
        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        device_->CreateTexture2D(&desc, nullptr, &read);
        const float clear[4] = {kNothing, kNothing, kNothing, kNothing};
        context_->ClearState();
        context_->ClearRenderTargetView(view.Get(), clear);
        context_->OMSetRenderTargets(1, view.GetAddressOf(), nullptr);
        const D3D11_VIEWPORT port{0.0f, 0.0f, static_cast<float>(p.width), static_cast<float>(p.height), 0.0f, 1.0f};
        context_->RSSetViewports(1, &port);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context_->VSSetShader(vertex_.Get(), nullptr, 0);
        context_->PSSetShader(pixel_.Get(), nullptr, 0);
        context_->PSSetConstantBuffers(0, 1, pixels.GetAddressOf());
        context_->PSSetConstantBuffers(2, 1, material.GetAddressOf());
        static_assert(sizeof(View) == 144);
        const ComPtr<ID3D11Buffer> view_rows = buffer(&view_block_, sizeof(view_block_));
        context_->PSSetConstantBuffers(1, 1, view_rows.GetAddressOf());
        for (UINT s = 0; s < 8u; ++s) {
            context_->PSSetShaderResources(s, 1, views_[s].GetAddressOf());
            context_->PSSetSamplers(s, 1, samplers_[s].GetAddressOf());
        }
        context_->PSSetShaderResources(16, 1, rows_.GetAddressOf());
        context_->Draw(3, 0);
        context_->CopyResource(read.Get(), target.Get());
        std::vector<Texel> out(static_cast<std::size_t>(p.width) * p.height);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(context_->Map(read.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
            for (std::uint32_t y = 0; y < p.height; ++y) {
                std::memcpy(&out[static_cast<std::size_t>(y) * p.width], static_cast<const char*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch,
                            p.width * sizeof(Texel));
            }
            context_->Unmap(read.Get(), 0);
        }
        return out;
    }

private:
    class Includes final : public ID3DInclude {
    public:
        explicit Includes(const std::string& file) : folder_(file.substr(0, file.find_last_of("/\\") + 1)) {}
        HRESULT STDMETHODCALLTYPE Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) noexcept override {
            std::string* text = new std::string;
            if (std::strcmp(name, "native_material.hlsli") == 0) {
                // The renderer's own lights (program.hlsli, from its light rows to a channel's whole term).
                std::ifstream in(folder_ + "program.hlsli", std::ios::binary);
                const std::string program((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                const std::size_t first = program.find("uint light_count(uint base)");
                const std::size_t last = program.find("// A stage takes a register as an operand");
                if (first == std::string::npos || last == std::string::npos || last < first) {
                    delete text;
                    return E_FAIL;
                }
                *text = kStandIn;
                const std::string mark = "@LIGHTS@";
                text->replace(text->find(mark), mark.size(), program.substr(first, last - first));
            } else {
                std::ifstream in(folder_ + name, std::ios::binary);
                if (!in) {
                    delete text;
                    return E_FAIL;
                }
                text->assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            }
            held_.push_back(text);
            *data = text->data();
            *bytes = static_cast<UINT>(text->size());
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE Close(LPCVOID) noexcept override { return S_OK; }
        ~Includes() {
            for (std::string* text : held_) delete text;
        }

    private:
        std::string folder_;
        std::vector<std::string*> held_;
    };

    ComPtr<ID3D11Buffer> buffer(const void* data, std::size_t bytes) {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = static_cast<UINT>((bytes + 15u) & ~std::size_t{15});
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        std::vector<char> padded(desc.ByteWidth, 0);
        std::memcpy(padded.data(), data, bytes);
        const D3D11_SUBRESOURCE_DATA init{padded.data(), 0, 0};
        ComPtr<ID3D11Buffer> made;
        device_->CreateBuffer(&desc, &init, &made);
        return made;
    }

    std::string error_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<ID3D11VertexShader> vertex_;
    ComPtr<ID3D11PixelShader> pixel_;
    ComPtr<ID3D11ShaderResourceView> rows_;
    View view_block_{};
    std::array<ComPtr<ID3D11ShaderResourceView>, 8> views_{};
    std::array<ComPtr<ID3D11SamplerState>, 8> samplers_{};
};

}  // namespace galaxy::render::test
