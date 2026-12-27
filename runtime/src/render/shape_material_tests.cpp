// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The written materials drawn as TDDraw's shapes (TypedDraw::drawShape): the shape program's vertex stage
// (materials/shape_instances.hlsl) joined with a material's own colour stage, both from their files and compiled as the
// Direct3D 11 renderer's are, drawn and blended on Windows' software device (WARP) and read back.
//
// The join is seen by nothing else: a value only the material's own vertex stage hands on arrives as something else and no
// compiler says so. In 2.0.0 tex_const_alpha.hlsl took its alpha that way, and each layer of the full-screen blur covered
// the picture whole (the bosses' roars). tools/check_vertex_stages.py reads every shader and every place that draws a shape;
// here the same materials are drawn both ways and compared.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include "nebula_frame_list.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

using Microsoft::WRL::ComPtr;
using Pixel = std::array<std::uint8_t, 4>;

int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        ++failures;
        std::cout << "FAIL " << what << "\n";
    }
}

constexpr std::uint32_t kWidth = 48, kHeight = 32;

// program.hlsli's View and Draw.
struct View {
    float projection[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float motion_prev_proj[8]{};
    float motion_params[4]{};
    float line_point_raster[4] = {static_cast<float>(kWidth), static_cast<float>(kHeight), 0.5f, 0.5f};
    float sky_up[3] = {0.0f, 1.0f, 0.0f};
    std::uint32_t flags = 0;
    float scale[4] = {1.0f, 1.0f, 1.0f, 0.0f};
    float map_bias[4]{};
};
struct Draw {
    std::uint32_t first_instance = 0, flags = 0;
    float half_line = 0.5f, half_point = 0.5f;
    std::uint32_t table = 0, maps = 0, vis_item = 0, wrap = 0;
    std::uint32_t forms[2]{};
    std::uint32_t pad[2]{};
};

// A vertex as a material's own vertex stage takes it (native_material.hlsli NativeVertexIn).
struct Vertex {
    float pos[3];
    float nrm[3], tangent[3], binormal[3];
    float color0[4], color1[4];
    float uv[2];
    std::uint32_t matrix;
};

class Device {
public:
    bool open() {
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device_, nullptr, &context_))) {
            return false;
        }
        D3D11_RASTERIZER_DESC raster{};
        raster.FillMode = D3D11_FILL_SOLID;
        raster.CullMode = D3D11_CULL_NONE;
        raster.DepthClipEnable = TRUE;
        device_->CreateRasterizerState(&raster, &raster_);
        D3D11_SAMPLER_DESC sampler{};
        sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sampler.MaxLOD = D3D11_FLOAT32_MAX;
        device_->CreateSamplerState(&sampler, &sampler_);
        for (const bool blended : {false, true}) {
            D3D11_BLEND_DESC blend{};
            D3D11_RENDER_TARGET_BLEND_DESC& target = blend.RenderTarget[0];
            target.BlendEnable = blended ? TRUE : FALSE;
            target.SrcBlend = target.SrcBlendAlpha = blended ? D3D11_BLEND_SRC_ALPHA : D3D11_BLEND_ONE;
            target.DestBlend = target.DestBlendAlpha = blended ? D3D11_BLEND_INV_SRC_ALPHA : D3D11_BLEND_ZERO;
            target.BlendOp = target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            // As setupNative leaves a material: colour written, alpha not. Opaque draws here show the alpha too.
            target.RenderTargetWriteMask = blended ? D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE
                                                   : D3D11_COLOR_WRITE_ENABLE_ALL;
            device_->CreateBlendState(&blend, &blends_[blended ? 1 : 0]);
        }
        return raster_ && sampler_ && blends_[0] && blends_[1];
    }

    // The stage as compile_programs.py compiles it for Direct3D 11 (its DXBC_TABLE, no output variant).
    static ComPtr<ID3DBlob> compile(const std::string& name, const char* entry, const char* target) {
        const D3D_SHADER_MACRO defines[] = {{"NEBULA_BOUND_TABLES", "1"}, {"NEBULA_TABLE_SLOTS", "16"}, {"NEBULA_VIEW_FORMS", "1"}, {nullptr, nullptr}};
        const std::filesystem::path file = std::filesystem::path(GALAXY_MATERIALS_DIR) / (name + ".hlsl");
        ComPtr<ID3DBlob> out, errors;
        if (FAILED(D3DCompileFromFile(file.c_str(), defines, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, target,
                                      D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_WARNINGS_ARE_ERRORS, 0, &out, &errors))) {
            std::cout << name << " " << entry << ": " << (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no file") << "\n";
            return nullptr;
        }
        return out;
    }

    ComPtr<ID3D11ShaderResourceView> picture(const std::vector<Pixel>& texels, std::uint32_t width, std::uint32_t height) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const D3D11_SUBRESOURCE_DATA data{texels.data(), width * 4u, 0u};
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> view;
        if (SUCCEEDED(device_->CreateTexture2D(&desc, &data, &texture))) {
            device_->CreateShaderResourceView(texture.Get(), nullptr, &view);
        }
        return view;
    }

    void clear(const Pixel& colour) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = kWidth;
        desc.Height = kHeight;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        target_.Reset();
        target_view_.Reset();
        device_->CreateTexture2D(&desc, nullptr, &target_);
        device_->CreateRenderTargetView(target_.Get(), nullptr, &target_view_);
        const float c[4] = {colour[0] / 255.0f, colour[1] / 255.0f, colour[2] / 255.0f, colour[3] / 255.0f};
        context_->ClearRenderTargetView(target_view_.Get(), c);
    }

    // A quad over `x` by `y` of the target (in clip space) with the material `name`: as a shape, or through its own vertex stage.
    bool quad(const std::string& name, bool shape, const std::vector<float>& constants, std::uint32_t colour, ID3D11ShaderResourceView* map,
              bool blended, float x = 1.0f, float y = 1.0f) {
        const ComPtr<ID3DBlob> vs = compile(shape ? "shape_instances" : name, "native_vs", "vs_5_0");
        const ComPtr<ID3DBlob> ps = compile(name, "native_ps", "ps_5_0");
        if (!vs || !ps) return false;
        ComPtr<ID3D11VertexShader> vertex;
        ComPtr<ID3D11PixelShader> pixel;
        if (FAILED(device_->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex)) ||
            FAILED(device_->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel))) {
            return false;
        }
        const float corners[4][2] = {{-x, y}, {x, y}, {x, -y}, {-x, -y}};
        const float coords[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
        // The composed rows: the draw's matrix and normal rows (none turned), then the shape's own six.
        float rows[12][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
        NebulaShapeInstance record{};
        record.kind = NEBULA_SHAPE_QUAD;
        float* const places[4] = {record.origin, record.a, record.b, record.c};
        for (std::size_t c = 0; c < 4u; ++c) {
            places[c][0] = corners[c][0];
            places[c][1] = corners[c][1];
            places[c][2] = 0.5f;
        }
        record.color0 = colour;
        record.e[2] = record.e[3] = 1.0f;
        std::memcpy(rows[6], &record, sizeof(record));
        const std::uint32_t instance[4] = {0u, 0u, 6u, 0u};

        View view;
        Draw draw;
        draw.flags = 0u;
        std::vector<float> block = constants;
        block.resize(std::max<std::size_t>((block.size() + 3u) & ~std::size_t{3}, 16u), 0.0f);
        const ComPtr<ID3D11Buffer> views = buffer(&view, sizeof(view), D3D11_BIND_CONSTANT_BUFFER), draws = buffer(&draw, sizeof(draw), D3D11_BIND_CONSTANT_BUFFER),
                                   material = buffer(block.data(), block.size() * sizeof(float), D3D11_BIND_CONSTANT_BUFFER);
        const ComPtr<ID3D11ShaderResourceView> row_view = structured(rows, sizeof(rows), 16u), instance_view = structured(instance, sizeof(instance), 16u);

        context_->ClearState();
        for (ID3D11Buffer* const* b : {views.GetAddressOf()}) {
            context_->VSSetConstantBuffers(0, 1, b);
            context_->PSSetConstantBuffers(0, 1, b);
        }
        context_->VSSetConstantBuffers(2, 1, material.GetAddressOf());
        context_->PSSetConstantBuffers(2, 1, material.GetAddressOf());
        context_->VSSetConstantBuffers(3, 1, draws.GetAddressOf());
        context_->PSSetConstantBuffers(3, 1, draws.GetAddressOf());
        ID3D11ShaderResourceView* const tables[2] = {row_view.Get(), instance_view.Get()};
        context_->VSSetShaderResources(16, 2, tables);
        context_->PSSetShaderResources(16, 2, tables);
        context_->PSSetShaderResources(0, 1, &map);
        context_->PSSetSamplers(0, 1, sampler_.GetAddressOf());
        context_->VSSetShader(vertex.Get(), nullptr, 0);
        context_->PSSetShader(pixel.Get(), nullptr, 0);
        context_->RSSetState(raster_.Get());
        const D3D11_VIEWPORT port{0.0f, 0.0f, static_cast<float>(kWidth), static_cast<float>(kHeight), 0.0f, 1.0f};
        context_->RSSetViewports(1, &port);
        context_->OMSetBlendState(blends_[blended ? 1 : 0].Get(), nullptr, 0xFFFFFFFFu);
        context_->OMSetRenderTargets(1, target_view_.GetAddressOf(), nullptr);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ComPtr<ID3D11InputLayout> layout;
        ComPtr<ID3D11Buffer> vertices;
        if (!shape) {
            const int order[6] = {0, 1, 2, 0, 2, 3};
            std::array<Vertex, 6> corner{};
            for (std::size_t v = 0; v < 6u; ++v) {
                const int k = order[v];
                corner[v].pos[0] = corners[k][0];
                corner[v].pos[1] = corners[k][1];
                corner[v].pos[2] = 0.5f;
                corner[v].nrm[2] = 1.0f;
                for (int c = 0; c < 4; ++c) corner[v].color0[c] = static_cast<float>(colour >> (24 - 8 * c) & 255u) / 255.0f;
                corner[v].uv[0] = coords[k][0];
                corner[v].uv[1] = coords[k][1];
            }
            const D3D11_INPUT_ELEMENT_DESC inputs[] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, pos), D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, nrm), D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TANGENT", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, tangent), D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"BINORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, binormal), D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(Vertex, color0), D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"COLOR", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(Vertex, color1), D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Vertex, uv), D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"BLENDINDICES", 0, DXGI_FORMAT_R32_UINT, 0, offsetof(Vertex, matrix), D3D11_INPUT_PER_VERTEX_DATA, 0},
            };
            if (FAILED(device_->CreateInputLayout(inputs, static_cast<UINT>(std::size(inputs)), vs->GetBufferPointer(), vs->GetBufferSize(), &layout))) {
                return false;
            }
            vertices = buffer(corner.data(), sizeof(corner), D3D11_BIND_VERTEX_BUFFER);
            const UINT stride = sizeof(Vertex), offset = 0;
            context_->IASetInputLayout(layout.Get());
            context_->IASetVertexBuffers(0, 1, vertices.GetAddressOf(), &stride, &offset);
        }
        context_->DrawInstanced(6, 1, 0, 0);
        return true;
    }

    std::vector<Pixel> read() {
        D3D11_TEXTURE2D_DESC desc{};
        target_->GetDesc(&desc);
        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> copy;
        device_->CreateTexture2D(&desc, nullptr, &copy);
        context_->CopyResource(copy.Get(), target_.Get());
        std::vector<Pixel> out(std::size_t{kWidth} * kHeight);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(context_->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
            for (std::uint32_t y = 0; y < kHeight; ++y) {
                std::memcpy(&out[std::size_t{y} * kWidth], static_cast<const char*>(mapped.pData) + std::size_t{y} * mapped.RowPitch, kWidth * 4u);
            }
            context_->Unmap(copy.Get(), 0);
        }
        return out;
    }

private:
    ComPtr<ID3D11Buffer> buffer(const void* data, std::size_t bytes, UINT bind, UINT stride = 0) {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = static_cast<UINT>((bytes + 15u) & ~std::size_t{15});
        desc.BindFlags = bind;
        desc.StructureByteStride = stride;
        desc.MiscFlags = stride != 0u ? D3D11_RESOURCE_MISC_BUFFER_STRUCTURED : 0u;
        std::vector<char> padded(desc.ByteWidth);
        std::memcpy(padded.data(), data, bytes);
        const D3D11_SUBRESOURCE_DATA init{padded.data(), 0u, 0u};
        ComPtr<ID3D11Buffer> out;
        device_->CreateBuffer(&desc, &init, &out);
        return out;
    }
    ComPtr<ID3D11ShaderResourceView> structured(const void* data, std::size_t bytes, UINT stride) {
        const ComPtr<ID3D11Buffer> held = buffer(data, bytes, D3D11_BIND_SHADER_RESOURCE, stride);
        ComPtr<ID3D11ShaderResourceView> out;
        if (held) device_->CreateShaderResourceView(held.Get(), nullptr, &out);
        return out;
    }

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<ID3D11RasterizerState> raster_;
    ComPtr<ID3D11SamplerState> sampler_;
    std::array<ComPtr<ID3D11BlendState>, 2> blends_;
    ComPtr<ID3D11Texture2D> target_;
    ComPtr<ID3D11RenderTargetView> target_view_;
};

Pixel middle(const std::vector<Pixel>& picture) { return picture[std::size_t{kHeight / 2u} * kWidth + kWidth / 2u]; }
std::string text(const Pixel& p) { return "(" + std::to_string(p[0]) + " " + std::to_string(p[1]) + " " + std::to_string(p[2]) + " " + std::to_string(p[3]) + ")"; }

// A layer of the full-screen blur: the texture at the material's own alpha, through the shape program, over what stands there.
void test_constant_alpha(Device& device) {
    const auto red = device.picture({{255, 0, 0, 64}}, 1, 1);  // its own alpha is not the layer's
    for (const int alpha : {0, 1, 16, 40, 80, 200, 255}) {
        const std::vector<float> constants{0.0f, 0.0f, 0.0f, static_cast<float>(alpha) / 255.0f};
        for (const bool shape : {true, false}) {
            device.clear({0, 0, 255, 128});
            if (!device.quad("tex_const_alpha", shape, constants, 0xFFFFFFFFu, red.Get(), true)) {
                expect(false, "tex_const_alpha cannot be drawn");
                return;
            }
            const Pixel p = middle(device.read());
            expect(std::abs(p[0] - alpha) <= 1 && p[1] == 0 && std::abs(p[2] - (255 - alpha)) <= 1 && p[3] == 128,
                   std::string("tex_const_alpha ") + (shape ? "as a shape" : "with its own vertex stage") + " at alpha " + std::to_string(alpha) + " over blue gives " + text(p));
        }
        // Without the blend: the alpha the stage itself gives.
        device.clear({0, 0, 0, 0});
        device.quad("tex_const_alpha", true, constants, 0xFFFFFFFFu, red.Get(), false);
        const Pixel p = middle(device.read());
        expect(p[0] == 255 && p[3] == alpha, "the colour stage's own alpha at " + std::to_string(alpha) + " is " + text(p));
    }
    // It covers the shape and nothing beside it.
    device.clear({0, 0, 255, 255});
    device.quad("tex_const_alpha", true, {0.0f, 0.0f, 0.0f, 1.0f}, 0xFFFFFFFFu, red.Get(), true, 0.5f, 0.5f);
    const std::vector<Pixel> half = device.read();
    expect(middle(half)[0] == 255 && half[0][0] == 0 && half[0][2] == 255, "a layer half the picture's size covers its middle only");
}

// The materials shapes are drawn with (the places tools/check_vertex_stages.py lists): the same picture either way.
void test_both_ways(Device& device) {
    std::vector<Pixel> texels;
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            texels.push_back({static_cast<std::uint8_t>(20 + 60 * x), static_cast<std::uint8_t>(30 + 50 * y), static_cast<std::uint8_t>(200 - 40 * x), static_cast<std::uint8_t>(60 + 12 * (4 * y + x))});
        }
    }
    const auto map = device.picture(texels, 4, 4);
    struct Case {
        const char* name;
        std::vector<float> constants;
        std::uint32_t colour;
    };
    const Case cases[] = {
        {"vertex_color", {-1.0f}, 0x4080C060u},
        {"dd_texture", {-1.0f}, 0xFFFFFFFFu},
        {"dd_texture_color", {0.1f, 0.2f, 0.05f, 0.5f, -1.0f}, 0xFFFFFFFFu},
        {"tex_vertex_alpha", {0.75f, 1.0f}, 0xFFFFFF90u},
        {"tex_alpha_lerp", {0.1f, 0.6f, 0.2f, 0.8f, 0.9f, 0.3f, 0.4f, 1.0f, 0.0f, 0.9f, 0.05f, 0.0f}, 0xFFFFFFFFu},
        {"tex_const_alpha", {0.0f, 0.0f, 0.0f, 80.0f / 255.0f}, 0xFFFFFFFFu},
        // The place gives the shape the constant's own alpha (LumaDraw's images).
        {"tex_modulate", {96.0f / 255.0f, 0.0f}, 0x80C0FF60u},
        {"tex_modulate", {96.0f / 255.0f, 1.0f}, 0x80C0FF60u},
    };
    for (const Case& c : cases) {
        std::vector<Pixel> pictures[2];
        for (const bool shape : {false, true}) {
            device.clear({10, 20, 30, 40});
            if (!device.quad(c.name, shape, c.constants, c.colour, map.Get(), false)) {
                expect(false, std::string(c.name) + " cannot be drawn");
                return;
            }
            pictures[shape ? 1 : 0] = device.read();
        }
        const auto differ = std::mismatch(pictures[0].begin(), pictures[0].end(), pictures[1].begin());
        expect(differ.first == pictures[0].end(), std::string(c.name) + " as a shape is not what its own vertex stage draws: " +
                                                      (differ.first == pictures[0].end() ? "" : text(*differ.second) + " for " + text(*differ.first)));
        expect(middle(pictures[0]) != Pixel{10, 20, 30, 40}, std::string(c.name) + " drew nothing");
    }
    // The comparison sees such a fault: flat_color takes its colour from its own vertex stage, and as a shape has the shape's (its
    // three places write a stencil and no colour).
    device.clear({0, 0, 0, 0});
    device.quad("flat_color", true, {1.0f, 0.0f, 0.0f, 1.0f}, 0x00FF00FFu, map.Get(), false);
    expect(middle(device.read()) == Pixel{0, 255, 0, 255}, "flat_color as a shape shows the shape's colour, not the material's");
}

}  // namespace

int main() {
    Device device;
    if (!device.open()) {
        std::cout << "no software device\n";
        return 1;
    }
    test_constant_alpha(device);
    test_both_ways(device);
    if (failures == 0) std::cout << "shape materials: all passed\n";
    return failures == 0 ? 0 : 1;
}
